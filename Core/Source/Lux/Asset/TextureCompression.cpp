// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "TextureCompression.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace Lux::TextureCompression {

	namespace {

		// shortcut: BC7 mode 6 only (one colour line per block) and one thread. Blocks holding two unrelated colour
		// ramps lose more than with a full encoder; vendor bc7enc (MIT) if that shows.
		constexpr int k_Weights[16] = { 0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64 };

		float ToLinear(uint8_t value)
		{
			static const auto table = []
			{
				std::array<float, 256> result{};
				for (int i = 0; i < 256; i++)
				{
					const float c = i / 255.0f;
					result[i] = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
				}
				return result;
			}();
			return table[value];
		}

		uint8_t ToByte(float value)
		{
			return static_cast<uint8_t>(std::clamp(value * 255.0f + 0.5f, 0.0f, 255.0f));
		}

		uint8_t ToSRGB(float linear)
		{
			return ToByte(linear <= 0.0031308f ? linear * 12.92f : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f);
		}

		// Writes `count` bits of `value` at `position`, lowest bit first, into a zeroed block.
		void PutBits(uint8_t* block, uint32_t& position, uint32_t value, uint32_t count)
		{
			for (uint32_t i = 0; i < count; i++, position++)
				block[position / 8] |= static_cast<uint8_t>(((value >> i) & 1u) << (position % 8));
		}

		using Color = std::array<float, 4>;

		// The nearest endpoint mode 6 can store for `value`: seven bits per channel plus one shared low bit.
		std::array<int, 4> Quantize(const Color& value, int& pbit)
		{
			std::array<int, 4> best{};
			float bestError = 1e30f;
			for (int p = 0; p < 2; p++)
			{
				std::array<int, 4> candidate{};
				float error = 0.0f;
				for (int c = 0; c < 4; c++)
				{
					candidate[c] = std::clamp(static_cast<int>(std::lround((value[c] - p) * 0.5f)), 0, 127) * 2 + p;
					error += (candidate[c] - value[c]) * (candidate[c] - value[c]);
				}
				if (error < bestError)
				{
					bestError = error;
					best = candidate;
					pbit = p;
				}
			}
			return best;
		}

		uint64_t FitIndices(const uint8_t* rgba, const std::array<int, 4>& low, const std::array<int, 4>& high, std::array<int, 16>& indices)
		{
			int palette[16][4];
			for (int i = 0; i < 16; i++)
			{
				for (int c = 0; c < 4; c++)
					palette[i][c] = ((64 - k_Weights[i]) * low[c] + k_Weights[i] * high[c] + 32) >> 6;
			}

			uint64_t total = 0;
			for (int texel = 0; texel < 16; texel++)
			{
				int bestError = INT32_MAX;
				for (int i = 0; i < 16; i++)
				{
					int error = 0;
					for (int c = 0; c < 4; c++)
					{
						const int difference = palette[i][c] - rgba[texel * 4 + c];
						error += difference * difference;
					}
					if (error < bestError)
					{
						bestError = error;
						indices[texel] = i;
					}
				}
				total += bestError;
			}
			return total;
		}

		void EncodeBlockBC4(const uint8_t* rgba, int channel, uint8_t* out)
		{
			int low = 255, high = 0;
			for (int texel = 0; texel < 16; texel++)
			{
				low = std::min<int>(low, rgba[texel * 4 + channel]);
				high = std::max<int>(high, rgba[texel * 4 + channel]);
			}

			std::memset(out, 0, 8);
			out[0] = static_cast<uint8_t>(high);
			out[1] = static_cast<uint8_t>(low);
			if (high == low)
				return; // every index 0

			int palette[8] = { high, low };
			for (int i = 2; i < 8; i++)
				palette[i] = ((8 - i) * high + (i - 1) * low + 3) / 7;

			uint32_t position = 16;
			for (int texel = 0; texel < 16; texel++)
			{
				const int value = rgba[texel * 4 + channel];
				int best = 0;
				for (int i = 1; i < 8; i++)
				{
					if (std::abs(palette[i] - value) < std::abs(palette[best] - value))
						best = i;
				}
				PutBits(out, position, static_cast<uint32_t>(best), 3);
			}
		}
	}

	void EncodeBlockBC7(const uint8_t* rgba, uint8_t* out)
	{
		// The line through the block's colours: the mean and the covariance's main axis.
		Color mean{};
		for (int texel = 0; texel < 16; texel++)
		{
			for (int c = 0; c < 4; c++)
				mean[c] += rgba[texel * 4 + c] / 16.0f;
		}

		float covariance[4][4] = {};
		Color axis{};
		for (int texel = 0; texel < 16; texel++)
		{
			Color d{};
			for (int c = 0; c < 4; c++)
				d[c] = rgba[texel * 4 + c] - mean[c];
			for (int i = 0; i < 4; i++)
			{
				for (int j = 0; j < 4; j++)
					covariance[i][j] += d[i] * d[j];
			}
		}
		// Power iteration, started on the channel that varies most so it cannot start orthogonal to the axis.
		int widest = 0;
		for (int c = 1; c < 4; c++)
		{
			if (covariance[c][c] > covariance[widest][widest])
				widest = c;
		}
		axis[widest] = 1.0f;
		for (int iteration = 0; iteration < 8; iteration++)
		{
			Color next{};
			for (int i = 0; i < 4; i++)
			{
				for (int j = 0; j < 4; j++)
					next[i] += covariance[i][j] * axis[j];
			}
			const float length = std::sqrt(next[0] * next[0] + next[1] * next[1] + next[2] * next[2] + next[3] * next[3]);
			if (length < 1e-6f)
				break;
			for (int c = 0; c < 4; c++)
				axis[c] = next[c] / length;
		}

		float minimum = 0.0f, maximum = 0.0f;
		for (int texel = 0; texel < 16; texel++)
		{
			float t = 0.0f;
			for (int c = 0; c < 4; c++)
				t += (rgba[texel * 4 + c] - mean[c]) * axis[c];
			minimum = std::min(minimum, t);
			maximum = std::max(maximum, t);
		}

		Color start{}, end{};
		for (int c = 0; c < 4; c++)
		{
			start[c] = std::clamp(mean[c] + axis[c] * minimum, 0.0f, 255.0f);
			end[c] = std::clamp(mean[c] + axis[c] * maximum, 0.0f, 255.0f);
		}

		int lowBit = 0, highBit = 0;
		std::array<int, 4> low = Quantize(start, lowBit);
		std::array<int, 4> high = Quantize(end, highBit);
		std::array<int, 16> indices{};
		const uint64_t error = FitIndices(rgba, low, high, indices);

		// One least-squares pass: the endpoints that best explain the texels at the chosen indices.
		float aa = 0.0f, ab = 0.0f, bb = 0.0f;
		Color at{}, bt{};
		for (int texel = 0; texel < 16; texel++)
		{
			const float b = k_Weights[indices[texel]] / 64.0f;
			const float a = 1.0f - b;
			aa += a * a;
			ab += a * b;
			bb += b * b;
			for (int c = 0; c < 4; c++)
			{
				at[c] += a * rgba[texel * 4 + c];
				bt[c] += b * rgba[texel * 4 + c];
			}
		}
		if (const float determinant = aa * bb - ab * ab; std::abs(determinant) > 1e-6f)
		{
			for (int c = 0; c < 4; c++)
			{
				start[c] = std::clamp((at[c] * bb - bt[c] * ab) / determinant, 0.0f, 255.0f);
				end[c] = std::clamp((bt[c] * aa - at[c] * ab) / determinant, 0.0f, 255.0f);
			}
			int refinedLowBit = 0, refinedHighBit = 0;
			const std::array<int, 4> refinedLow = Quantize(start, refinedLowBit);
			const std::array<int, 4> refinedHigh = Quantize(end, refinedHighBit);
			std::array<int, 16> refinedIndices{};
			if (FitIndices(rgba, refinedLow, refinedHigh, refinedIndices) < error)
			{
				low = refinedLow;
				high = refinedHigh;
				lowBit = refinedLowBit;
				highBit = refinedHighBit;
				indices = refinedIndices;
			}
		}

		// The first texel's index is stored in three bits, so its top bit must be clear: swap the ends if not.
		if (indices[0] >= 8)
		{
			std::swap(low, high);
			std::swap(lowBit, highBit);
			for (int& index : indices)
				index = 15 - index;
		}

		std::memset(out, 0, 16);
		uint32_t position = 0;
		PutBits(out, position, 1u << 6, 7); // mode 6
		for (int c = 0; c < 4; c++)
		{
			PutBits(out, position, static_cast<uint32_t>(low[c] >> 1), 7);
			PutBits(out, position, static_cast<uint32_t>(high[c] >> 1), 7);
		}
		PutBits(out, position, static_cast<uint32_t>(lowBit), 1);
		PutBits(out, position, static_cast<uint32_t>(highBit), 1);
		for (int texel = 0; texel < 16; texel++)
			PutBits(out, position, static_cast<uint32_t>(indices[texel]), texel == 0 ? 3 : 4);
	}

	void EncodeBlockBC5(const uint8_t* rgba, uint8_t* out)
	{
		EncodeBlockBC4(rgba, 0, out);
		EncodeBlockBC4(rgba, 1, out + 8);
	}

	Image Halve(const Image& source, Content content)
	{
		Image result;
		result.Width = std::max(1u, source.Width / 2);
		result.Height = std::max(1u, source.Height / 2);
		result.Pixels.resize(static_cast<size_t>(result.Width) * result.Height * 4);

		for (uint32_t y = 0; y < result.Height; y++)
		{
			// An odd side gives its last row or column to the last texel, so nothing is dropped.
			const uint32_t y0 = y * 2;
			const uint32_t y1 = y + 1 == result.Height ? source.Height : y0 + 2;
			for (uint32_t x = 0; x < result.Width; x++)
			{
				const uint32_t x0 = x * 2;
				const uint32_t x1 = x + 1 == result.Width ? source.Width : x0 + 2;

				float sum[4] = {};
				float count = 0.0f;
				for (uint32_t sy = y0; sy < y1; sy++)
				{
					for (uint32_t sx = x0; sx < x1; sx++, count += 1.0f)
					{
						const uint8_t* texel = &source.Pixels[(static_cast<size_t>(sy) * source.Width + sx) * 4];
						for (int c = 0; c < 4; c++)
							sum[c] += content == Content::Color && c < 3 ? ToLinear(texel[c]) : texel[c] / 255.0f;
					}
				}
				for (float& channel : sum)
					channel /= count;

				uint8_t* texel = &result.Pixels[(static_cast<size_t>(y) * result.Width + x) * 4];
				if (content == Content::Color)
				{
					for (int c = 0; c < 3; c++)
						texel[c] = ToSRGB(sum[c]);
				}
				else if (content == Content::Normal)
				{
					float normal[3] = { sum[0] * 2.0f - 1.0f, sum[1] * 2.0f - 1.0f, sum[2] * 2.0f - 1.0f };
					const float length = std::sqrt(normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);
					for (int c = 0; c < 3; c++)
						texel[c] = ToByte(length > 1e-5f ? normal[c] / length * 0.5f + 0.5f : sum[c]);
				}
				else
				{
					for (int c = 0; c < 3; c++)
						texel[c] = ToByte(sum[c]);
				}
				texel[3] = ToByte(sum[3]);
			}
		}
		return result;
	}

	Image Shrink(Image image, uint32_t maxSize, Content content)
	{
		while (maxSize > 0 && std::max(image.Width, image.Height) > maxSize)
			image = Halve(image, content);
		return image;
	}

	std::vector<uint8_t> EncodeChain(Image image, bool bc5, Content content, uint32_t& outMipCount)
	{
		std::vector<uint8_t> result;
		outMipCount = 0;
		if (image.Width == 0 || image.Height == 0 || image.Pixels.size() < static_cast<size_t>(image.Width) * image.Height * 4)
			return result;

		while (true)
		{
			const uint32_t blocksWide = (image.Width + 3) / 4;
			const uint32_t blocksHigh = (image.Height + 3) / 4;
			size_t offset = result.size();
			result.resize(offset + static_cast<size_t>(blocksWide) * blocksHigh * 16);

			for (uint32_t blockY = 0; blockY < blocksHigh; blockY++)
			{
				for (uint32_t blockX = 0; blockX < blocksWide; blockX++, offset += 16)
				{
					uint8_t block[64];
					for (uint32_t texel = 0; texel < 16; texel++)
					{
						// Blocks past an edge repeat the last row and column.
						const uint32_t x = std::min(blockX * 4 + texel % 4, image.Width - 1);
						const uint32_t y = std::min(blockY * 4 + texel / 4, image.Height - 1);
						std::memcpy(block + texel * 4, &image.Pixels[(static_cast<size_t>(y) * image.Width + x) * 4], 4);
					}

					if (bc5)
						EncodeBlockBC5(block, result.data() + offset);
					else
						EncodeBlockBC7(block, result.data() + offset);
				}
			}

			outMipCount++;
			if (image.Width == 1 && image.Height == 1)
				return result;
			image = Halve(image, content);
		}
	}
}

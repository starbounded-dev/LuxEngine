// Decodes what TextureCompression encodes and checks the error, the mip chain and the averaging.
#include "Lux/Asset/TextureCompression.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace TC = Lux::TextureCompression;

#define CHECK(condition) do { if (!(condition)) { std::printf("FAIL line %d: %s\n", __LINE__, #condition); std::exit(1); } } while (false)

static uint32_t Bits(const uint8_t* block, uint32_t& position, uint32_t count)
{
	uint32_t value = 0;
	for (uint32_t i = 0; i < count; i++, position++)
		value |= ((block[position / 8] >> (position % 8)) & 1u) << i;
	return value;
}

static void DecodeBC7(const uint8_t* block, uint8_t* rgba)
{
	static const int weights[16] = { 0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64 };
	uint32_t position = 0;
	CHECK(Bits(block, position, 7) == 1u << 6); // mode 6
	int ends[2][4];
	for (int c = 0; c < 4; c++)
	{
		ends[0][c] = Bits(block, position, 7) << 1;
		ends[1][c] = Bits(block, position, 7) << 1;
	}
	for (auto& end : ends)
	{
		const int p = Bits(block, position, 1);
		for (int c = 0; c < 4; c++)
			end[c] |= p;
	}
	for (int texel = 0; texel < 16; texel++)
	{
		const int w = weights[Bits(block, position, texel == 0 ? 3 : 4)];
		for (int c = 0; c < 4; c++)
			rgba[texel * 4 + c] = static_cast<uint8_t>(((64 - w) * ends[0][c] + w * ends[1][c] + 32) >> 6);
	}
}

static void DecodeBC4(const uint8_t* block, uint8_t* rgba, int channel)
{
	const int high = block[0], low = block[1];
	int palette[8] = { high, low };
	for (int i = 2; i < 8; i++)
		palette[i] = high > low ? ((8 - i) * high + (i - 1) * low) / 7 : high;
	uint32_t position = 16;
	for (int texel = 0; texel < 16; texel++)
		rgba[texel * 4 + channel] = static_cast<uint8_t>(palette[Bits(block, position, 3)]);
}

// Peak signal to noise ratio of the top level over `channels` channels, in decibels.
static double PSNR(const TC::Image& image, const std::vector<uint8_t>& blocks, bool bc5, int channels)
{
	double error = 0.0;
	const uint32_t blocksWide = (image.Width + 3) / 4;
	for (uint32_t y = 0; y < image.Height; y++)
	{
		for (uint32_t x = 0; x < image.Width; x++)
		{
			const uint8_t* block = &blocks[((y / 4) * blocksWide + x / 4) * 16];
			uint8_t decoded[64] = {};
			if (bc5)
			{
				DecodeBC4(block, decoded, 0);
				DecodeBC4(block + 8, decoded, 1);
			}
			else
				DecodeBC7(block, decoded);
			for (int c = 0; c < channels; c++)
			{
				const double d = double(decoded[((y % 4) * 4 + x % 4) * 4 + c]) - image.Pixels[(y * image.Width + x) * 4 + c];
				error += d * d;
			}
		}
	}
	const double mse = error / (double(image.Width) * image.Height * channels);
	return mse == 0.0 ? 99.0 : 10.0 * std::log10(255.0 * 255.0 / mse);
}

static TC::Image Make(uint32_t width, uint32_t height)
{
	TC::Image image{ width, height, std::vector<uint8_t>(size_t(width) * height * 4) };
	for (uint32_t y = 0; y < height; y++)
	{
		for (uint32_t x = 0; x < width; x++)
		{
			uint8_t* t = &image.Pixels[(y * width + x) * 4];
			t[0] = uint8_t(x * 255 / std::max(1u, width - 1));
			t[1] = uint8_t(y * 255 / std::max(1u, height - 1));
			t[2] = uint8_t(128 + 100 * std::sin(x * 0.2) * std::cos(y * 0.15));
			t[3] = uint8_t(255 - x % 64);
		}
	}
	return image;
}

int main()
{
	// Sizes that are not multiples of four, down to a single texel.
	for (const auto [width, height] : { std::pair{ 128u, 128u }, std::pair{ 70u, 33u }, std::pair{ 1u, 1u } })
	{
		const TC::Image image = Make(width, height);
		uint32_t mips = 0;
		const std::vector<uint8_t> bc7 = TC::EncodeChain(image, false, TC::Content::Data, mips);
		size_t expected = 0;
		uint32_t levels = 0;
		for (uint32_t w = width, h = height;; w = std::max(1u, w / 2), h = std::max(1u, h / 2))
		{
			expected += size_t((w + 3) / 4) * ((h + 3) / 4) * 16;
			levels++;
			if (w == 1 && h == 1)
				break;
		}
		CHECK(mips == levels);
		CHECK(bc7.size() == expected);
		const double colour = PSNR(image, bc7, false, 4);
		const std::vector<uint8_t> bc5 = TC::EncodeChain(image, true, TC::Content::Normal, mips);
		CHECK(bc5.size() == expected);
		const double normal = PSNR(image, bc5, true, 2);
		std::printf("%ux%u: BC7 %.1f dB, BC5 %.1f dB\n", width, height, colour, normal);
		CHECK(colour > 36.0);
		CHECK(normal > 45.0);
	}

	// A flat block is stored exactly, or one step off where the shared low bit disagrees between channels.
	uint8_t flat[64], block[16], decoded[64];
	for (int texel = 0; texel < 16; texel++)
	{
		flat[texel * 4] = 200;
		flat[texel * 4 + 1] = 37;
		flat[texel * 4 + 2] = 0;
		flat[texel * 4 + 3] = 255;
	}
	TC::EncodeBlockBC7(flat, block);
	DecodeBC7(block, decoded);
	for (int i = 0; i < 64; i++)
		CHECK(std::abs(int(decoded[i]) - int(flat[i])) <= 1);

	// Black and white average to linear half grey (188 encoded) as colour, to 128 as data.
	const TC::Image pair{ 2, 1, { 0, 0, 0, 255, 255, 255, 255, 255 } };
	CHECK(TC::Halve(pair, TC::Content::Color).Pixels[0] == 188);
	CHECK(TC::Halve(pair, TC::Content::Data).Pixels[0] == 128);

	// MaxSize halves until the longest side fits.
	const TC::Image shrunk = TC::Shrink(Make(300, 100), 128, TC::Content::Color);
	CHECK(shrunk.Width == 75 && shrunk.Height == 25);

	std::printf("PASS\n");
	return 0;
}

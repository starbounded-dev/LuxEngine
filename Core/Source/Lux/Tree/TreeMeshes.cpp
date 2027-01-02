// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "TreeMeshes.h"

#include "Lux/Asset/AssetManager.h"
#include "Lux/Core/JobSystem.h"
#include "Lux/Renderer/MaterialAsset.h"
#include "Lux/Renderer/Mesh.h"
#include "Lux/Renderer/Texture.h"

#include <stb_image.h>
#include <glm/gtc/color_space.hpp>

#include <unordered_map>
#include <unordered_set>

namespace Lux {

	uint64_t TreeMeshDesc::Hash() const
	{
		uint64_t hash = 14695981039346656037ull;
		auto add = [&hash](const void* data, size_t size)
		{
			for (size_t i = 0; i < size; i++)
				hash = (hash ^ static_cast<const uint8_t*>(data)[i]) * 1099511628211ull;
		};
		static_assert(sizeof(TreeParameters) % 4 == 0, "hashed as raw bytes: keep it free of padding");
		const uint64_t bark = BarkMaterial, leaf = LeafMaterial;
		add(&Parameters, sizeof(Parameters));
		add(&Look, sizeof(Look));
		add(&Seed, sizeof(Seed));
		add(&Quality, sizeof(Quality));
		add(&bark, sizeof(bark));
		add(&leaf, sizeof(leaf));
		return hash;
	}

	namespace {

		// ---- Painted pictures ----

		float Noise(uint32_t seed, int32_t x, int32_t y)
		{
			uint32_t h = (uint32_t)x * 0x9E3779B9u ^ (uint32_t)y * 0x85EBCA6Bu ^ seed * 0xC2B2AE35u;
			h = (h ^ (h >> 16)) * 0x7FEB352Du;
			return float((h ^ (h >> 15)) >> 8) / 16777216.0f;
		}

		// Smooth noise that repeats after `px` by `py` cells.
		float Tiled(uint32_t seed, float x, float y, int32_t px, int32_t py)
		{
			const int32_t i = (int32_t)std::floor(x), j = (int32_t)std::floor(y);
			const float a = glm::smoothstep(0.0f, 1.0f, x - i), b = glm::smoothstep(0.0f, 1.0f, y - j);
			auto at = [&](int32_t di, int32_t dj) { return Noise(seed, ((i + di) % px + px) % px, ((j + dj) % py + py) % py); };
			return glm::mix(glm::mix(at(0, 0), at(1, 0), a), glm::mix(at(0, 1), at(1, 1), a), b);
		}

		struct Image
		{
			uint32_t Width, Height;
			std::vector<uint32_t> Pixels;
		};

		uint32_t Pack(const glm::vec3& colour, float alpha = 1.0f)
		{
			return glm::packUnorm4x8(glm::vec4(glm::clamp(colour, 0.0f, 1.0f), alpha));
		}

		constexpr uint32_t BarkSize = 512; // one repeat: about 0.8 m round, 1 m up

		// Bark as a height, 0 in the furrows: long plates for conifers and oaks, smooth skin for an aspen.
		float BarkHeight(TreeSpecies look, float u, float v)
		{
			const float warp = (Tiled(3u, u * 8, v * 8, 8, 8) - 0.5f) * 0.9f;
			const float ridges = std::abs(Tiled(5u, u * 14 + warp, v * 3 + warp * 0.3f, 14, 3) * 2.0f - 1.0f);
			const float cracks = std::abs(Tiled(7u, u * 6 + warp, v * 12 + warp, 6, 12) * 2.0f - 1.0f);
			const float grain = Tiled(9u, u * 64, v * 32, 64, 32);
			if (look == TreeSpecies::QuakingAspen)
				return 0.8f + 0.2f * grain;
			return glm::clamp(glm::smoothstep(0.0f, 0.45f, ridges) * 0.75f + glm::smoothstep(0.0f, 0.2f, cracks) * 0.15f + grain * 0.2f - 0.05f, 0.0f, 1.0f);
		}

		void PaintBark(TreeSpecies look, Image& colour, Image& normal)
		{
			colour = { BarkSize, BarkSize, std::vector<uint32_t>((size_t)BarkSize * BarkSize) };
			normal = colour;
			glm::vec3 light(0.30f, 0.24f, 0.19f), dark(0.09f, 0.07f, 0.055f);
			if (look == TreeSpecies::QuakingAspen)
				light = { 0.74f, 0.73f, 0.62f }, dark = { 0.34f, 0.32f, 0.25f };
			else if (look == TreeSpecies::Spruce)
				light = { 0.34f, 0.27f, 0.22f }, dark = { 0.10f, 0.075f, 0.06f };
			else if (look == TreeSpecies::BlackTupelo)
				light = { 0.29f, 0.26f, 0.23f };
			for (uint32_t y = 0; y < BarkSize; y++)
			{
				for (uint32_t x = 0; x < BarkSize; x++)
				{
					const float u = float(x) / BarkSize, v = float(y) / BarkSize;
					const float height = BarkHeight(look, u, v);
					const float patch = Tiled(11u, u * 5, v * 5, 5, 5);
					glm::vec3 c = glm::mix(dark, light, height) * (0.8f + 0.4f * patch) * (0.9f + 0.2f * Noise(13u, (int32_t)x, (int32_t)y));
					if (look == TreeSpecies::QuakingAspen)
					{
						// Dark level scars and knots, more of them in some places.
						const float scar = Tiled(17u, u * 14, v * 110, 14, 110) * Tiled(19u, u * 4, v * 14, 4, 14);
						const float knot = Tiled(21u, u * 5 + Tiled(22u, u * 32, v * 32, 32, 32), v * 9, 5, 9);
						c = glm::mix(c, dark * 0.5f, std::max(glm::smoothstep(0.42f, 0.55f, scar), glm::smoothstep(0.8f, 0.88f, knot)));
					}
					else
						c = glm::mix(c, c * glm::vec3(0.75f, 0.95f, 0.6f), glm::smoothstep(0.55f, 0.8f, patch) * height * 0.6f); // lichen
					colour.Pixels[(size_t)y * BarkSize + x] = Pack(c);

					const float depth = look == TreeSpecies::QuakingAspen ? 1.0f : 7.0f;
					const float du = BarkHeight(look, u + 1.0f / BarkSize, v) - BarkHeight(look, u - 1.0f / BarkSize, v);
					const float dv = BarkHeight(look, u, v + 1.0f / BarkSize) - BarkHeight(look, u, v - 1.0f / BarkSize);
					const glm::vec3 n = glm::normalize(glm::vec3(-du * depth, -dv * depth, 1.0f));
					normal.Pixels[(size_t)y * BarkSize + x] = Pack(n * 0.5f + 0.5f);
				}
			}
		}

		constexpr uint32_t LeafSize = 256;

		// Half the leaf's width at `v` (0 stalk, 1 tip), in shares of the picture's width.
		float LeafOutline(TreeSpecies look, float v)
		{
			const float t = glm::clamp((v - 0.12f) / 0.86f, 0.0f, 1.0f);
			if (v < 0.12f || v > 0.98f)
				return 0.0f;
			switch (look)
			{
			case TreeSpecies::QuakingAspen: return 0.47f * std::pow(std::sin(3.14159f * std::pow(t, 0.75f)), 0.6f) + 0.012f * std::sin(t * 90.0f);
			case TreeSpecies::CaliforniaOak: return 0.46f * std::pow(std::sin(3.14159f * t), 0.55f) * (0.72f + 0.28f * std::abs(std::sin(t * 11.0f)));
			case TreeSpecies::WeepingWillow: return 0.45f * std::pow(std::sin(3.14159f * t), 0.8f);
			default: return 0.46f * std::pow(std::sin(3.14159f * std::pow(t, 0.9f)), 0.7f);
			}
		}

		Image PaintLeaf(TreeSpecies look)
		{
			Image image{ LeafSize, LeafSize, std::vector<uint32_t>((size_t)LeafSize * LeafSize, 0) };
			glm::vec3 base(0.16f, 0.30f, 0.07f);
			if (look == TreeSpecies::QuakingAspen)
				base = { 0.27f, 0.40f, 0.08f };
			else if (look == TreeSpecies::WeepingWillow)
				base = { 0.30f, 0.43f, 0.13f };
			else if (look == TreeSpecies::CaliforniaOak)
				base = { 0.15f, 0.25f, 0.06f };
			else if (look == TreeSpecies::Spruce)
				base = { 0.09f, 0.20f, 0.10f };

			// Every pixel gets the leaf's colour, so shrinking the picture does not rim leaves with black.
			for (uint32_t y = 0; y < LeafSize; y++)
			{
				for (uint32_t x = 0; x < LeafSize; x++)
				{
					const float u = (x + 0.5f) / LeafSize, v = (y + 0.5f) / LeafSize, side = std::abs(u - 0.5f);
					const float blotch = Tiled(23u, u * 6, v * 6, 6, 6);
					glm::vec3 c = base * (0.8f + 0.45f * blotch) * (0.92f + 0.16f * Noise(29u, (int32_t)x, (int32_t)y));
					float alpha = 0.0f;
					if (look == TreeSpecies::Spruce)
					{
						// A twig with needles leaning towards its tip on both sides.
						const float needle = std::abs(std::fmod((v - side * 0.55f) * 34.0f + 68.0f, 1.0f) - 0.5f);
						const float reach = 0.47f * std::pow(std::sin(3.14159f * glm::clamp(v * 0.92f + 0.05f, 0.0f, 1.0f)), 0.45f);
						if (side < 0.022f)
							alpha = 1.0f, c = { 0.17f, 0.12f, 0.06f };
						else if (side < reach * (0.8f + 0.3f * Noise(31u, int((v - side * 0.55f) * 34.0f), u < 0.5f ? 0 : 1)) && needle < 0.33f)
							alpha = 1.0f, c *= 1.0f + 0.5f * side;
					}
					else
					{
						alpha = side < LeafOutline(look, v) ? 1.0f : 0.0f;
						const float vein = std::abs(std::fmod((v - side * 0.9f) * 8.0f + 16.0f, 1.0f) - 0.5f);
						if (vein < 0.045f)
							c *= 1.25f;
						if (side < 0.012f && v < 0.85f)
							c = base * 1.55f;
						if (v < 0.14f && side < 0.016f)
							alpha = 1.0f, c = base * glm::vec3(1.6f, 1.3f, 1.0f);
					}
					image.Pixels[(size_t)y * LeafSize + x] = Pack(c, alpha);
				}
			}
			return image;
		}

		// The engine's ambientCG pictures (Resources/Trees). The painted ones stand in where they are missing.
		bool LoadPicture(TreeSpecies look, const char* what, Image& out)
		{
			constexpr const char* names[] = { "aspen", "tupelo", "willow", "oak", "spruce" };
			const std::string path = std::string("Resources/Trees/") + names[(size_t)look] + what;
			int width = 0, height = 0, channels = 0;
			stbi_uc* pixels = stbi_load(path.c_str(), &width, &height, &channels, 4);
			if (!pixels)
			{
				LUX_CORE_WARN_TAG("Trees", "Missing '{}'; using a painted picture.", path);
				return false;
			}
			out = { (uint32_t)width, (uint32_t)height, {} };
			out.Pixels.assign((const uint32_t*)pixels, (const uint32_t*)pixels + (size_t)width * height);
			stbi_image_free(pixels);
			return true;
		}

		Image LeafPicture(TreeSpecies look)
		{
			Image image;
			return LoadPicture(look, "_leaf.png", image) && image.Width == LeafSize && image.Height == LeafSize ? image : PaintLeaf(look);
		}

		// One leaf to a card gives thin, flat crowns: each card carries a tuft of leaves (or twigs) on a stalk.
		// What sets one species' foliage apart. Colours are sRGB; sizes are shares of a sprig's picture.
		struct Foliage
		{
			glm::vec3 Colour, Young; // leaves vary between the two
			float Length, Width;     // of a leaf, and its width to length
			int Leaves;              // on each of a sprig's three twigs
			float Spread;            // how far the leaves stand off their twig, radians
		};

		constexpr Foliage Foliages[(size_t)TreeSpecies::Count] = {
			{ { 0.29f, 0.45f, 0.15f }, { 0.48f, 0.60f, 0.21f }, 0.15f, 0.95f, 10, 1.1f }, // aspen: small, round, yellow green
			{ { 0.16f, 0.31f, 0.08f }, { 0.34f, 0.44f, 0.12f }, 0.20f, 0.55f, 9, 1.0f },  // tupelo: oval, deep glossy green
			{ { 0.22f, 0.32f, 0.15f }, { 0.40f, 0.50f, 0.23f }, 0.065f, 0.7f, 52, 0.75f }, // willow: long, narrow, grey green
			{ { 0.25f, 0.34f, 0.155f }, { 0.56f, 0.62f, 0.245f }, 0.15f, 0.62f, 12, 1.0f }, // live oak: deep green with lighter new growth
			{ { 0.18f, 0.28f, 0.13f }, { 0.36f, 0.46f, 0.20f }, 0.42f, 0.62f, 4, 0.8f } };  // spruce: olive green sprays of needles

		float Luminance(uint32_t pixel)
		{
			return glm::dot(glm::vec3(glm::unpackUnorm4x8(pixel)), glm::vec3(0.3f, 0.6f, 0.1f));
		}

		// The leaf's own light and shade, kept when it is given its species' colour.
		float MeanLuminance(const Image& leaf)
		{
			float sum = 0.0f;
			size_t count = 0;
			for (uint32_t pixel : leaf.Pixels)
			{
				if ((pixel >> 24) > 127)
				{
					sum += Luminance(pixel);
					count++;
				}
			}
			return count ? std::max(sum / count, 0.01f) : 1.0f;
		}

		// The photographed stalk isn't necessarily centred. Align it with the twig even
		// when using a painted replacement for a missing photograph.
		float StalkCentre(const Image& leaf)
		{
			for (uint32_t y = 0; y < leaf.Height; y++)
			{
				float sum = 0.0f;
				uint32_t count = 0;
				for (uint32_t x = 0; x < leaf.Width; x++)
				{
					if (leaf.Pixels[static_cast<size_t>(y) * leaf.Width + x] >> 24 > 127)
					{
						sum += x + 0.5f;
						count++;
					}
				}
				if (count)
					return sum / (count * leaf.Width);
			}
			return 0.5f;
		}

		// Rotate the leaf's fold and the relief of its veins into the sprig's tangent frame.
		// The alpha channel is the fraction of backlight admitted by the blade.
		uint32_t LeafDetail(const Image& leaf, int32_t x, int32_t y, const glm::vec2& along, const glm::vec2& tilt, float light)
		{
			auto value = [&](int32_t dx, int32_t dy)
			{
				const int32_t edge = static_cast<int32_t>(LeafSize) - 1;
				const uint32_t pixel = leaf.Pixels[glm::clamp(y + dy, 0, edge) * LeafSize + glm::clamp(x + dx, 0, edge)];
				return Luminance(pixel);
			};
			const glm::vec2 relief(value(-1, 0) - value(1, 0), value(0, -1) - value(0, 1));
			const glm::vec2 uv = (glm::vec2(x, y) + 0.5f) / static_cast<float>(LeafSize);
			const glm::vec2 curve(0.28f * (1.0f - 2.0f * uv.x), 0.55f * (uv.y - 0.5f));
			const glm::vec2 slope = tilt + curve + relief * 2.8f;
			const glm::vec2 side(along.y, -along.x);
			const glm::vec3 normal = glm::normalize(glm::vec3(side * slope.x + along * slope.y, 1.0f));
			// Approximate optical depth from the midrib, secondary veins and photographed relief.
			const float lateral = std::abs(uv.x - 0.5f);
			const float rib = 1.0f - glm::smoothstep(0.005f, 0.024f, lateral);
			const float vein = 1.0f - glm::smoothstep(0.0f, 0.12f, std::abs(std::sin(24.0f * (uv.y - 0.55f * lateral))));
			const float thickness = 0.13f + rib + 0.42f * vein + 0.45f * glm::length(relief);
			return Pack(normal * 0.5f + 0.5f, glm::clamp(light * std::exp(-thickness), 0.12f, 1.0f));
		}

		// The last cell on a broadleaf holds one large blade for the nearest level.
		// Each of the others carries a forked twig of many smaller leaves.
		Image PaintSprig(TreeSpecies look, Image& detail)
		{
			const Image leaf = LeafPicture(look);
			const Foliage& foliage = Foliages[(size_t)look];
			const float mean = MeanLuminance(leaf);
			constexpr uint32_t Cell = LeafSize * 2, Size = Cell * 2;
			const bool broadleaf = GetTreePreset(look).BladeLength > 0.0f;
			const float stalk = broadleaf ? StalkCentre(leaf) : 0.5f;
			// Outside the leaves the colour is a leaf's, so the smaller mips get no pale edges.
			const glm::vec3 padding = glm::mix(foliage.Colour, foliage.Young, broadleaf ? 0.45f : 0.0f);
			Image out{ Size, Size, std::vector<uint32_t>(Size * Size, Pack(padding, 0.0f)) };
			detail = { Size, Size, std::vector<uint32_t>(Size * Size, Pack({ 0.5f, 0.5f, 1.0f }, 0.75f)) };
			const bool willow = look == TreeSpecies::WeepingWillow;
			const uint32_t seed = (uint32_t)look * 1009u;
			for (uint32_t cell = 0; cell < 4; cell++)
			{
				const uint32_t left = (cell % 2) * Cell, top = (cell / 2) * Cell;
				auto put = [&](const glm::vec2& from, const glm::vec2& to, float width, auto&& colour)
				{
					const float length = glm::length(to - from);
					const glm::vec2 up = (to - from) / length, side(up.y, -up.x);
					// Walk just the rotated rectangle's bounds, especially for fine stems.
					const glm::vec2 pad = glm::abs(side) * (0.5f * width);
					const glm::ivec2 low = glm::floor(glm::max(glm::min(from, to) - pad, glm::vec2(0.0f)) * static_cast<float>(Cell));
					const glm::ivec2 high = glm::ceil(glm::min(glm::max(from, to) + pad, glm::vec2(1.0f)) * static_cast<float>(Cell));
					for (int32_t y = low.y; y < high.y; y++)
					{
						for (int32_t x = low.x; x < high.x; x++)
						{
							const glm::vec2 p = glm::vec2(x + 0.5f, y + 0.5f) / float(Cell) - from;
							const float u = glm::dot(p, side) / width + 0.5f, v = glm::dot(p, up) / length;
							if (u >= 0.0f && u < 1.0f && v >= 0.0f && v < 1.0f)
								colour(u, v, (top + y) * Size + left + x);
						}
					}
				};
				auto stem = [&](const glm::vec2& from, const glm::vec2& to, float width)
				{
					put(from, to, width, [&](float u, float v, size_t index)
					{
						if (broadleaf && std::abs(u - 0.5f) > 0.5f - v * 0.23f)
							return;
						out.Pixels[index] = Pack({ 0.18f, 0.14f, 0.08f });
						detail.Pixels[index] = Pack({ 0.5f, 0.5f, 1.0f }, 0.0f);
					});
				};
				auto blade = [&](glm::vec2 foot, const glm::vec2& along, float length, float width, const glm::vec3& tint, const glm::vec2& tilt)
				{
					foot -= glm::vec2(along.y, -along.x) * ((stalk - 0.5f) * width);
					put(foot, foot + along * length, width, [&](float u, float v, size_t index)
					{
						const int32_t x = static_cast<int32_t>(u * LeafSize), y = static_cast<int32_t>(v * LeafSize);
						const uint32_t sample = leaf.Pixels[y * LeafSize + x];
						if ((sample >> 24) <= 127)
							return;
						const float light = Luminance(sample) / mean;
						out.Pixels[index] = Pack(tint * (broadleaf ? glm::clamp(1.0f + 1.8f * (light - 1.0f), 0.35f, 1.45f) : light));
						detail.Pixels[index] = LeafDetail(leaf, x, y, along, tilt, light);
					});
				};
				if (broadleaf && cell == 3)
				{
					stem({ 0.5f, 0.0f }, { 0.5f, 0.13f }, 0.028f);
					blade({ 0.5f, 0.09f }, { 0.0f, 1.0f }, 0.88f, 0.7f, glm::mix(foliage.Colour, foliage.Young, 0.65f), glm::vec2(0.0f));
					continue;
				}
				// A willow's strands hang side by side from the card's top edge (row 0), of different
				// lengths, with sky between them; the other species' twigs fork.
				glm::vec2 twigs[3][2] = { { { 0.5f, 0.0f }, { 0.5f, 0.8f } }, { { 0.5f, 0.18f }, { 0.2f, 0.7f } }, { { 0.5f, 0.36f }, { 0.8f, 0.76f } } };
				if (broadleaf)
				{
					twigs[0][1].x += 0.15f * (Noise(71u, cell, 0) - 0.5f);
					for (int t = 1; t < 3; t++)
					{
						twigs[t][0] = glm::mix(twigs[0][0], twigs[0][1], 0.16f + 0.36f * Noise(73u, cell, t));
						twigs[t][1].y = 0.53f + 0.21f * Noise(79u, cell, t);
					}
				}
				if (willow)
				{
					for (int t = 0; t < 3; t++)
					{
						const float x = 0.2f + 0.3f * t + 0.1f * (Noise(59u, cell * 3 + t, 0) - 0.5f);
						twigs[t][0] = { x, 0.0f };
						twigs[t][1] = { x + 0.08f * (Noise(61u, cell * 3 + t, 0) - 0.5f), 0.62f + 0.3f * Noise(67u, cell * 3 + t, 0) };
					}
				}
				for (int t = 0; t < 3; t++)
				{
					stem(twigs[t][0], twigs[t][1], 0.01f);
					for (int k = 0; k < foliage.Leaves; k++)
					{
						const uint32_t n = seed + cell * 97u + t * 31u + k;
						const bool tip = k == foliage.Leaves - 1;
						const glm::vec2 along = twigs[t][1] - twigs[t][0];
						const glm::vec2 foot = twigs[t][0] + along * (tip ? 1.0f : 0.12f + 0.88f * k / foliage.Leaves);
						const float angle = std::atan2(along.x, along.y) + (tip ? 0.0f : (k % 2 ? 1.0f : -1.0f) * foliage.Spread * (0.5f + 0.9f * Noise(41u, n, 0)));
						const float length = foliage.Length * (0.75f + 0.4f * Noise(43u, n, 0));
						const glm::vec3 tint = glm::mix(foliage.Colour, foliage.Young, Noise(53u, n, 0)) * (willow ? 0.55f + 0.85f * Noise(47u, n, 0) : 0.75f + 0.5f * Noise(47u, n, 0));
						const glm::vec2 tilt = (glm::vec2(Noise(83u, n, 0), Noise(89u, n, 0)) - 0.5f) * 1.3f;
						blade(foot, { std::sin(angle), std::cos(angle) }, length, length * foliage.Width, tint, tilt);
					}
				}
			}
			return out;
		}

		// ---- Assets ----

		constexpr float AlphaCut = 0.4f;

		// The four cells have different masks. Match each one's coverage after bilinear sampling:
		// a thin strand with texel centres just at the cutoff vanishes between those centres.
		float CoverageScale(const std::vector<uint32_t>& level, uint32_t size, uint32_t origin, float wanted)
		{
			const uint32_t cell = size / 2;
			std::array<uint32_t, 256> histogram{};
			auto alpha = [&](uint32_t x, uint32_t y)
			{
				return static_cast<float>(level[origin + std::min(y, cell - 1) * size + std::min(x, cell - 1)] >> 24);
			};
			for (uint32_t y = 0; y < cell; y++)
			{
				for (uint32_t x = 0; x < cell; x++)
				{
					const float a = alpha(x, y), b = alpha(x + 1, y);
					const float c = alpha(x, y + 1), d = alpha(x + 1, y + 1);
					for (float u : { 0.25f, 0.75f })
					{
						const float top = glm::mix(a, b, u), bottom = glm::mix(c, d, u);
						for (float v : { 0.25f, 0.75f })
							histogram[static_cast<uint32_t>(std::round(glm::mix(top, bottom, v)))]++;
					}
				}
			}
			uint32_t covered = 0;
			for (uint32_t bin = 255; bin > 0; bin--)
			{
				covered += histogram[bin];
				if (covered >= wanted * cell * cell * 4)
					return (AlphaCut * 255.0f + 0.5f) / bin;
			}
			return 1.0f;
		}

		uint32_t AppendCoveredMips(std::vector<uint32_t>& pixels, uint32_t size)
		{
			std::array<float, 4> wanted{};
			for (uint32_t y = 0; y < size; y++)
				for (uint32_t x = 0; x < size; x++)
					if ((pixels[y * size + x] >> 24) >= AlphaCut * 255.0f)
						wanted[(y / (size / 2)) * 2 + x / (size / 2)]++;
			for (float& coverage : wanted)
				coverage /= static_cast<float>(size * size / 4);

			std::vector<uint32_t> level = pixels;
			uint32_t mips = 1;
			// Beyond this point a willow strand is narrower than a texel. Keep its mask for
			// smaller footprints instead of averaging the entire sprig into one opacity.
			while (size > 64)
			{
				const uint32_t half = size / 2;
				std::vector<uint32_t> next(half * half);
				for (uint32_t y = 0; y < half; y++)
				{
					for (uint32_t x = 0; x < half; x++)
					{
						glm::vec4 sum(0.0f);
						for (uint32_t k = 0; k < 4; k++)
						{
							const glm::vec4 sample = glm::unpackUnorm4x8(level[(2 * y + k / 2) * size + 2 * x + k % 2]);
							sum += glm::vec4(glm::convertSRGBToLinear(glm::vec3(sample)), sample.a);
						}
						next[y * half + x] = glm::packUnorm4x8(glm::vec4(glm::convertLinearToSRGB(glm::vec3(sum) * 0.25f), sum.a * 0.25f));
					}
				}
				level = std::move(next);
				size = half;
				const uint32_t cell = size / 2;
				const size_t offset = pixels.size();
				pixels.resize(offset + level.size());
				for (uint32_t i = 0; i < 4; i++)
				{
					const uint32_t origin = (i / 2 * size + i % 2) * cell;
					const float scale = CoverageScale(level, size, origin, wanted[i]);
					for (uint32_t y = 0; y < cell; y++)
					{
						for (uint32_t x = 0; x < cell; x++)
						{
							const uint32_t index = origin + y * size + x;
							const uint32_t pixel = level[index];
							const uint32_t alpha = static_cast<uint32_t>(std::min(255.0f, std::round((pixel >> 24) * scale)));
							pixels[offset + index] = (pixel & 0x00FFFFFFu) | (alpha << 24);
						}
					}
				}
				mips++;
			}
			return mips;
		}

		AssetHandle MakeTexture(const Image& image, const char* name, TextureWrap wrap, bool linear, bool cutout = false)
		{
			TextureSpecification specification;
			specification.Format = ImageFormat::RGBA;
			specification.Width = image.Width;
			specification.Height = image.Height;
			specification.SamplerWrap = wrap;
			specification.MaxAnisotropy = 8.0f;
			specification.ForceLinear = linear;
			specification.DebugName = name;
			std::vector<uint32_t> pixels = image.Pixels;
			if (cutout)
			{
				// Upload directly as sRGB. An RGBA albedo would be converted from mip zero alone.
				LUX_CORE_VERIFY(image.Width == image.Height);
				specification.Format = ImageFormat::SRGBA;
				specification.StoredMips = AppendCoveredMips(pixels, image.Width);
				specification.GenerateMips = false;
			}
			Ref<Texture2D> texture = Texture2D::Create(specification, Buffer(pixels.data(), (uint64_t)pixels.size() * sizeof(uint32_t)));
			texture->Handle = {};
			AssetManager::AddMemoryOnlyAsset(texture);
			return texture->Handle;
		}

		AssetHandle BarkMaterial(TreeSpecies look, bool dead)
		{
			Image colour, normal;
			if (!LoadPicture(look, "_bark.jpg", colour) || !LoadPicture(look, "_normal.jpg", normal))
				PaintBark(look, colour, normal);
			auto material = Ref<MaterialAsset>::Create(false);
			// These two pictures are paler than a live oak's or a spruce's dark bark.
			const float shade = look == TreeSpecies::CaliforniaOak || look == TreeSpecies::Spruce ? 0.55f : 1.0f;
			// Dead wood weathers to a pale warm grey.
			material->SetAlbedoColor(dead ? glm::vec3(0.95f, 0.88f, 0.76f) * (0.5f + 0.5f * shade) : glm::vec3(shade));
			material->SetRoughness(0.92f);
			material->SetMetalness(0.0f);
			material->SetAlbedoMap(MakeTexture(colour, "Tree bark", TextureWrap::Repeat, false));
			material->SetNormalMap(MakeTexture(normal, "Tree bark normal", TextureWrap::Repeat, true));
			material->SetUseNormalMap(true);
			AssetManager::AddMemoryOnlyAsset(material);
			return material->Handle;
		}

		// No two trees quite the same green.
		const glm::vec3 LeafTints[] = { { 1.0f, 1.0f, 1.0f }, { 1.16f, 1.07f, 0.8f }, { 0.82f, 0.9f, 0.88f }, { 1.02f, 0.9f, 0.82f }, { 0.9f, 1.05f, 0.9f }, { 1.1f, 1.12f, 1.0f } };
		constexpr size_t TintCount = std::size(LeafTints);

		struct LeafPictures
		{
			AssetHandle Colour = 0, Detail = 0;
		};

		AssetHandle LeafMaterial(TreeSpecies look, size_t tint, LeafPictures& picture)
		{
			if (!picture.Colour || !AssetManager::IsAssetHandleValid(picture.Colour)
				|| (picture.Detail && !AssetManager::IsAssetHandleValid(picture.Detail)))
			{
				Image detail{};
				picture.Colour = MakeTexture(PaintSprig(look, detail), "Tree leaf", TextureWrap::Clamp, false, true);
				if (!detail.Pixels.empty())
					picture.Detail = MakeTexture(detail, "Leaf normal and transmission", TextureWrap::Clamp, true);
			}
			auto material = Ref<MaterialAsset>::Create(false);
			material->SetAlbedoMap(picture.Colour);
			material->SetAlbedoColor(LeafTints[tint]);
			material->SetRoughness(picture.Detail ? 0.53f : 0.75f);
			material->SetMetalness(0.0f);
			MaterialSurfaceParameters surface = material->GetSurfaceParameters();
			surface.AlphaMode = MaterialAlphaMode::Cutout;
			surface.AlphaThreshold = AlphaCut;
			surface.Specular = picture.Detail ? 0.27f : 0.0f;
			// Leaves let light through. Each has a face for each side rather than TwoSided, which would turn
			// the crown's soft normal down on the far side and black it out.
			surface.DiffuseTransmission = picture.Detail ? 0.32f : 0.25f;
			surface.DiffuseTransmissionColor = Foliages[(size_t)look].Young * LeafTints[tint] * 1.3f;
			if (picture.Detail)
			{
				material->SetNormalMap(picture.Detail);
				material->SetUseNormalMap(true);
				surface.DiffuseTransmissionMap = picture.Detail;
			}
			material->SetSurfaceParameters(surface);
			AssetManager::AddMemoryOnlyAsset(material);
			return material->Handle;
		}

		// ---- Meshes ----

		// Each level keeps the tree's shape: fewer, larger leaves and coarser, fewer tubes.
		// Far levels thin Cook-style (Cook et al. 2007): cards stop growing (MaxCardGrowth) so a distant
		// crown is many small cards, not a few metre-wide squares; LeafCountScale holds the projected
		// coverage the uncapped cards would have had; ThinInterior drops crown-interior leaves first, so
		// the shell -- what the eye actually reads at distance -- keeps its silhouette.
		constexpr struct Detail { float Quality; int32_t Stems; float Sides; int32_t Planes; float Radii; float MaxCard; float Thin, CountScale; } Levels[] = {
			{ 1.0f, 3, 1.0f, 2, 0.0f, 0.0f, 0.0f, 1.0f },
			{ 0.55f, 2, 0.6f, 2, 5.0f, 1.5f, 0.08f, 1.8f },
			{ 0.1f, 1, 0.45f, 2, 14.0f, 2.0f, 0.18f, 1.6f },
			{ 0.025f, 1, 0.35f, 2, 34.0f, 2.5f, 0.35f, 1.3f } };

		struct Built
		{
			AssetHandle Mesh = 0, Source = 0;
			size_t Bytes = 0;
			uint64_t Kind = 0, LastUsed = 0;
			uint32_t Seed = 0;
		};

		// Grown geometry, held once on the CPU and once on the GPU.
		constexpr size_t MemoryBudget = 768ull << 20;

		std::unordered_map<uint64_t, Built> s_Meshes;
		size_t s_Bytes = 0;
		uint64_t s_Calls = 0;
		bool s_ToldBudget = false;
		std::array<AssetHandle, (size_t)TreeSpecies::Count> s_Bark{}, s_DeadBark{};
		std::array<std::array<AssetHandle, TintCount>, (size_t)TreeSpecies::Count> s_Leaf{};
		std::array<LeafPictures, (size_t)TreeSpecies::Count> s_LeafPicture{};

		struct Geometry
		{
			std::vector<Vertex> Vertices;
			std::vector<Index> Indices;
			std::vector<std::vector<SubmeshLOD>> Lods;
			std::vector<VertexAttributes> Attributes;
		};

		// The costly part, free of assets so that any thread can run it.
		Geometry Grow(const TreeMeshDesc& desc, bool ownLeaves)
		{
			// Only the engine's leaf picture is an atlas of sprigs: an artist's own fills each card.
			TreeParameters parameters = desc.Parameters;
			if (ownLeaves)
				parameters.LeafAtlas = 1;

			// A dead tree is bark alone: no empty leaf submesh.
			const uint32_t partCount = parameters.Leaves <= 0.0f ? 1 : 2;
			Geometry out;
			out.Lods.resize(partCount);
			for (const Detail& detail : Levels)
			{
				TreeBuildSettings settings;
				settings.Quality = desc.Quality * detail.Quality;
				settings.MaxStemLevel = detail.Stems;
				settings.SideScale = detail.Sides;
				settings.LeafPlanes = detail.Planes;
				settings.MaxCardGrowth = detail.MaxCard;
				settings.ThinInterior = detail.Thin;
				settings.LeafCountScale = detail.CountScale;
				const TreeMesh tree = GenerateTree(parameters, desc.Seed, settings);
				const TreeGeometry* parts[2] = { &tree.Bark, &tree.Leaves };
				for (uint32_t part = 0; part < partCount; part++)
				{
					SubmeshLOD lod;
					lod.BaseVertex = (uint32_t)out.Vertices.size();
					lod.BaseIndex = (uint32_t)out.Indices.size() * 3u;
					lod.VertexCount = (uint32_t)parts[part]->Vertices.size();
					lod.IndexCount = (uint32_t)parts[part]->Indices.size();
					lod.DistanceMultiplier = detail.Radii;
					out.Lods[part].push_back(lod);
					for (const TreeVertex& v : parts[part]->Vertices)
					{
						VertexAttributes attributes = VertexAttributes::Default(v.Texcoord);
						attributes.Color = glm::packUnorm4x8(glm::vec4(glm::vec3(v.Light), 1.0f));
						out.Attributes.push_back(attributes);
						out.Vertices.push_back({ v.Position, v.Normal, v.Tangent, glm::cross(v.Normal, v.Tangent), v.Texcoord });
					}
					for (size_t i = 0; i + 2 < parts[part]->Indices.size(); i += 3)
						out.Indices.push_back({ parts[part]->Indices[i], parts[part]->Indices[i + 1], parts[part]->Indices[i + 2] });
				}
			}
			return out;
		}

		Built Assemble(const TreeMeshDesc& desc, const Geometry& geometry)
		{
			const size_t look = std::min((size_t)desc.Look, (size_t)TreeSpecies::Count - 1);
			AssetHandle materials[2] = { desc.BarkMaterial, desc.LeafMaterial };
			const bool leafless = desc.Parameters.Leaves <= 0.0f;
			if (!materials[0] || !AssetManager::IsAssetHandleValid(materials[0]))
			{
				AssetHandle& bark = (leafless ? s_DeadBark : s_Bark)[look];
				if (!bark || !AssetManager::IsAssetHandleValid(bark))
					bark = BarkMaterial((TreeSpecies)look, leafless);
				materials[0] = bark;
			}
			if (!leafless && (!materials[1] || !AssetManager::IsAssetHandleValid(materials[1])))
			{
				const size_t tint = (desc.Seed * 2654435761u >> 16) % TintCount;
				AssetHandle& leaf = s_Leaf[look][tint];
				if (!leaf || !AssetManager::IsAssetHandleValid(leaf))
					leaf = LeafMaterial((TreeSpecies)look, tint, s_LeafPicture[look]);
				materials[1] = leaf;
			}

			const auto& [vertices, indices, lods, attributes] = geometry;
			const uint32_t partCount = (uint32_t)lods.size();
			std::vector<Submesh> submeshes(partCount);

			for (uint32_t part = 0; part < partCount; part++)
			{
				Submesh& submesh = submeshes[part];
				submesh.BaseVertex = lods[part][0].BaseVertex;
				submesh.BaseIndex = lods[part][0].BaseIndex;
				submesh.VertexCount = lods[part][0].VertexCount;
				submesh.IndexCount = lods[part][0].IndexCount;
				submesh.MaterialIndex = part;
				submesh.Transform = glm::mat4(1.0f);
				submesh.BoundingBox.Min = glm::vec3(FLT_MAX);
				submesh.BoundingBox.Max = glm::vec3(-FLT_MAX);
				// Far levels grow larger cards, so culling and the LOD metric must cover every level.
				for (const SubmeshLOD& lod : lods[part])
				{
					for (uint32_t i = 0; i < lod.VertexCount; i++)
					{
						submesh.BoundingBox.Min = glm::min(submesh.BoundingBox.Min, vertices[lod.BaseVertex + i].Position);
						submesh.BoundingBox.Max = glm::max(submesh.BoundingBox.Max, vertices[lod.BaseVertex + i].Position);
					}
				}
				if (submesh.BoundingBox.Min.x > submesh.BoundingBox.Max.x)
				{
					submesh.BoundingBox.Min = glm::vec3(0.0f);
					submesh.BoundingBox.Max = glm::vec3(0.0f);
				}
			}

			auto source = Ref<MeshSource>::Create(vertices, indices, submeshes, lods, attributes);
			source->GetMaterials() = { materials[0] };
			if (!leafless)
				source->GetMaterials().push_back(materials[1]);
			AssetManager::AddMemoryOnlyAsset(source);
			auto mesh = Ref<StaticMesh>::Create(source->Handle, false);
			AssetManager::AddMemoryOnlyAsset(mesh);
			const size_t bytes = vertices.size() * (sizeof(Vertex) + sizeof(VertexAttributes)) + indices.size() * sizeof(Index);
			return { mesh->Handle, source->Handle, bytes };
		}

	}

	std::vector<AssetHandle> TreeMeshes::Get(const std::vector<TreeMeshDesc>& descs)
	{
		s_Calls++;
		// Another project's asset manager took its meshes with it: forget them, or their bytes stay counted
		// and a tree could be handed one that no longer exists.
		std::erase_if(s_Meshes, [](const auto& entry)
		{
			if (AssetManager::IsAssetHandleValid(entry.second.Mesh))
				return false;
			s_Bytes -= entry.second.Bytes;
			s_ToldBudget = false;
			return true;
		});
		std::vector<AssetHandle> handles(descs.size(), 0);
		std::vector<uint64_t> keys(descs.size()), kinds(descs.size());
		std::vector<size_t> missing;
		std::unordered_set<uint64_t> queued;
		for (size_t i = 0; i < descs.size(); i++)
		{
			const TreeMeshDesc& desc = descs[i];
			keys[i] = desc.Hash();
			kinds[i] = (((uint64_t)desc.Look << 8 | (uint64_t)(glm::clamp(desc.Age, 0.0f, 1.0f) * 4.0f) << 1 | (desc.Parameters.Fallen ? 1u : 0u)) << 1 | (desc.Parameters.Leaves <= 0.0f ? 1u : 0u)) ^ (uint64_t)desc.BarkMaterial ^ ((uint64_t)desc.LeafMaterial << 1);
			if (auto found = s_Meshes.find(keys[i]); found != s_Meshes.end())
			{
				found->second.LastUsed = s_Calls;
				handles[i] = found->second.Mesh;
			}
			else if (queued.insert(keys[i]).second)
				missing.push_back(i);
		}

		if (std::find(handles.begin(), handles.end(), AssetHandle(0)) == handles.end())
			return handles;

		// Shapes nothing has asked for lately (deleted trees, a dragged slider) make room for new ones.
		if (s_Bytes > MemoryBudget / 2)
		{
			std::erase_if(s_Meshes, [](const auto& entry)
			{
				const Built& built = entry.second;
				if (built.LastUsed + 120 > s_Calls)
					return false;
				AssetManager::RemoveAsset(built.Mesh);
				AssetManager::RemoveAsset(built.Source);
				s_Bytes -= built.Bytes;
				return true;
			});
		}

		constexpr size_t Batch = 32; // the most the budget can be passed by
		for (size_t first = 0; first < missing.size() && s_Bytes < MemoryBudget; first += Batch)
		{
			const size_t count = std::min(Batch, missing.size() - first);
			std::vector<Geometry> grown(count);
			std::vector<uint8_t> ownLeaves(count);
			for (size_t n = 0; n < count; n++)
				ownLeaves[n] = descs[missing[first + n]].LeafMaterial && AssetManager::IsAssetHandleValid(descs[missing[first + n]].LeafMaterial);
			JobSystem::ParallelFor(count, [&](size_t n) { grown[n] = Grow(descs[missing[first + n]], ownLeaves[n]); });
			for (size_t n = 0; n < count; n++)
			{
				const size_t i = missing[first + n];
				Built built = Assemble(descs[i], grown[n]);
				built.Kind = kinds[i];
				built.LastUsed = s_Calls;
				built.Seed = descs[i].Seed;
				s_Bytes += built.Bytes;
				s_Meshes[keys[i]] = built;
			}
		}

		std::unordered_map<uint64_t, std::vector<std::pair<uint32_t, AssetHandle>>> standIns; // by seed
		for (size_t i = 0; i < descs.size(); i++)
		{
			if (handles[i])
				continue;
			if (auto found = s_Meshes.find(keys[i]); found != s_Meshes.end())
			{
				handles[i] = found->second.Mesh;
				continue;
			}
			if (standIns.empty())
			{
				for (const auto& [key, built] : s_Meshes)
					standIns[built.Kind].emplace_back(built.Seed, built.Mesh);
				// By seed, which is the same every time the scene loads, unlike the handles.
				for (auto& [kind, meshes] : standIns)
					std::sort(meshes.begin(), meshes.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
			}
			if (const auto& same = standIns[kinds[i]]; !same.empty())
			{
				// The next seed up, so a shape added or freed moves few trees.
				auto next = std::lower_bound(same.begin(), same.end(), descs[i].Seed, [](const auto& entry, uint32_t seed) { return entry.first < seed; });
				handles[i] = (next == same.end() ? same.front() : *next).second;
				if (!s_ToldBudget)
				{
					LUX_CORE_WARN_TAG("Tree", "Tree shapes fill their {} MB: {} different ones are kept, further trees borrow one of their kind.", MemoryBudget >> 20, s_Meshes.size());
					s_ToldBudget = true;
				}
			}
			else
			{
				// The first of its kind is always grown.
				Built built = Assemble(descs[i], Grow(descs[i], descs[i].LeafMaterial && AssetManager::IsAssetHandleValid(descs[i].LeafMaterial)));
				built.Kind = kinds[i];
				built.LastUsed = s_Calls;
				built.Seed = descs[i].Seed;
				s_Bytes += built.Bytes;
				s_Meshes[keys[i]] = built;
				handles[i] = built.Mesh;
				standIns[kinds[i]].emplace_back(built.Seed, built.Mesh);
			}
		}
		return handles;
	}


}

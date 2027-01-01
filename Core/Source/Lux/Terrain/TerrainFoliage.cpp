// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "TerrainFoliage.h"

#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <cmath>

namespace Lux {

	namespace {

		float Next(uint32_t& state)
		{
			state = state * 1664525u + 1013904223u;
			return float(state >> 8) / 16777216.0f;
		}

		uint32_t Pack(const glm::vec3& colour) { return glm::packUnorm4x8(glm::vec4(colour, 1.0f)); }

		// A tapered stroke with round ends.
		void Stroke(FoliageImage& image, glm::vec2 from, glm::vec2 to, float width, float tip, const glm::vec3& colour)
		{
			const glm::vec2 low = glm::min(from, to) - width, high = glm::max(from, to) + width, along = to - from;
			for (int y = std::max((int)low.y, 0); y <= std::min((int)high.y + 1, (int)image.Height - 1); y++)
			{
				for (int x = std::max((int)low.x, 0); x <= std::min((int)high.x + 1, (int)image.Width - 1); x++)
				{
					const glm::vec2 p(x + 0.5f, y + 0.5f);
					const float t = std::clamp(glm::dot(p - from, along) / std::max(glm::dot(along, along), 1.0e-4f), 0.0f, 1.0f);
					if (glm::length(p - from - along * t) <= glm::mix(width, tip, t))
						image.Pixels[(size_t)y * image.Width + x] = Pack(colour);
				}
			}
		}

	}

	FoliageImage PaintSpruceBranch(uint32_t seed)
	{
		FoliageImage image{ 256, 128, std::vector<uint32_t>(256 * 128, 0) };
		uint32_t random = seed * 2654435761u + 7u;
		const glm::vec3 wood(0.20f, 0.22f, 0.10f);
		auto needles = [&](glm::vec2 from, glm::vec2 to)
		{
			const glm::vec2 along = glm::normalize(to - from);
			for (float d = 0.0f; d < glm::length(to - from); d += 2.5f)
			{
				for (const float side : { -1.0f, 1.0f })
				{
					const float angle = side * (0.75f + 0.45f * Next(random)), length = 8.0f + 6.0f * Next(random);
					const glm::vec2 way(along.x * std::cos(angle) - along.y * std::sin(angle), along.x * std::sin(angle) + along.y * std::cos(angle));
					const float shade = Next(random);
					const glm::vec2 foot = from + along * d;
					Stroke(image, foot, foot + way * length, 1.3f, 0.6f, glm::mix(glm::vec3(0.14f, 0.30f, 0.15f), glm::vec3(0.40f, 0.58f, 0.24f), shade * shade));
				}
			}
		};
		for (float x = 12.0f; x < 220.0f; x += 17.0f)
		{
			for (const float side : { -1.0f, 1.0f })
			{
				const float length = (1.0f - x / 256.0f) * 55.0f + 10.0f + 8.0f * Next(random);
				const glm::vec2 from(x + 6.0f * Next(random), 64.0f), to = from + glm::vec2(length * 0.65f, side * length * 0.76f);
				Stroke(image, from, to, 1.6f, 0.8f, wood);
				needles(from, to);
			}
		}
		Stroke(image, { 0.0f, 64.0f }, { 236.0f, 64.0f }, 3.5f, 1.0f, wood);
		needles({ 6.0f, 64.0f }, { 244.0f, 64.0f });
		return image;
	}

	FoliageImage PaintLeafSpray(uint32_t seed)
	{
		FoliageImage image{ 256, 256, std::vector<uint32_t>(256 * 256, 0) };
		uint32_t random = seed * 2246822519u + 3u;
		for (int k = 0; k < 90; k++)
		{
			const float angle = 6.2831853f * Next(random), reach = 108.0f * std::sqrt(Next(random));
			const glm::vec2 at = glm::vec2(128.0f) + glm::vec2(std::cos(angle), std::sin(angle)) * reach;
			const float turn = 6.2831853f * Next(random);
			const glm::vec2 stem = at - glm::vec2(std::cos(turn), std::sin(turn)) * 12.0f, point = at + glm::vec2(std::cos(turn), std::sin(turn)) * 14.0f;
			const glm::vec3 leaf = glm::mix(glm::vec3(0.20f, 0.34f, 0.08f), glm::vec3(0.52f, 0.66f, 0.22f), Next(random));
			Stroke(image, stem, at, 1.0f, 9.0f, leaf);
			Stroke(image, at, point, 9.0f, 1.0f, leaf);
			Stroke(image, stem, point, 0.8f, 0.5f, leaf * 0.7f); // midrib
		}
		return image;
	}

	void DrawImpostor(FoliageImage& atlas, std::vector<float>& depth, uint32_t tileX, uint32_t tileWidth, float halfWidth, float height,
		const std::vector<Vertex>& vertices, const std::vector<Index>& indices, const FoliageImage* texture, const glm::vec3& colour)
	{
		for (const Index& triangle : indices)
		{
			const Vertex* v[3] = { &vertices[triangle.V1], &vertices[triangle.V2], &vertices[triangle.V3] };
			glm::vec2 p[3];
			for (int i = 0; i < 3; i++)
				p[i] = { (v[i]->Position.x + halfWidth) / (2.0f * halfWidth) * tileWidth, (1.0f - v[i]->Position.y / height) * atlas.Height };
			const float area = (p[1].x - p[0].x) * (p[2].y - p[0].y) - (p[1].y - p[0].y) * (p[2].x - p[0].x);
			if (std::abs(area) < 1.0e-3f)
				continue;
			const glm::vec2 low = glm::min(p[0], glm::min(p[1], p[2])), high = glm::max(p[0], glm::max(p[1], p[2]));
			for (int y = std::max((int)low.y, 0); y <= std::min((int)high.y, (int)atlas.Height - 1); y++)
			{
				for (int x = std::max((int)low.x, 0); x <= std::min((int)high.x, (int)tileWidth - 1); x++)
				{
					const glm::vec2 at(x + 0.5f, y + 0.5f);
					auto edge = [&](int a, int b) { return ((p[b].x - p[a].x) * (at.y - p[a].y) - (p[b].y - p[a].y) * (at.x - p[a].x)) / area; };
					const float w0 = edge(1, 2), w1 = edge(2, 0), w2 = 1.0f - w0 - w1;
					if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f)
						continue;
					const float z = w0 * v[0]->Position.z + w1 * v[1]->Position.z + w2 * v[2]->Position.z;
					const size_t pixel = (size_t)y * atlas.Width + tileX + x;
					if (z <= depth[pixel])
						continue;
					glm::vec3 texel = colour;
					if (texture)
					{
						const glm::vec2 uv = glm::clamp(w0 * v[0]->Texcoord + w1 * v[1]->Texcoord + w2 * v[2]->Texcoord, 0.0f, 0.999f);
						const glm::vec4 sample = glm::unpackUnorm4x8(texture->Pixels[(size_t)(uv.y * texture->Height) * texture->Width + (size_t)(uv.x * texture->Width)]);
						if (sample.a < 0.5f)
							continue;
						texel *= glm::vec3(sample);
					}
					depth[pixel] = z;
					// Parts further back are darker, which is what gives a flat picture its depth.
					atlas.Pixels[pixel] = Pack(texel * std::clamp(0.82f + 0.18f * z / halfWidth, 0.6f, 1.0f));
				}
			}
		}
	}

	void BleedColour(FoliageImage& image, const glm::vec3& colour)
	{
		const uint32_t empty = Pack(colour) & 0x00FFFFFFu;
		for (uint32_t& pixel : image.Pixels)
		{
			if (!(pixel >> 24))
				pixel = empty;
		}
	}

}

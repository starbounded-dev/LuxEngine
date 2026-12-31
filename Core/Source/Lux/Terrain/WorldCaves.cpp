// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

// Where a generated world has caves: level passages running into steep hillsides. Only their paths are
// chosen here; the terrain grows the rock around them.
#include "lpch.h"
#include "WorldMap.h"

#include <algorithm>
#include <cmath>

namespace Lux {

	void BuildWorldCaves(WorldMap& map)
	{
		map.Caves.clear();
		if (map.Resolution < 257)
			return;
		const float spacing = map.Size / float(map.Resolution - 1);
		auto height = [&](glm::vec2 p)
		{
			const uint32_t x = (uint32_t)std::clamp(p.x / spacing + 0.5f, 0.0f, float(map.Resolution - 1));
			const uint32_t z = (uint32_t)std::clamp(p.y / spacing + 0.5f, 0.0f, float(map.Resolution - 1));
			return map.Heights[(size_t)z * map.Resolution + x];
		};

		// Steep, dry, low hillsides, the ones nearest a road first: someone has to find them.
		struct Spot { float Away; glm::vec2 Mouth, Into; };
		std::vector<Spot> spots;
		for (float z = 400.0f; z < map.Size - 400.0f; z += 6.0f * spacing)
		{
			for (float x = 400.0f; x < map.Size - 400.0f; x += 6.0f * spacing)
			{
				const glm::vec2 mouth(x, z);
				const float ground = height(mouth);
				const size_t i = (size_t)(z / spacing + 0.5f) * map.Resolution + (size_t)(x / spacing + 0.5f);
				if (ground > 1400.0f || map.Water[i] > ground)
					continue;
				const glm::vec2 uphill(height(mouth + glm::vec2(12.0f, 0.0f)) - height(mouth - glm::vec2(12.0f, 0.0f)),
					height(mouth + glm::vec2(0.0f, 12.0f)) - height(mouth - glm::vec2(0.0f, 12.0f)));
				if (glm::length(uphill) < 14.0f)
					continue;
				const glm::vec2 into = glm::normalize(uphill);
				// Rock over the passage a little way in, and open ground in front of the mouth.
				if (height(mouth + into * 10.0f) < ground + 7.0f || height(mouth + into * 25.0f) < ground + 14.0f || height(mouth + into * 70.0f) < ground + 14.0f || height(mouth - into * 15.0f) > ground + 2.0f || height(mouth - into * 15.0f) < ground - 5.0f)
					continue;
				float away = 1.0e9f;
				for (const WorldRoad& road : map.Roads)
				{
					for (size_t k = 0; k < road.Points.size(); k += 8)
						away = std::min(away, glm::distance(mouth, glm::vec2(road.Points[k].x, road.Points[k].z)));
				}
				if (away > 40.0f)
					spots.push_back({ away, mouth, into });
			}
		}
		std::stable_sort(spots.begin(), spots.end(), [](const Spot& a, const Spot& b) { return a.Away < b.Away; });

		for (const Spot& spot : spots)
		{
			if (map.Caves.size() == WorldMap::MaxCaves)
				break;
			if (std::any_of(map.Caves.begin(), map.Caves.end(), [&](const WorldCave& cave)
				{ return glm::distance(spot.Mouth, glm::vec2(cave.Points.front().x, cave.Points.front().z)) < 700.0f; }))
				continue;
			// Wind a little, and stop before the passage would break out of the hill.
			WorldCave cave;
			const float floor = height(spot.Mouth) - 0.5f;
			const glm::vec2 side(-spot.Into.y, spot.Into.x);
			const float phase = std::fmod(spot.Mouth.x + spot.Mouth.y, 6.2831853f);
			for (float along = 0.0f; along <= 150.0f; along += 3.0f)
			{
				const glm::vec2 p = spot.Mouth + spot.Into * along + side * (std::sin(along * 0.06f + phase) - std::sin(phase)) * 9.0f * std::min(along / 30.0f, 1.0f);
				if (along > 30.0f && height(p) < floor + 14.0f)
					break;
				cave.Points.push_back({ p.x, floor, p.y });
			}
			// The hill is built up around the passage and beside its mouth, so the rock comes out of a slope and
			// does not stand on one.
			const int reach = int(40.0f / spacing) + 1;
			const int cx = int(spot.Mouth.x / spacing), cz = int(spot.Mouth.y / spacing);
			const int deep = int(cave.Points.size()) * 3;
			const int span = reach + int(float(deep) / spacing);
			for (int z = std::max(cz - span, 0); z <= std::min(cz + span, int(map.Resolution) - 1); z++)
			{
				for (int x = std::max(cx - span, 0); x <= std::min(cx + span, int(map.Resolution) - 1); x++)
				{
					const glm::vec2 p = glm::vec2(float(x), float(z)) * spacing;
					// Nearer by the chamber's extra width, which needs as much more hill around and over it.
					float beside = 1.0e9f, roof = WorldCave::Height;
					for (size_t k = 0; k < cave.Points.size(); k++)
					{
						const float wide = WorldCave::WideAt(k, cave.Points.size());
						const float distance = glm::distance(p, glm::vec2(cave.Points[k].x, cave.Points[k].z)) - WorldCave::HalfWidth * (wide - 1.0f);
						beside = std::min(beside, distance);
						if (distance < 14.0f)
							roof = std::max(roof, WorldCave::Height * WorldCave::HighAt(wide));
					}
					const float along = glm::dot(p - spot.Mouth, spot.Into);
					// Over the passage the hill starts a few metres in and steeply, so it closes above the roof at once;
					// beside the mouth it reaches forward.
					const bool over = std::abs(glm::dot(p - spot.Mouth, side)) < WorldCave::HalfWidth + 3.0f;
					const float rise = (over ? glm::smoothstep(1.0f, 6.0f, along) : glm::smoothstep(-10.0f, 4.0f, along)) * (1.0f - glm::smoothstep(10.0f, 36.0f, beside));
					const size_t i = (size_t)z * map.Resolution + x;
					if (rise <= 0.0f || map.Water[i] > map.Heights[i] || map.RoadAt[i])
						continue;
					const float raised = glm::mix(map.Heights[i], std::max(map.Heights[i], floor + roof + 11.0f), rise);
					map.Heights[i] = map.Water[i] = raised;
				}
			}
			// Soften the creases where the built-up hill meets the old ground, leaving the way in and its cliff alone.
			for (int pass = 0; pass < 4; pass++)
			{
				const std::vector<float> before = map.Heights;
				for (int z = std::max(cz - span, 1); z <= std::min(cz + span, int(map.Resolution) - 2); z++)
				{
					for (int x = std::max(cx - span, 1); x <= std::min(cx + span, int(map.Resolution) - 2); x++)
					{
						const glm::vec2 p = glm::vec2(float(x), float(z)) * spacing;
						const size_t i = (size_t)z * map.Resolution + x, n = map.Resolution;
						if (std::abs(glm::dot(p - spot.Mouth, side)) < WorldCave::HalfWidth + 8.0f || glm::distance(p, spot.Mouth) > 55.0f || map.Water[i] > before[i] || map.RoadAt[i])
							continue;
						map.Heights[i] = map.Water[i] = glm::mix(before[i], (before[i - 1] + before[i + 1] + before[i - n] + before[i + n]) * 0.25f, 0.8f);
					}
				}
			}
			// A ramp up to the mouth, so it is not left on a ledge above a ditch: no higher than the floor in
			// front, and no steeper than one in four on the way down.
			for (int z = std::max(cz - span, 0); z <= std::min(cz + span, int(map.Resolution) - 1); z++)
			{
				for (int x = std::max(cx - span, 0); x <= std::min(cx + span, int(map.Resolution) - 1); x++)
				{
					const glm::vec2 p = glm::vec2(float(x), float(z)) * spacing;
					const float along = glm::dot(p - spot.Mouth, spot.Into), aside = std::abs(glm::dot(p - spot.Mouth, side));
					const size_t i = (size_t)z * map.Resolution + x;
					if (along > 0.5f * spacing || along < -36.0f || map.Water[i] > map.Heights[i] || map.RoadAt[i])
						continue;
					const float weight = 1.0f - glm::smoothstep(WorldCave::HalfWidth + 2.0f, WorldCave::HalfWidth + 14.0f, aside);
					const float ramp = std::clamp(map.Heights[i], floor + std::min(along, 0.0f) * 0.25f, floor);
					map.Heights[i] = map.Water[i] = glm::mix(map.Heights[i], ramp, weight);
				}
			}
			map.Caves.push_back(std::move(cave));
		}
	}

}

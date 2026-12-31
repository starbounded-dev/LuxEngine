// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

// Roads between good places on a generated world: routes that prefer gentle ground, then the ground
// shaped to carry them.
#include "lpch.h"
#include "WorldMap.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <queue>

namespace Lux {

	namespace {

		struct Grid
		{
			const WorldMap& Map;
			uint32_t Step; // map samples per route sample
			int Side;
			float Spacing;

			explicit Grid(const WorldMap& map)
				: Map(map), Step(std::max((map.Resolution - 1) / 512u, 1u)), Side(int((map.Resolution - 1) / Step) + 1), Spacing(map.Size / float(Side - 1))
			{
			}

			size_t Sample(int x, int z) const { return (size_t)(z * Step) * Map.Resolution + (size_t)x * Step; }
			float Height(int cell) const { return Map.Heights[Sample(cell % Side, cell / Side)]; }
			bool Wet(int cell) const { const size_t i = Sample(cell % Side, cell / Side); return Map.Water[i] > Map.Heights[i]; }
		};

		// A* from `from` to `to`. Climbing and water are dear, ground that already has a road is cheap.
		std::vector<int> Route(const Grid& grid, int from, int to, const std::vector<uint8_t>& road)
		{
			const int side = grid.Side;
			std::vector<float> best((size_t)side * side, 1.0e30f);
			std::vector<int> back(best.size(), -1);
			std::priority_queue<std::pair<float, int>, std::vector<std::pair<float, int>>, std::greater<>> open;
			best[from] = 0.0f;
			open.push({ 0.0f, from });
			auto remaining = [&](int cell) { return std::hypot(float(cell % side - to % side), float(cell / side - to / side)) * grid.Spacing * 0.5f; };
			while (!open.empty())
			{
				const auto [priority, cell] = open.top();
				open.pop();
				if (cell == to)
					break;
				if (priority > best[cell] + remaining(cell) + 0.01f)
					continue;
				for (int dz = -1; dz <= 1; dz++)
				{
					for (int dx = -1; dx <= 1; dx++)
					{
						const int x = cell % side + dx, z = cell / side + dz;
						if ((!dx && !dz) || x < 1 || z < 1 || x >= side - 1 || z >= side - 1)
							continue;
						const int next = z * side + x;
						const float length = grid.Spacing * (dx && dz ? 1.41421356f : 1.0f);
						const float grade = std::abs(grid.Height(next) - grid.Height(cell)) / length;
						float cost = length * (1.0f + 90.0f * grade * grade + (grid.Wet(next) ? 25.0f : 0.0f));
						// The low, level rim of the world would otherwise draw every long road round it.
						const float inland = std::min({ x, z, side - 1 - x, side - 1 - z }) * grid.Spacing;
						const float rim = std::max(0.0f, 1.0f - inland / 800.0f);
						cost *= 1.0f + 80.0f * rim * rim;
						if (road[next])
							cost *= 0.5f;
						if (best[cell] + cost < best[next])
						{
							best[next] = best[cell] + cost;
							back[next] = cell;
							open.push({ best[next] + remaining(next), next });
						}
					}
				}
			}
			std::vector<int> path;
			for (int cell = to; cell >= 0; cell = back[cell])
				path.push_back(cell);
			std::reverse(path.begin(), path.end());
			return path;
		}

		// Level, dry, low ground, far apart from each other: where people would settle.
		std::vector<int> Places(const Grid& grid)
		{
			std::vector<std::pair<float, int>> spots;
			const int margin = (int)(900.0f / grid.Spacing);
			for (int z = margin; z < grid.Side - margin; z += 8)
			{
				for (int x = margin; x < grid.Side - margin; x += 8)
				{
					const int cell = z * grid.Side + x;
					float rough = 0.0f;
					bool wet = false;
					for (const int offset : { -6, 6, -6 * grid.Side, 6 * grid.Side, 0 })
					{
						rough += std::abs(grid.Height(cell + offset) - grid.Height(cell));
						wet |= grid.Wet(cell + offset);
					}
					if (!wet && grid.Height(cell) < 1100.0f)
						spots.push_back({ rough + grid.Height(cell) * 0.05f, cell });
				}
			}
			std::stable_sort(spots.begin(), spots.end());
			std::vector<int> places;
			for (const auto& [score, cell] : spots)
			{
				const bool apart = std::all_of(places.begin(), places.end(), [&](int other)
					{ return std::hypot(float(cell % grid.Side - other % grid.Side), float(cell / grid.Side - other / grid.Side)) * grid.Spacing > 2200.0f; });
				if (apart)
					places.push_back(cell);
				if (places.size() == 7)
					break;
			}
			return places;
		}

		// Smooth the grid's zigzags and give each point the height the road will have.
		WorldRoad Lay(const Grid& grid, const std::vector<int>& path, bool highway)
		{
			const WorldMap& map = grid.Map;
			WorldRoad road;
			road.Width = highway ? 14.0f : 6.0f;
			std::vector<glm::vec2> line;
			for (const int cell : path)
				line.push_back({ (cell % grid.Side) * grid.Spacing, (cell / grid.Side) * grid.Spacing });
			for (int pass = 0; pass < 3; pass++) // Chaikin's corner cutting
			{
				std::vector<glm::vec2> finer{ line.front() };
				for (size_t i = 0; i + 1 < line.size(); i++)
				{
					finer.push_back(glm::mix(line[i], line[i + 1], 0.25f));
					finer.push_back(glm::mix(line[i], line[i + 1], 0.75f));
				}
				finer.push_back(line.back());
				line = std::move(finer);
			}
			// Round the tight bends the grid leaves. The window shrinks to nothing at both ends, so
			// roads still meet where they did.
			const std::vector<glm::vec2> corners = line;
			for (int i = 0; i < (int)line.size(); i++)
			{
				const int reach = std::min({ 32, i, (int)line.size() - 1 - i });
				glm::vec2 sum(0.0f);
				for (int k = i - reach; k <= i + reach; k++)
					sum += corners[k];
				line[i] = sum / float(2 * reach + 1);
			}
			const float spacing = map.Size / float(map.Resolution - 1);
			std::vector<float> ground;
			for (const glm::vec2& p : line)
			{
				const size_t i = (size_t)(p.y / spacing + 0.5f) * map.Resolution + (size_t)(p.x / spacing + 0.5f);
				// Over water the road rides above the surface, as a bridge.
				ground.push_back(map.Water[i] > map.Heights[i] ? map.Water[i] + 2.5f : map.Heights[i]);
			}
			const int window = 24;
			for (int i = 0; i < (int)line.size(); i++)
			{
				float sum = 0.0f;
				int count = 0;
				for (int k = std::max(i - window, 0); k <= std::min(i + window, (int)line.size() - 1); k++, count++)
					sum += ground[k];
				road.Points.push_back({ line[i].x, sum / count, line[i].y });
			}
			return road;
		}

		// Cut and fill the dry ground under and beside a road.
		void Carve(WorldMap& map, const WorldRoad& road)
		{
			const float spacing = map.Size / float(map.Resolution - 1);
			const float flat = road.Width * 0.5f + spacing, blend = flat + 3.0f * spacing;
			std::vector<std::pair<size_t, std::pair<float, float>>> touched; // sample, (distance, height)
			for (const glm::vec3& p : road.Points)
			{
				const int reach = (int)(blend / spacing) + 1, px = (int)(p.x / spacing + 0.5f), pz = (int)(p.z / spacing + 0.5f);
				for (int z = std::max(pz - reach, 0); z <= std::min(pz + reach, (int)map.Resolution - 1); z++)
				{
					for (int x = std::max(px - reach, 0); x <= std::min(px + reach, (int)map.Resolution - 1); x++)
					{
						const float distance = std::hypot(x * spacing - p.x, z * spacing - p.z);
						if (distance < blend)
							touched.push_back({ (size_t)z * map.Resolution + x, { distance, p.y } });
					}
				}
			}
			// The nearest point of the road decides each sample.
			std::sort(touched.begin(), touched.end());
			for (size_t i = 0; i < touched.size(); i++)
			{
				const auto& [sample, value] = touched[i];
				if ((i && touched[i - 1].first == sample) || map.Water[sample] > map.Heights[sample])
					continue;
				const float t = std::clamp((value.first - flat) / (blend - flat), 0.0f, 1.0f);
				map.Heights[sample] += (value.second - 0.3f - map.Heights[sample]) * (1.0f - t * t * (3.0f - 2.0f * t));
				map.Water[sample] = map.Heights[sample];
				map.RoadAt[sample] = value.first < road.Width * 0.5f + 4.0f ? 1 : map.RoadAt[sample];
			}
		}

	}

	void BuildWorldRoads(WorldMap& map)
	{
		map.Roads.clear();
		map.RoadAt.assign(map.Heights.size(), 0);
		if (map.Resolution < 257)
			return;
		const Grid grid(map);
		const std::vector<int> places = Places(grid);
		std::vector<uint8_t> used((size_t)grid.Side * grid.Side, 0), joined(places.size(), 0);
		if (places.size() < 2)
			return;
		// Join every place with the shortest set of links; the first two joined get the highway.
		joined[0] = 1;
		for (size_t link = 1; link < places.size(); link++)
		{
			float best = 1.0e30f;
			size_t a = 0, b = 0;
			for (size_t i = 0; i < places.size(); i++)
			{
				for (size_t j = 0; j < places.size(); j++)
				{
					const float length = std::hypot(float(places[i] % grid.Side - places[j] % grid.Side), float(places[i] / grid.Side - places[j] / grid.Side));
					if (joined[i] && !joined[j] && length < best)
						best = length, a = i, b = j;
				}
			}
			joined[b] = 1;
			const std::vector<int> path = Route(grid, places[a], places[b], used);
			for (const int cell : path)
				used[cell] = 1;
			map.Roads.push_back(Lay(grid, path, link <= 2));
		}
		for (const WorldRoad& road : map.Roads)
			Carve(map, road);
	}

}

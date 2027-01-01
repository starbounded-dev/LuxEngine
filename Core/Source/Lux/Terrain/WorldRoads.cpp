// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

// Roads between good places on a generated world: routes that prefer gentle ground, then the ground
// shaped to carry them.
#include "lpch.h"
#include "WorldMap.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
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
						const float steep = std::max(grade - 0.09f, 0.0f);
						// Past what a road can climb the cost rises fast, so the route winds up the valley instead.
						float cost = length * (1.0f + 90.0f * grade * grade + 5000.0f * steep * steep + (grid.Wet(next) ? 25.0f : 0.0f));
						// The low, level rim of the world would otherwise draw every long road round it.
						const float inland = std::min({ x, z, side - 1 - x, side - 1 - z }) * grid.Spacing;
						const float rim = std::max(0.0f, 1.0f - inland / 800.0f);
						cost *= 1.0f + 3000.0f * rim * rim;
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

		// Running mean that leaves both ends, and the slope at them, as they were.
		void Smooth(std::vector<float>& height, int window)
		{
			const int count = (int)height.size();
			std::vector<double> sum{ 0.0 };
			for (int i = -window; i < count + window; i++)
			{
				const int inside = std::clamp(i < 0 ? -i : i >= count ? 2 * (count - 1) - i : i, 0, count - 1);
				const float end = height[i < 0 ? 0 : count - 1];
				sum.push_back(sum.back() + (i < 0 || i >= count ? 2.0f * end - height[inside] : height[inside]));
			}
			for (int i = 0; i < count; i++)
				height[i] = float((sum[i + 2 * window + 1] - sum[i]) / (2 * window + 1));
		}

		// The least (or, with `sign` -1, the most) each point may be so nothing is steeper than `grade`.
		std::vector<float> Envelope(std::vector<float> height, const std::vector<float>& along, float grade, float sign)
		{
			for (size_t i = 1; i < height.size(); i++)
				height[i] = sign * std::min(sign * height[i], sign * height[i - 1] + grade * (along[i] - along[i - 1]));
			for (size_t i = height.size() - 1; i-- > 0;)
				height[i] = sign * std::min(sign * height[i], sign * height[i + 1] + grade * (along[i + 1] - along[i]));
			return height;
		}

		// Smooth the grid's zigzags and give each point the height the road will have. `laid` holds the
		// height of the roads already there (NaN elsewhere), so that roads meet and share a stretch level.
		WorldRoad Lay(const Grid& grid, const std::vector<int>& path, bool highway, std::vector<float>& laid)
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
			// Even steps along it, or the heights below are averaged unevenly where a hairpin bunched the points.
			{
				const std::vector<glm::vec2> bunched = line;
				line = { bunched.front() };
				float left = 2.5f;
				for (size_t i = 0; i + 1 < bunched.size(); i++)
				{
					glm::vec2 at = bunched[i];
					for (float rest = glm::distance(at, bunched[i + 1]); rest >= left; rest = glm::distance(at, bunched[i + 1]), left = 2.5f)
					{
						at += (bunched[i + 1] - at) * (left / rest);
						line.push_back(at);
					}
					left -= glm::distance(at, bunched[i + 1]);
				}
				line.push_back(bunched.back());
			}
			const float spacing = map.Size / float(map.Resolution - 1);
			auto sample = [&](const glm::vec2& p) { return (size_t)(p.y / spacing + 0.5f) * map.Resolution + (size_t)(p.x / spacing + 0.5f); };
			std::vector<float> height, along, bridge;
			for (const glm::vec2& p : line)
			{
				const size_t i = sample(p);
				// Over water the road rides above the surface, as a bridge.
				const bool wet = map.Water[i] > map.Heights[i];
				height.push_back(wet ? map.Water[i] + 2.5f : map.Heights[i]);
				bridge.push_back(wet ? map.Water[i] + 2.5f : -1.0e9f);
				along.push_back(along.empty() ? 0.0f : along.back() + glm::distance(p, line[along.size() - 1]));
			}
			// Long gentle curves over the ground, then nothing steeper than a road climbs: hills are cut through
			// and hollows filled. Where an earlier road is, its height holds.
			const float grade = highway ? 0.08f : 0.12f;
			for (int pass = 0; pass < 3; pass++)
				Smooth(height, 24);
			const std::vector<float> low = Envelope(height, along, grade, 1.0f), high = Envelope(height, along, grade, -1.0f);
			const std::vector<float> over = Envelope(bridge, along, grade, -1.0f);
			for (size_t i = 0; i < height.size(); i++)
				height[i] = std::max((low[i] + high[i]) * 0.5f, over[i]);
			std::vector<float> pin, under, above;
			for (const glm::vec2& p : line)
			{
				pin.push_back(laid[sample(p)]);
				under.push_back(std::isnan(pin.back()) ? -1.0e9f : pin.back());
				above.push_back(std::isnan(pin.back()) ? 1.0e9f : pin.back());
			}
			under = Envelope(under, along, grade, -1.0f);
			above = Envelope(above, along, grade, 1.0f);
			for (size_t i = 0; i < height.size(); i++)
				height[i] = under[i] <= above[i] ? std::clamp(height[i], under[i], above[i]) : (under[i] + above[i]) * 0.5f;
			for (int pass = 0; pass < 2; pass++)
				Smooth(height, 8);
			for (size_t i = 0; i < height.size(); i++)
				road.Points.push_back({ line[i].x, height[i], line[i].y });
			const int reach = (int)(road.Width * 0.5f / spacing) + 1, side = (int)map.Resolution;
			for (const glm::vec3& p : road.Points)
			{
				const int px = (int)(p.x / spacing + 0.5f), pz = (int)(p.z / spacing + 0.5f);
				for (int z = std::max(pz - reach, 0); z <= std::min(pz + reach, side - 1); z++)
					for (int x = std::max(px - reach, 0); x <= std::min(px + reach, side - 1); x++)
						if (std::isnan(laid[(size_t)z * side + x]))
							laid[(size_t)z * side + x] = p.y;
			}
			return road;
		}

		// Where a road would need a cut over 20 m deep for 60 m or more it goes through in a tunnel. The samples
		// over one are marked in `hill`, so that no road cuts them away.
		void FindTunnels(const WorldMap& map, WorldRoad& road, std::vector<uint8_t>& hill)
		{
			const float spacing = map.Size / float(map.Resolution - 1);
			const int side = (int)map.Resolution, reach = (int)(road.Width * 0.5f / spacing) + 2;
			for (size_t i = 0, run = 0; i <= road.Points.size(); i++)
			{
				const bool deep = i < road.Points.size() && map.Heights[(size_t)(road.Points[i].z / spacing + 0.5f) * side + (size_t)(road.Points[i].x / spacing + 0.5f)] - road.Points[i].y > 20.0f;
				if (!deep && run >= 24)
				{
					road.Tunnels.emplace_back((uint32_t)(i - run), (uint32_t)(i - 1));
					// The mark reaches some 15 m round a point, so it starts that far in, and the cut runs up to the mouth.
					for (size_t k = i - run + 6; k + 6 < i; k++)
					{
						const int px = (int)(road.Points[k].x / spacing + 0.5f), pz = (int)(road.Points[k].z / spacing + 0.5f);
						for (int z = std::max(pz - reach, 0); z <= std::min(pz + reach, side - 1); z++)
							for (int x = std::max(px - reach, 0); x <= std::min(px + reach, side - 1); x++)
								hill[(size_t)z * side + x] = 1;
					}
				}
				run = deep ? run + 1 : 0;
			}
		}

		// Cut and fill the dry ground under and beside a road.
		void Carve(WorldMap& map, const WorldRoad& road, const std::vector<uint8_t>& hill)
		{
			const float spacing = map.Size / float(map.Resolution - 1);
			const float flat = road.Width * 0.5f + spacing;
			struct Touch { size_t Sample; float Distance, Height, Blend; };
			std::vector<Touch> touched;
			for (const glm::vec3& p : road.Points)
			{
				const int px = (int)(p.x / spacing + 0.5f), pz = (int)(p.z / spacing + 0.5f);
				// Deep cuts and high banks spread wider, or the road runs between walls.
				const float depth = std::abs(map.Heights[(size_t)pz * map.Resolution + px] - p.y);
				const float blend = flat + std::clamp(depth * 1.5f, 3.0f * spacing, 120.0f);
				const int reach = (int)(blend / spacing) + 1;
				for (int z = std::max(pz - reach, 0); z <= std::min(pz + reach, (int)map.Resolution - 1); z++)
				{
					for (int x = std::max(px - reach, 0); x <= std::min(px + reach, (int)map.Resolution - 1); x++)
					{
						const float distance = std::hypot(x * spacing - p.x, z * spacing - p.z);
						if (distance < blend)
							touched.push_back({ (size_t)z * map.Resolution + x, distance, p.y, blend });
					}
				}
			}
			// The nearest point of the road decides each sample.
			std::sort(touched.begin(), touched.end(), [](const Touch& a, const Touch& b)
				{ return a.Sample != b.Sample ? a.Sample < b.Sample : a.Distance < b.Distance; });
			for (size_t i = 0; i < touched.size(); i++)
			{
				const Touch& touch = touched[i];
				const size_t sample = touch.Sample;
				if ((i && touched[i - 1].Sample == sample) || map.Water[sample] > map.Heights[sample] || hill[sample])
					continue;
				const float t = std::clamp((touch.Distance - flat) / (touch.Blend - flat), 0.0f, 1.0f);
				map.Heights[sample] += (touch.Height - 0.3f - map.Heights[sample]) * (1.0f - t * t * (3.0f - 2.0f * t));
				map.Water[sample] = map.Heights[sample];
				map.RoadAt[sample] = touch.Distance < road.Width * 0.5f + 4.0f ? 1 : map.RoadAt[sample];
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
		std::vector<float> laid(map.Heights.size(), std::numeric_limits<float>::quiet_NaN());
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
			map.Roads.push_back(Lay(grid, path, link <= 2, laid));
		}
		std::vector<uint8_t> hill(map.Heights.size(), 0);
		for (WorldRoad& road : map.Roads)
			FindTunnels(map, road, hill);
		for (const WorldRoad& road : map.Roads)
			Carve(map, road, hill);

		// Foot trails from the nearest road to the biggest lakes' shores: worn earth that follows the ground.
		const float spacing = map.Size / float(map.Resolution - 1);
		const size_t roads = map.Roads.size();
		for (size_t lake = 0; lake < std::min<size_t>(map.Lakes.size(), 5); lake++)
		{
			const WorldLake& water = map.Lakes[lake];
			const glm::vec2 middle(0.5f * (water.MinX + water.MaxX), 0.5f * (water.MinZ + water.MaxZ));
			glm::vec2 from(0.0f);
			float closest = 1.0e9f;
			for (size_t r = 0; r < roads; r++)
			{
				for (const glm::vec3& p : map.Roads[r].Points)
				{
					if (const float length = glm::distance(glm::vec2(p.x, p.z), middle); length < closest)
						closest = length, from = { p.x, p.z };
				}
			}
			auto cell = [&](const glm::vec2& p) { return std::clamp(int(p.y / grid.Spacing), 1, grid.Side - 2) * grid.Side + std::clamp(int(p.x / grid.Spacing), 1, grid.Side - 2); };
			if (closest > 3000.0f)
				continue;
			WorldRoad trail;
			trail.Width = WorldMap::TrailWidth;
			for (const int step : Route(grid, cell(from), cell(middle), used))
			{
				const glm::vec2 p = glm::vec2(step % grid.Side, step / grid.Side) * grid.Spacing;
				if (grid.Wet(step))
					break;
				const size_t i = (size_t)(p.y / spacing + 0.5f) * map.Resolution + (size_t)(p.x / spacing + 0.5f);
				// The trail starts where it leaves the road, not on top of it.
				if (!std::isnan(laid[i]))
				{
					trail.Points.clear();
					continue;
				}
				if (!trail.Points.empty())
				{
					const glm::vec3 last = trail.Points.back();
					for (int k = 1; k < 8; k++)
					{
						const glm::vec2 at = glm::mix(glm::vec2(last.x, last.z), p, float(k) / 8.0f);
						const size_t j = (size_t)(at.y / spacing + 0.5f) * map.Resolution + (size_t)(at.x / spacing + 0.5f);
						trail.Points.push_back({ at.x, map.Heights[j], at.y });
					}
				}
				trail.Points.push_back({ p.x, map.Heights[i], p.y });
				used[step] = 1;
				map.RoadAt[i] = 1;
			}
			if (trail.Points.size() > 16)
				map.Roads.push_back(std::move(trail));
		}
	}

}

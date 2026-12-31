// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "WorldMap.h"

#include "FastNoise.h"

#include <algorithm>
#include <format>
#include <cmath>
#include <functional>
#include <queue>

namespace Lux {

	namespace {

		float SmoothStep(float a, float b, float x)
		{
			const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
			return t * t * (3.0f - 2.0f * t);
		}

		// Each layer has its own seed, so changing one never moves the others.
		FastNoise Layer(uint32_t seed, uint32_t layer, float wavelength, int octaves, FastNoise::FractalType type)
		{
			FastNoise noise((int)((seed ^ (layer * 0x9E3779B9u)) * 0x85EBCA6Bu));
			noise.SetNoiseType(FastNoise::PerlinFractal);
			noise.SetFractalType(type);
			noise.SetFractalOctaves(octaves);
			noise.SetFrequency(1.0f / wavelength);
			noise.SetGradientPerturbAmp(wavelength * 0.15f);
			return noise;
		}


		// Priority-flood from the map edge (Barnes et al. 2014): raises pits to their spill height, so
		// water always has a way out. `order` lists the samples from the outlets uphill.
		void Flood(const WorldMap& map, std::vector<float>& water, std::vector<uint32_t>& receiver, std::vector<uint32_t>& order, uint32_t jitter)
		{
			const int n = (int)map.Resolution;
			const std::vector<float>& h = map.Heights;
			using Item = std::pair<float, uint32_t>;
			std::priority_queue<Item, std::vector<Item>, std::greater<Item>> open;
			std::vector<uint8_t> seen(h.size(), 0);
			water = h;
			order.clear();
			order.reserve(h.size());
			for (uint32_t i = 0; i < h.size(); i++)
			{
				receiver[i] = i;
				const int x = i % n, z = i / n;
				if (x == 0 || z == 0 || x == n - 1 || z == n - 1)
				{
					seen[i] = 1;
					open.push({ h[i], i });
				}
			}
			while (!open.empty())
			{
				const uint32_t c = open.top().second;
				open.pop();
				order.push_back(c);
				const int x = c % n, z = c / n;
				for (int dz = -1; dz <= 1; dz++)
				{
					for (int dx = -1; dx <= 1; dx++)
					{
						if ((!dx && !dz) || x + dx < 0 || z + dz < 0 || x + dx >= n || z + dz >= n)
							continue;
						const uint32_t next = (z + dz) * n + (x + dx);
						if (seen[next])
							continue;
						seen[next] = 1;
						// Uneven steps across flats make rivers wander there instead of running straight.
						water[next] = std::max(h[next], water[c] + 0.001f + 0.02f * float((next * 0x9E3779B9u ^ jitter) >> 24) / 255.0f);
						receiver[next] = c;
						open.push({ water[next], next });
					}
				}
			}

			// Send each sample down its steepest neighbour rather than the one that found it.
			for (uint32_t i : order)
			{
				if (receiver[i] == i)
					continue;
				const int x = i % n, z = i / n;
				float best = 0.0f;
				for (int dz = -1; dz <= 1; dz++)
				{
					for (int dx = -1; dx <= 1; dx++)
					{
						if ((!dx && !dz) || x + dx < 0 || z + dz < 0 || x + dx >= n || z + dz >= n)
							continue;
						const uint32_t next = (z + dz) * n + (x + dx);
						// A little chance in the choice keeps valleys from running in straight grid lines.
						uint32_t mix = (next * 0x9E3779B9u) ^ jitter;
						mix = (mix ^ (mix >> 15)) * 0x85EBCA6Bu;
						const float chance = 0.35f + float(mix >> 16) / 65536.0f;
						const float slope = chance * (water[i] - water[next]) / (dx && dz ? 1.41421356f : 1.0f);
						if (slope > best)
						{
							best = slope;
							receiver[i] = next;
						}
					}
				}
			}
		}

		// The same flood without steps: every lake comes out flat at its spill height.
		void FillLevel(WorldMap& map)
		{
			const int n = (int)map.Resolution;
			using Item = std::pair<float, uint32_t>;
			std::priority_queue<Item, std::vector<Item>, std::greater<Item>> open;
			std::vector<uint8_t> seen(map.Heights.size(), 0);
			map.Water = map.Heights;
			for (uint32_t i = 0; i < map.Heights.size(); i++)
			{
				const int x = i % n, z = i / n;
				if (x == 0 || z == 0 || x == n - 1 || z == n - 1)
				{
					seen[i] = 1;
					open.push({ map.Heights[i], i });
				}
			}
			while (!open.empty())
			{
				const uint32_t c = open.top().second;
				open.pop();
				const int x = c % n, z = c / n;
				for (int dz = -1; dz <= 1; dz++)
				{
					for (int dx = -1; dx <= 1; dx++)
					{
						if ((!dx && !dz) || x + dx < 0 || z + dz < 0 || x + dx >= n || z + dz >= n)
							continue;
						const uint32_t next = (z + dz) * n + (x + dx);
						if (seen[next])
							continue;
						seen[next] = 1;
						map.Water[next] = std::max(map.Heights[next], map.Water[c]);
						open.push({ map.Water[next], next });
					}
				}
			}
		}

		// A shallow shelf under each drawn lake's edge and a low beach around it, so shores are not sheer.
		void ShapeShores(WorldMap& map)
		{
			const uint32_t n = map.Resolution;
			// No deeper than the shelf reaches at its far end, so the bed has no drop-off there.
			for (size_t i = 0; i < map.Heights.size(); i++)
				if (map.LakeOf[i])
					map.Heights[i] = std::max(map.Heights[i], map.Water[i] - 60.0f);
			for (const bool inwards : { true, false })
			{
				std::vector<uint8_t> from = map.LakeOf, next = from; // nonzero: lake, or already shaped
				for (int ring = 1; ring <= (inwards ? 13 : 4); ring++)
				{
					for (uint32_t z = 1; z + 1 < n; z++)
					{
						for (uint32_t x = 1; x + 1 < n; x++)
						{
							const uint32_t i = z * n + x;
							if ((map.LakeOf[i] != 0) != inwards || (inwards ? next[i] == 0 : next[i] != 0))
								continue;
							for (const uint32_t to : { i - 1, i + 1, i - n, i + n })
							{
								// Inwards: next to the shore. Outwards: next to water, whose level it takes.
								if (inwards ? from[to] == 0 : from[to] != 0)
								{
									const float level = inwards ? map.Water[i] : map.Water[to];
									if (inwards)
									{
										map.Heights[i] = std::max(map.Heights[i], level - 0.4f - 0.35f * float(ring * ring));
										next[i] = 0;
									}
									else
									{
										// A mountainside that drops into the lake stays a mountainside.
										if (map.Heights[i] < level + 14.0f)
											map.Heights[i] = std::min(map.Heights[i], level + 0.3f + 0.6f * float(ring * ring));
										map.Water[i] = level; // carried outwards, then dried below
										next[i] = from[to];
									}
									break;
								}
							}
						}
					}
					from = next;
				}
				if (!inwards)
				{
					for (size_t i = 0; i < next.size(); i++)
						if (next[i] && !map.LakeOf[i])
							map.Water[i] = map.Heights[i];
				}
			}
		}

		void FindLakes(WorldMap& map, float spacing)
		{
			const uint32_t n = map.Resolution;
			std::vector<uint32_t> label(map.Heights.size(), 0), stack;
			std::vector<std::pair<WorldLake, uint32_t>> found;
			uint32_t next = 0;
			for (uint32_t start = 0; start < label.size(); start++)
			{
				if (label[start] || map.Water[start] <= map.Heights[start])
					continue;
				WorldLake lake{ map.Size, map.Size, 0.0f, 0.0f, map.Water[start], 0 };
				label[start] = ++next;
				stack.assign(1, start);
				while (!stack.empty())
				{
					const uint32_t c = stack.back();
					stack.pop_back();
					const uint32_t x = c % n, z = c / n;
					lake.Samples++;
					lake.MinX = std::min(lake.MinX, x * spacing);
					lake.MaxX = std::max(lake.MaxX, x * spacing);
					lake.MinZ = std::min(lake.MinZ, z * spacing);
					lake.MaxZ = std::max(lake.MaxZ, z * spacing);
					// The edge is never under water, so a wet sample has all four neighbours.
					for (const uint32_t to : { c - 1, c + 1, c - n, c + n })
					{
						if (!label[to] && map.Water[to] > map.Heights[to])
						{
							label[to] = next;
							stack.push_back(to);
						}
					}
				}
				found.emplace_back(lake, next);
			}
			std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first.Samples > b.first.Samples; });
			while (!found.empty() && found.back().first.Samples * spacing * spacing < WorldMap::MinLakeArea)
				found.pop_back();
			found.resize(std::min<size_t>(found.size(), WorldMap::MaxLakes));

			std::vector<uint8_t> kept(next + 1, 0);
			map.Lakes.clear();
			for (const auto& [lake, id] : found)
			{
				map.Lakes.push_back(lake);
				kept[id] = (uint8_t)map.Lakes.size();
			}
			map.LakeOf.resize(label.size());
			for (size_t i = 0; i < label.size(); i++)
			{
				map.LakeOf[i] = kept[label[i]];
				// The renderer draws only the largest lakes: the other basins become level, dry ground.
				if (label[i] && !kept[label[i]])
					map.Heights[i] = map.Water[i];
			}
			ShapeShores(map);
		}

		void Drain(WorldMap& map, const std::vector<uint32_t>& receiver, const std::vector<uint32_t>& order)
		{
			map.Drainage.assign(map.Heights.size(), 1.0f);
			for (size_t k = order.size(); k-- > 0;)
			{
				const uint32_t i = order[k];
				if (receiver[i] != i)
					map.Drainage[receiver[i]] += map.Drainage[i];
			}
		}

		// The longest streams that carry much water, followed up from where they end in a lake or leave the
		// world, then each given a bed along the straight pieces the water is drawn with.
		void BuildRivers(WorldMap& map, const std::vector<uint32_t>& receiver, float spacing)
		{
			const int n = (int)map.Resolution;
			auto wet = [&](uint32_t i) { return map.Water[i] > map.Heights[i]; };
			auto inside = [&](uint32_t i) { const int x = i % n, z = i / n; return x > 2 && z > 2 && x < n - 3 && z < n - 3; };
			const float enough = 250000.0f / (spacing * spacing); // square metres of land draining into it

			// Where dry streams end, the biggest first.
			std::vector<uint32_t> mouths;
			for (uint32_t i = 0; i < receiver.size(); i++)
			{
				if (inside(i) && !wet(i) && map.Drainage[i] > enough && (wet(receiver[i]) || !inside(receiver[i])))
					mouths.push_back(i);
			}
			std::sort(mouths.begin(), mouths.end(), [&](uint32_t a, uint32_t b) { return map.Drainage[a] > map.Drainage[b]; });

			std::vector<uint8_t> taken(map.Heights.size(), 0);
			map.Rivers.clear();
			for (const uint32_t mouth : mouths)
			{
				if (map.Rivers.size() == WorldMap::MaxRivers)
					break;
				// Up the bigger branch each time, until the stream is small or turns into a waterfall.
				std::vector<uint32_t> path{ mouth };
				float length = 0.0f;
				while (length < 1800.0f)
				{
					const uint32_t at = path.back();
					uint32_t up = at;
					for (const int step : { -1, 1, -n, n, -n - 1, -n + 1, n - 1, n + 1 })
					{
						const uint32_t from = at + step;
						if (inside(from) && receiver[from] == at && !wet(from) && !taken[from] && (up == at || map.Drainage[from] > map.Drainage[up]))
							up = from;
					}
					const size_t back = path.size() > 12 ? path.size() - 12 : 0;
					if (up == at || map.Drainage[up] < enough * 0.4f || map.Heights[up] - map.Heights[path[back]] > 0.12f * spacing * float(path.size() - back))
						break;
					length += std::hypot(float(int(up % n) - int(at % n)), float(int(up / n) - int(at / n))) * spacing;
					path.push_back(up);
				}
				if (length < 500.0f)
					continue;
				for (const uint32_t i : path)
					taken[i] = 1;
				std::reverse(path.begin(), path.end());

				// A few evenly spaced points, smoothed over their neighbours in the path.
				const uint32_t points = std::min<uint32_t>(WorldMap::MaxRiverPoints, (uint32_t)(length / 60.0f) + 2) - 2; // room for a waterfall's two
				WorldRiver river;
				for (uint32_t k = 0; k < points; k++)
				{
					const int at = int(float(k) / float(points - 1) * float(path.size() - 1));
					const int reach = std::min({ 3, at, (int)path.size() - 1 - at });
					glm::vec2 sum(0.0f);
					for (int j = at - reach; j <= at + reach; j++)
						sum += glm::vec2(float(path[j] % n), float(path[j] / n)) * spacing;
					sum /= float(2 * reach + 1);
					// Rivers on gentle ground wander; both ends stay where they are.
					if (k && k + 1 < points)
					{
						const int ahead = std::min(at + 3, (int)path.size() - 1), behind = std::max(at - 3, 0);
						const glm::vec2 way = glm::vec2(float(path[ahead] % n) - float(path[behind] % n), float(path[ahead] / n) - float(path[behind] / n));
						if (glm::dot(way, way) > 0.0f)
							sum += glm::normalize(glm::vec2(-way.y, way.x)) * 22.0f * std::sin(length * float(k) / float(points - 1) / 58.0f + float(mouth));
					}
					float level = map.Heights[path[at]] - 1.0f;
					if (k)
						level = std::min(level, river.Points.back().y - 0.05f);
					river.Points.push_back({ sum.x, level, sum.y });
					// Wider with the land that drains into it.
					const float width = std::clamp(7.0f * std::pow(map.Drainage[path[at]] * spacing * spacing / 1.0e6f, 0.45f), 8.0f, 38.0f);
					river.Widths.push_back(river.Widths.empty() ? width : std::max(width, river.Widths.back()));
				}
				const uint32_t end = receiver[mouth];
				if (wet(end))
				{
					// Down into the lake, never below its surface.
					for (glm::vec3& p : river.Points)
						p.y = std::max(p.y, map.Water[end]);
					river.Points.back() = { float(end % n) * spacing, map.Water[end], float(end / n) * spacing };
				}
				// Where the river falls fastest, the whole drop is gathered into one step: a waterfall.
				size_t steepest = 0;
				float drop = 0.0f;
				for (size_t k = 1; k + 2 < river.Points.size(); k++)
				{
					if (river.Points[k].y - river.Points[k + 1].y > drop)
						drop = river.Points[k].y - river.Points[k + 1].y, steepest = k;
				}
				if (drop > 4.0f)
				{
					const glm::vec3 a = river.Points[steepest], b = river.Points[steepest + 1];
					glm::vec3 lip = glm::mix(a, b, 0.46f), foot = glm::mix(a, b, 0.54f);
					lip.y = a.y, foot.y = b.y;
					const float width = river.Widths[steepest];
					river.Points.insert(river.Points.begin() + steepest + 1, { lip, foot });
					river.Widths.insert(river.Widths.begin() + steepest + 1, { width, width });
					map.Falls.push_back({ lip, foot, width });
				}
				map.Rivers.push_back(std::move(river));
			}

			// The bed under each piece, and banks that hold the water.
			constexpr float beyond = 110.0f, reach = 22.0f + beyond; // the widest river and its valley
			struct Nearest { float Edge, Distance, Level, Half; };
			std::vector<Nearest> nearest(map.Heights.size(), { beyond, 0.0f, 0.0f, 0.0f }); // by the distance to the water's edge
			for (const WorldRiver& river : map.Rivers)
			{
				for (size_t k = 0; k + 1 < river.Points.size(); k++)
				{
					const glm::vec3 &a = river.Points[k], &b = river.Points[k + 1];
					const glm::vec2 from(a.x, a.z), along = glm::vec2(b.x, b.z) - from;
					const int x0 = std::max(int((std::min(a.x, b.x) - reach) / spacing), 1), x1 = std::min(int((std::max(a.x, b.x) + reach) / spacing) + 1, n - 2);
					const int z0 = std::max(int((std::min(a.z, b.z) - reach) / spacing), 1), z1 = std::min(int((std::max(a.z, b.z) + reach) / spacing) + 1, n - 2);
					for (int z = z0; z <= z1; z++)
					{
						for (int x = x0; x <= x1; x++)
						{
							const glm::vec2 p = glm::vec2(float(x), float(z)) * spacing;
							const float t = std::clamp(glm::dot(p - from, along) / std::max(glm::dot(along, along), 1.0e-4f), 0.0f, 1.0f);
							const float distance = glm::length(p - from - along * t);
							const float half = 0.5f * glm::mix(river.Widths[k], river.Widths[k + 1], t);
							auto& best = nearest[(size_t)z * n + x];
							if (distance - half < best.Edge)
								best = { distance - half, distance, glm::mix(a.y, b.y, t), half };
						}
					}
				}
			}
			// In some regions the river runs in a gorge: the land beside it stands up in steep walls.
			const FastNoise gorge = Layer(map.Seed, 16, 1900.0f, 2, FastNoise::FBM);
			for (size_t i = 0; i < nearest.size(); i++)
			{
				const auto [edge, distance, level, half] = nearest[i];
				if (edge >= beyond || map.LakeOf[i])
					continue;
				if (distance < half)
				{
					const float across = distance / half;
					map.Heights[i] = level - 0.6f - 1.8f * (1.0f - across * across);
					// Gravel tongues break the waterline, or a river has the straight edges of a canal.
					const float x = float(i % n) * spacing, z = float(i / n) * spacing;
					if (distance > half - 2.0f - 2.5f * std::sin(x / 8.0f + std::sin(z / 11.0f) * 2.0f) * std::sin(z / 17.0f))
						map.Heights[i] = level + 0.15f;
					map.Water[i] = std::max(level, map.Heights[i]);
					map.LakeOf[i] = WorldMap::RiverSample;
				}
				else if (!wet((uint32_t)i))
				{
					// A flood plain of changing width, then valley sides that steepen as they climb.
					const float x = float(i % n) * spacing, z = float(i / n) * spacing;
					const float plain = 14.0f + 10.0f * std::sin(x / 47.0f + std::sin(z / 31.0f) * 2.0f);
					const float past = std::max(distance - half - plain, 0.0f);
					// Fading out, so a high hillside at the end of the reach is not cut into a wall.
					const float shaped = std::clamp(map.Heights[i], level + 0.4f, level + 1.0f + (distance - half) * 0.05f + 0.009f * past * past);
					const float fade = std::clamp((edge - beyond * 0.55f) / (beyond * 0.45f), 0.0f, 1.0f);
					map.Heights[i] = std::max(shaped + (map.Heights[i] - shaped) * fade * fade, level + 0.4f);
					const float deep = SmoothStep(0.0f, 0.2f, gorge.GetNoise(x, z));
					map.Heights[i] += deep * 75.0f * SmoothStep(half + 5.0f, half + 30.0f, distance) * (1.0f - SmoothStep(beyond * 0.45f, beyond, edge));
					map.Water[i] = map.Heights[i];
				}
			}
		}
	}

	namespace
	{
		std::vector<float> Blurred(std::vector<float> values, int n, int radius)
		{
			std::vector<float> out(values.size());
			for (int pass = 0; pass < 2; pass++)
			{
				const int step = pass == 0 ? 1 : n;
				for (int z = 0; z < n; z++)
				{
					for (int x = 0; x < n; x++)
					{
						const int i = z * n + x, at = pass == 0 ? x : z;
						float sum = 0.0f;
						for (int k = -radius; k <= radius; k++)
							sum += values[i + (std::clamp(at + k, 0, n - 1) - at) * step];
						out[i] = sum / float(2 * radius + 1);
					}
				}
				values.swap(out);
			}
			return values;
		}

		// Gullies running down the fall line, with ridges between them. Stripes aligned to the slope are laid from
		// jittered cells and blended; the finer pass follows the slopes the coarse one made, so it branches into it.
		void CarveGullies(WorldMap& map, float spacing)
		{
			const int n = (int)map.Resolution;
			for (const auto [cell, blur] : { std::pair{ 420.0f, 12 }, std::pair{ 170.0f, 5 }, std::pair{ 70.0f, 2 } })
			{
				const std::vector<float> smooth = Blurred(map.Heights, n, blur);
				for (int z = 1; z + 1 < n; z++)
				{
					for (int x = 1; x + 1 < n; x++)
					{
						const int i = z * n + x;
						const glm::vec2 fall = glm::vec2(smooth[i + 1] - smooth[i - 1], smooth[i + n] - smooth[i - n]) / (2.0f * spacing);
						const float slope = glm::length(fall);
						const float weight = SmoothStep(0.3f, 0.75f, slope) * SmoothStep(400.0f, 700.0f, smooth[i]);
						if (weight <= 0.0f)
							continue;
						const glm::vec2 across = glm::vec2(-fall.y, fall.x) / slope;
						const glm::vec2 point = glm::vec2(x, z) * spacing / cell;
						const glm::ivec2 base = glm::floor(point);
						float sum = 0.0f, total = 0.0f;
						for (int oz = -1; oz <= 2; oz++)
						{
							for (int ox = -1; ox <= 2; ox++)
							{
								uint32_t hash = (uint32_t)(base.x + ox) * 73856093u ^ (uint32_t)(base.y + oz) * 19349663u ^ map.Seed * 83492791u ^ (uint32_t)blur;
								hash = (hash ^ (hash >> 13)) * 0x5BD1E995u;
								const glm::vec2 jitter((hash & 1023u) / 1024.0f, ((hash >> 10) & 1023u) / 1024.0f);
								const glm::vec2 from = point - (glm::vec2(base + glm::ivec2(ox, oz)) + jitter);
								const float closeness = std::max(0.0f, 1.0f - glm::dot(from, from) / 2.25f), share = closeness * closeness * closeness;
								sum += share * std::cos(glm::dot(from, across) * 6.2831853f);
								total += share;
							}
						}
						if (total <= 0.0f)
							continue;
						const float wave = std::clamp(sum / total * 1.6f, -1.0f, 1.0f);
						// Sharp crests and rounded floors.
						map.Heights[i] += (1.0f - 2.0f * std::sqrt(0.5f - 0.5f * wave)) * cell * 0.11f * weight;
					}
				}
			}
		}

		// Where a stream leaves steep ground for flat it drops what it carries, in a low cone spreading downhill.
		void LayFans(WorldMap& map, const std::vector<uint32_t>& receiver, const std::vector<uint32_t>& order, float spacing)
		{
			const int n = (int)map.Resolution;
			constexpr int reach = 10;
			std::vector<int> donor(map.Heights.size(), -1);
			for (uint32_t i : order)
			{
				const uint32_t r = receiver[i];
				if (r != i && (donor[r] < 0 || map.Drainage[i] > map.Drainage[donor[r]]))
					donor[r] = (int)i;
			}
			std::vector<std::pair<float, uint32_t>> apexes;
			for (uint32_t i : order)
			{
				if (map.Drainage[i] < 250.0f)
					continue;
				int up = (int)i;
				uint32_t down = i;
				for (int k = 0; k < reach && donor[up] >= 0; k++)
					up = donor[up];
				for (int k = 0; k < reach; k++)
					down = receiver[down];
				const float run = reach * spacing;
				if ((map.Heights[up] - map.Heights[i]) / run > 0.28f && (map.Heights[i] - map.Heights[down]) / run < 0.14f)
					apexes.push_back({ map.Drainage[i], i });
			}
			std::sort(apexes.rbegin(), apexes.rend());
			std::vector<glm::vec2> laid;
			for (const auto& [drainage, i] : apexes)
			{
				const glm::vec2 apex(float(i % n), float(i / n));
				uint32_t down = i;
				for (int k = 0; k < reach; k++)
					down = receiver[down];
				const glm::vec2 toward = glm::vec2(float(down % n), float(down / n)) - apex;
				if (laid.size() >= 80 || glm::length(toward) < 1.0f
					|| std::any_of(laid.begin(), laid.end(), [&](const glm::vec2& other) { return glm::distance(other, apex) * spacing < 500.0f; }))
					continue;
				laid.push_back(apex);
				const float radius = std::clamp(std::sqrt(drainage) * 12.0f, 180.0f, 450.0f);
				const int cells = int(radius / spacing) + 1;
				const float top = map.Heights[i] + 8.0f;
				for (int z = std::max(1, int(apex.y) - cells); z <= std::min(n - 2, int(apex.y) + cells); z++)
				{
					for (int x = std::max(1, int(apex.x) - cells); x <= std::min(n - 2, int(apex.x) + cells); x++)
					{
						const glm::vec2 out = glm::vec2(x, z) - apex;
						const float length = glm::length(out), distance = length * spacing;
						if (distance >= radius || length < 0.5f)
							continue;
						const float facing = SmoothStep(0.2f, 0.75f, glm::dot(out / length, glm::normalize(toward)));
						float& height = map.Heights[z * n + x];
						const float rise = std::min(top - distance * 0.11f - height, 22.0f);
						if (rise > 0.0f)
							height += rise * facing * (1.0f - SmoothStep(0.7f, 1.0f, distance / radius));
					}
				}
			}
		}
		// Islands in the lakes, sandbars where a river comes in, and swamp along the shores of some of them.
		void ShapeShores(WorldMap& map, float spacing)
		{
			const int n = (int)map.Resolution;
			const FastNoise islands = Layer(map.Seed, 17, 260.0f, 3, FastNoise::FBM);
			const FastNoise bars = Layer(map.Seed, 18, 45.0f, 2, FastNoise::FBM);
			const FastNoise pools = Layer(map.Seed, 19, 38.0f, 3, FastNoise::FBM);
			auto dry = [&](size_t i, float height) { map.Heights[i] = map.Water[i] = height; map.LakeOf[i] = 0; };
			for (size_t lake = 0; lake < map.Lakes.size(); lake++)
			{
				WorldLake& rect = map.Lakes[lake];
				const float level = rect.Level;
				const uint8_t id = uint8_t(lake + 1);
				const bool swampy = ((map.Seed + (uint32_t)lake * 7u) * 2654435761u >> 28) < 7;
				const float margin = swampy ? 110.0f : 0.0f;
				const int x0 = std::max(int((rect.MinX - margin) / spacing), 1), x1 = std::min(int((rect.MaxX + margin) / spacing), n - 2);
				const int z0 = std::max(int((rect.MinZ - margin) / spacing), 1), z1 = std::min(int((rect.MaxZ + margin) / spacing), n - 2);
				// Which dry samples are within reach of the water, spread outwards from the shore.
				const int width = x1 - x0 + 1, depth = z1 - z0 + 1, reach = int(margin / spacing);
				std::vector<int> off((size_t)width * depth, reach + 1);
				for (int z = z0; z <= z1; z++)
					for (int x = x0; x <= x1; x++)
						if (map.LakeOf[(size_t)z * n + x] == id)
							off[(size_t)(z - z0) * width + x - x0] = 0;
				for (int pass = 0; pass < 2; pass++)
					for (int k = 0; k < width * depth; k++)
					{
						const int at = pass ? width * depth - 1 - k : k, x = at % width, z = at / width, back = pass ? 1 : -1;
						if (x + back >= 0 && x + back < width)
							off[at] = std::min(off[at], off[at + back] + 1);
						if (z + back >= 0 && z + back < depth)
							off[at] = std::min(off[at], off[at + back * width] + 1);
					}
				for (int z = z0; z <= z1; z++)
				{
					for (int x = x0; x <= x1; x++)
					{
						const size_t i = (size_t)z * n + x;
						const float px = x * spacing, pz = z * spacing;
						const int away = off[(size_t)(z - z0) * width + x - x0];
						if (away == 0)
						{
							const float rise = islands.GetNoise(px, pz) - 0.28f;
							if (rise > 0.0f)
								dry(i, level + 0.5f + rise * 40.0f);
						}
						else if (away <= reach && !map.LakeOf[i] && map.Heights[i] > level - 0.5f && map.Heights[i] < level + 5.0f)
						{
							const float ground = level + 0.3f + pools.GetNoise(px, pz) * 2.0f;
							if (ground < level)
							{
								map.Heights[i] = ground - 1.0f;
								map.Water[i] = level;
								map.LakeOf[i] = id;
							}
							else
								dry(i, glm::mix(ground, map.Heights[i], SmoothStep(0.6f, 1.0f, float(away) / float(reach))));
							rect.MinX = std::min(rect.MinX, px), rect.MaxX = std::max(rect.MaxX, px);
							rect.MinZ = std::min(rect.MinZ, pz), rect.MaxZ = std::max(rect.MaxZ, pz);
						}
					}
				}
			}
			// A delta: low bars with channels between them, fanning out from a river's mouth into its lake.
			for (const WorldRiver& river : map.Rivers)
			{
				const glm::vec3 mouth = river.Points.back();
				constexpr float radius = 130.0f;
				for (int z = std::max(int((mouth.z - radius) / spacing), 1); z <= std::min(int((mouth.z + radius) / spacing), n - 2); z++)
				{
					for (int x = std::max(int((mouth.x - radius) / spacing), 1); x <= std::min(int((mouth.x + radius) / spacing), n - 2); x++)
					{
						const size_t i = (size_t)z * n + x;
						const float px = x * spacing, pz = z * spacing, distance = std::hypot(px - mouth.x, pz - mouth.z);
						if (distance < radius && map.LakeOf[i] && map.LakeOf[i] != WorldMap::RiverSample
							&& bars.GetNoise(px, pz) > -0.05f + 0.4f * distance / radius)
							dry(i, mouth.y + 0.35f);
					}
				}
			}
		}
		// Where rock stood too steep for too long it came down, leaving a tongue of broken blocks below.
		void LaySlides(WorldMap& map, float spacing)
		{
			const int n = (int)map.Resolution;
			map.Rubble.assign(map.Heights.size(), 0);
			const FastNoise blocks = Layer(map.Seed, 20, 24.0f, 3, FastNoise::Billow);
			std::vector<std::pair<float, int>> faces;
			for (int z = 8; z < n - 8; z += 6)
			{
				for (int x = 8; x < n - 8; x += 6)
				{
					const int i = z * n + x;
					const glm::vec2 rise(map.Heights[i + 2] - map.Heights[i - 2], map.Heights[i + 2 * n] - map.Heights[i - 2 * n]);
					const float slope = glm::length(rise) / (4.0f * spacing);
					if (slope > 1.0f && map.Heights[i] > 450.0f && map.Heights[i] < 1900.0f)
						faces.push_back({ slope, i });
				}
			}
			std::sort(faces.rbegin(), faces.rend());
			std::vector<glm::vec2> slid;
			for (const auto& [slope, face] : faces)
			{
				glm::vec2 at(float(face % n), float(face / n));
				if (slid.size() >= 14)
					break;
				if (std::any_of(slid.begin(), slid.end(), [&](const glm::vec2& other) { return glm::distance(other, at) * spacing < 700.0f; }))
					continue;
				slid.push_back(at);
				// Down the fall line, widening, until the ground is nearly level.
				float wide = 2.0f;
				for (int step = 0; step < 60; step++, wide = std::min(wide + 0.2f, 9.0f))
				{
					const int x = int(at.x), z = int(at.y);
					if (x < 12 || z < 12 || x >= n - 12 || z >= n - 12)
						break;
					const int i = z * n + x;
					const glm::vec2 fall(map.Heights[i - 2] - map.Heights[i + 2], map.Heights[i - 2 * n] - map.Heights[i + 2 * n]);
					const float steep = glm::length(fall) / (4.0f * spacing);
					if (steep < 0.12f || map.Water[i] > map.Heights[i])
						break;
					at += glm::normalize(fall);
					if (steep > 0.85f)
						continue; // still the face it fell from
					const int reach = int(wide);
					for (int dz = -reach; dz <= reach; dz++)
					{
						for (int dx = -reach; dx <= reach; dx++)
						{
							const size_t j = (size_t)(z + dz) * n + x + dx;
							if (dx * dx + dz * dz > wide * wide || map.Rubble[j] || map.Water[j] > map.Heights[j])
								continue;
							map.Rubble[j] = 1;
							const float lift = 2.0f + 5.0f * std::max(blocks.GetNoise((x + dx) * spacing, (z + dz) * spacing) + 0.5f, 0.0f);
							map.Heights[j] += lift * (1.0f - std::sqrt(float(dx * dx + dz * dz)) / (wide + 1.0f));
							map.Water[j] = map.Heights[j];
						}
					}
				}
			}
		}

		// A few rock towers on open ground, seen from far off and from the roads.
		void RaiseLandmarks(WorldMap& map, float spacing)
		{
			const int n = (int)map.Resolution;
			map.Landmarks.clear();
			uint32_t random = map.Seed * 2654435761u + 1u;
			auto next = [&]() { random ^= random << 13, random ^= random >> 17, random ^= random << 5; return float(random >> 8) / 16777216.0f; };
			for (int tries = 0; tries < 4000 && map.Landmarks.size() < 4 && !map.Roads.empty(); tries++)
			{
				const WorldRoad& road = map.Roads[std::min(size_t(next() * map.Roads.size()), map.Roads.size() - 1)];
				const glm::vec3 beside = road.Points[std::min(size_t(next() * road.Points.size()), road.Points.size() - 1)];
				const float turn = next() * 6.2831853f, off = 160.0f + 250.0f * next();
				const glm::vec2 at(beside.x + std::cos(turn) * off, beside.z + std::sin(turn) * off);
				const int x = int(at.x / spacing), z = int(at.y / spacing);
				if (x < n / 10 || z < n / 10 || x >= n - n / 10 || z >= n - n / 10)
					continue;
				const size_t i = (size_t)z * n + x;
				bool free = map.Heights[i] < 900.0f && std::abs(map.Heights[i + 8] - map.Heights[i - 8]) < 12.0f && std::abs(map.Heights[i + 8 * n] - map.Heights[i - 8 * n]) < 12.0f;
				for (int dz = -8; dz <= 8 && free; dz++)
					for (int dx = -8; dx <= 8 && free; dx++)
						free = !map.RoadAt[i + (ptrdiff_t)dz * n + dx] && map.Water[i + (ptrdiff_t)dz * n + dx] <= map.Heights[i + (ptrdiff_t)dz * n + dx];
				for (const glm::vec3& other : map.Landmarks)
					free &= glm::distance(glm::vec2(other.x, other.z), at) > 2000.0f;
				if (!free)
					continue;
				const float tall = 55.0f + 45.0f * next(), foot = map.Heights[i];
				float top = foot;
				// A tower and two smaller ones against it, each on a skirt of fallen stone.
				for (int tower = 0; tower < 3; tower++)
				{
					const glm::vec2 centre = at + (tower ? glm::vec2(std::cos(turn + tower * 2.3f), std::sin(turn + tower * 2.3f)) * 26.0f : glm::vec2(0.0f));
					const float height = tall * (tower ? 0.35f + 0.3f * next() : 1.0f), radius = tower ? 12.0f : 18.0f;
					for (int dz = -8; dz <= 8; dz++)
					{
						for (int dx = -8; dx <= 8; dx++)
						{
							const size_t j = i + (ptrdiff_t)dz * n + dx;
							const float distance = glm::distance(glm::vec2(x + dx, z + dz) * spacing, centre);
							const float shaft = 1.0f - SmoothStep(radius * 0.7f, radius * 1.15f, distance);
							const float skirt = 0.16f * (1.0f - SmoothStep(radius, radius * 3.0f, distance));
							map.Heights[j] = std::max(map.Heights[j], foot + height * std::max(shaft, skirt));
							map.Water[j] = map.Heights[j];
							top = std::max(top, map.Heights[j]);
						}
					}
				}
				map.Landmarks.push_back({ at.x, top, at.y });
			}
		}
		// The sea along one side, its floor shelving away from a low shore. The map's rim is made the sea's level
		// there, so that the flood fills up to it.
		void LaySea(WorldMap& map, float spacing)
		{
			const int n = (int)map.Resolution, side = int(map.Seed % 4);
			const FastNoise shore = Layer(map.Seed, 21, 1400.0f, 4, FastNoise::FBM);
			auto cell = [&](int along, int in) { return size_t(side == 0 ? in * n + along : side == 1 ? (n - 1 - in) * n + along : side == 2 ? along * n + in : along * n + n - 1 - in); };
			float level = 0.0f;
			for (int along = 0; along < n; along++)
				level += std::min(map.Heights[cell(along, int(900.0f / spacing))], 450.0f);
			level = level / float(n) - 45.0f;
			for (int in = 0; in < n; in++)
			{
				for (int along = 0; along < n; along++)
				{
					const size_t i = cell(along, in);
					const float out = in * spacing + 650.0f * shore.GetNoise(along * spacing, 0.0f) + 250.0f * shore.GetNoise(in * spacing, along * spacing);
					float& height = map.Heights[i];
					// Higher ground takes longer to rise from the water, or every mountain ends in a wall at the sea.
					height = glm::mix(level - 12.0f, height, SmoothStep(500.0f, 1500.0f + 1.8f * std::max(height - level, 0.0f), out));
					if (std::abs(height - level) < 6.0f) // a beach
						height = level + (height - level) * 0.35f;
					if (in == 0 || ((along == 0 || along == n - 1) && out < 1000.0f))
						height = level;
				}
			}
			// The rest of the rim is at least that high, or the sea drains out over the lowest of it.
			for (int along = 0; along < n; along++)
			{
				for (const size_t i : { size_t(along), size_t((n - 1) * n + along), size_t(along) * n, size_t(along) * n + n - 1 })
					map.Heights[i] = std::max(map.Heights[i], level);
			}
		}
	}

	namespace
	{
		// The ground from layered noise worn by water and rock falls: the first generator, kept to compare with.
		void ShapeFromNoise(WorldMap& map, float spacing, uint32_t erosionSteps, const std::function<float(float, float, float)>& recipe,
			const WorldTuning& tuning, std::vector<uint32_t>& receiver, std::vector<uint32_t>& order)
		{
			const uint32_t n = map.Resolution, seed = map.Seed;
			const float size = map.Size;
			const uint32_t high = tuning.MountainSeed ? tuning.MountainSeed : seed, low = tuning.LandSeed ? tuning.LandSeed : seed;
			const float age = std::clamp(tuning.Age, 0.0f, 1.0f);
			const FastNoise warp = Layer(high, 1, 2500.0f, 3, FastNoise::FBM);
			const FastNoise land = Layer(low, 2, 5000.0f, 5, FastNoise::FBM);
			const FastNoise range = Layer(high, 3, 6000.0f, 3, FastNoise::FBM);
			const FastNoise ridge = Layer(high, 4, 4500.0f, 6, FastNoise::RigidMulti);
			const FastNoise hills = Layer(low, 5, 700.0f, 5, FastNoise::FBM);
			const FastNoise edges = Layer(high, 5, 700.0f, 5, FastNoise::FBM);
			// The open land is not the same everywhere: regions a few kilometres across each have their own shape, and
			// what is between them stays gently rolling.
			const FastNoise regionA = Layer(low, 9, 3200.0f, 2, FastNoise::FBM);
			const FastNoise regionB = Layer(low, 10, 3200.0f, 2, FastNoise::FBM);
			const FastNoise hummock = Layer(low, 11, 320.0f, 3, FastNoise::Billow);
			const FastNoise broken = Layer(low, 12, 700.0f, 4, FastNoise::RigidMulti);
			const FastNoise bench = Layer(low, 13, 1100.0f, 3, FastNoise::FBM);
			FastNoise knoll = Layer(low, 14, 420.0f, 1, FastNoise::FBM);
			knoll.SetNoiseType(FastNoise::Cellular);
			knoll.SetCellularReturnType(FastNoise::Distance);
			std::vector<float> massif(map.Heights.size()), regional(map.Heights.size());
			for (uint32_t z = 0; z < n; z++)
			{
				for (uint32_t x = 0; x < n; x++)
				{
					float px = x * spacing, pz = z * spacing;
					warp.GradientPerturbFractal(px, pz);
					const float mountains = SmoothStep(-0.15f, 0.35f, range.GetNoise(px, pz));
					const float peak = std::max(0.0f, ridge.GetNoise(px, pz) * 0.5f + 0.5f);
					// The great peaks stay inside the world: one cut off by its edge looks like a sheer wall.
					// The margin wavers by hundreds of metres, or ranges end in straight lines along the map's sides.
					const float border = std::min({ x, z, n - 1 - x, n - 1 - z }) / float(n - 1);
					const float waver = std::max(0.07f + 0.2f * edges.GetNoise(px * 0.45f + 7919.0f, pz * 0.45f), 0.0f);
					const float inland = SmoothStep(0.0f, 0.18f, border - waver);
					massif[(size_t)z * n + x] = mountains * peak * peak * peak * inland;
					map.Heights[(size_t)z * n + x] = 300.0f + land.GetNoise(px, pz) * 260.0f + hills.GetNoise(px, pz) * (65.0f + 100.0f * mountains)
						+ mountains * peak * peak * inland * 380.0f; // foothills, so peaks do not stand alone on a plain

					const float a = regionA.GetNoise(px, pz), b = regionB.GetNoise(px, pz);
					const float humps = SmoothStep(0.08f, 0.3f, a), ridged = SmoothStep(0.08f, 0.3f, -a);
					const float rest = 1.0f - humps - ridged;
					const float benches = rest * SmoothStep(0.08f, 0.3f, b), knolls = rest * SmoothStep(0.08f, 0.3f, -b);
					float shape = 0.0f;
					if (humps > 0.0f)
						shape += humps * hummock.GetNoise(px, pz) * 50.0f;
					if (ridged > 0.0f)
						shape += ridged * broken.GetNoise(px, pz) * 100.0f;
					if (benches > 0.0f) // flat tops with steep rims, one bench over another
						shape += benches * (SmoothStep(-0.04f, 0.04f, bench.GetNoise(px, pz)) + SmoothStep(0.2f, 0.28f, bench.GetNoise(px, pz))) * 50.0f;
					if (knolls > 0.0f) // rounded hills packed side by side (Voronoi)
						shape += knolls * -knoll.GetNoise(px, pz) * 100.0f;
					regional[(size_t)z * n + x] = shape * (1.0f - 0.8f * mountains);
				}
			}
			// Every world gets one summit of real mountain size; the seed picks how high, 2800 to 4200 m.
			const float summit = 2800.0f + float((high * 0x9E3779B9u) >> 20) / 4095.0f * 1400.0f;
			// Spread the noise's sharp tops over a few hundred metres, or the highest is a needle: the crags and the water
			// cut the detail back in.
			const std::vector<float> spread = Blurred(massif, (int)n, std::max(1, int(260.0f / spacing)));
			for (size_t i = 0; i < massif.size(); i++)
				massif[i] = glm::mix(massif[i], spread[i], glm::mix(0.6f, 0.9f, age));
			const float tallest = *std::max_element(massif.begin(), massif.end());
			std::vector<float> rise(massif.size());
			for (size_t i = 0; i < massif.size(); i++)
				rise[i] = std::pow(massif[i] / std::max(tallest, 0.001f), 0.72f) * summit * glm::mix(1.15f, 0.85f, age); // under 1: a mountain, not a needle
			// Not every range is the same: some are old and rounded, some are flat-topped mesas, the rest sharp.
			// The one with the summit stays sharp.
			const FastNoise kind = Layer(high, 15, 4200.0f, 1, FastNoise::FBM);
			const std::vector<float> worn = Blurred(rise, (int)n, std::max(1, int(450.0f / spacing)));
			const size_t top = std::max_element(rise.begin(), rise.end()) - rise.begin();
			for (uint32_t z = 0; z < n; z++)
			{
				for (uint32_t x = 0; x < n; x++)
				{
					const size_t i = (size_t)z * n + x;
					const float away = SmoothStep(2600.0f, 4200.0f, std::hypot(float(x) - float(top % n), float(z) - float(top / n)) * spacing);
					const float k = kind.GetNoise(x * spacing, z * spacing);
					const float old = away * SmoothStep(0.06f, 0.2f, k), mesa = away * SmoothStep(0.06f, 0.2f, -k);
					const float h = glm::mix(rise[i], worn[i] * 0.75f, old);
					const float table = 420.0f * SmoothStep(120.0f, 210.0f, rise[i]) + 330.0f * SmoothStep(650.0f, 780.0f, rise[i]) + 0.08f * rise[i];
					map.Heights[i] += glm::mix(h, table, mesa);
				}
			}

			if (recipe)
			{
				for (uint32_t z = 0; z < n; z++)
				{
					for (uint32_t x = 0; x < n; x++)
						map.Heights[(size_t)z * n + x] = recipe(x * spacing - 0.5f * size, z * spacing - 0.5f * size, map.Heights[(size_t)z * n + x]);
				}
			}

			// The edge is where water leaves, so it never erodes by itself. Without this it stays at its old
			// height and becomes a wall hundreds of metres tall around the worn land.
			auto lowerEdge = [&]()
			{
				for (uint32_t i = 0; i < n; i++)
				{
					const uint32_t in = std::clamp(i, 1u, n - 2);
					map.Heights[i] = map.Heights[n + in];
					map.Heights[(size_t)(n - 1) * n + i] = map.Heights[(size_t)(n - 2) * n + in];
					map.Heights[(size_t)i * n] = map.Heights[(size_t)in * n + 1];
					map.Heights[(size_t)i * n + n - 1] = map.Heights[(size_t)in * n + n - 2];
				}
			};

			// Ribs and gullies on the great mountains, for the erosion and the rock falls to work on.
			const FastNoise crags = Layer(high, 7, 650.0f, 4, FastNoise::RigidMulti);
			for (uint32_t z = 0; z < n; z++)
			{
				for (uint32_t x = 0; x < n; x++)
				{
					const size_t i = (size_t)z * n + x;
					map.Heights[i] += crags.GetNoise(x * spacing, z * spacing) * 170.0f * SmoothStep(900.0f, 2200.0f, map.Heights[i]);
				}
			}

			// Stream-power erosion (Braun and Willett 2013, implicit): valleys cut where much water flows.
			receiver.resize(map.Heights.size());
			for (uint32_t step = 0; step < erosionSteps; step++)
			{
				// Late, so the water only has time to cut ways out of the new hollows and line the new slopes, not to
				// wear the shapes away.
				if (step == erosionSteps - std::min(erosionSteps, 7u))
				{
					for (size_t i = 0; i < regional.size(); i++)
						map.Heights[i] += regional[i];
					lowerEdge();
				}
				Flood(map, map.Water, receiver, order, seed);
				Drain(map, receiver, order);
				for (uint32_t i : order)
				{
					const uint32_t r = receiver[i];
					if (r == i || map.Heights[i] <= map.Heights[r])
						continue;
					const bool diagonal = i % n != r % n && i / n != r / n;
					const float cut = glm::mix(0.006f, 0.01f, age) * std::sqrt(map.Drainage[i]) * (diagonal ? 0.7071f : 1.0f);
					map.Heights[i] = (map.Heights[i] + cut * map.Heights[r]) / (1.0f + cut);
				}
				lowerEdge();
				// Sediment settles in shallow water, so only the deep basins stay lakes.
				for (size_t i = 0; i < map.Heights.size(); i++)
				{
					const float depth = map.Water[i] - map.Heights[i];
					if (depth < 9.0f)
						map.Heights[i] += depth * 0.2f;
				}
				// Soil creeps down hillsides, which rounds off the gullies where little water runs.
				for (uint32_t z = 1; z + 1 < n; z++)
				{
					for (uint32_t x = 1; x + 1 < n; x++)
					{
						const size_t i = (size_t)z * n + x;
						// Soil, so not on the high peaks, which it would round into smooth cones.
						if (map.Drainage[i] < 40.0f && map.Heights[i] < 1300.0f)
							map.Heights[i] += ((map.Heights[i - 1] + map.Heights[i + 1] + map.Heights[i - n] + map.Heights[i + n]) * 0.25f - map.Heights[i]) * glm::mix(0.15f, 0.45f, age);
					}
				}
				// Loose slopes slide: nothing but rock stays steeper than about 52 degrees.
				for (uint32_t i : order)
				{
					const uint32_t r = receiver[i];
					const float limit = map.Heights[r] + spacing * 1.3f * (r % n != i % n && r / n != i / n ? 1.41421356f : 1.0f);
					if (r != i && map.Heights[i] > limit)
						map.Heights[i] += (limit - map.Heights[i]) * 0.5f;
				}
			}
			// Rock that stands too steep breaks off and piles up below as scree. Harder bands hold steeper
			// faces, which gives cliffs above fans of loose stone.
			const FastNoise hardness = Layer(seed, 6, 900.0f, 4, FastNoise::FBM);
			std::vector<float> talus(map.Heights.size()), change(map.Heights.size());
			for (uint32_t z = 0; z < n; z++)
			{
				for (uint32_t x = 0; x < n; x++)
						talus[(size_t)z * n + x] = spacing * glm::mix(1.25f, 0.75f, age) * std::clamp(1.15f + 1.6f * hardness.GetNoise(x * spacing, z * spacing), 0.75f, 2.2f);
			}
			const int step[8] = { -1, 1, -(int)n, (int)n, -(int)n - 1, -(int)n + 1, (int)n - 1, (int)n + 1 };
			for (uint32_t pass = 0; pass < 60; pass++)
			{
				std::fill(change.begin(), change.end(), 0.0f);
				for (uint32_t z = 1; z + 1 < n; z++)
				{
					for (uint32_t x = 1; x + 1 < n; x++)
					{
						const size_t i = (size_t)z * n + x;
						float excess[8], total = 0.0f, most = 0.0f;
						for (int k = 0; k < 8; k++)
						{
							excess[k] = std::max(0.0f, map.Heights[i] - map.Heights[i + step[k]] - talus[i] * (k < 4 ? 1.0f : 1.41421356f));
							total += excess[k];
							most = std::max(most, excess[k]);
						}
						if (total <= 0.0f)
							continue;
						const float moved = most * 0.4f;
						change[i] -= moved;
						for (int k = 0; k < 8; k++)
							change[i + step[k]] += moved * excess[k] / total;
					}
				}
				for (size_t i = 0; i < change.size(); i++)
					map.Heights[i] += change[i];
			}
			// Beds of harder and softer rock: where the hard ones reach the surface of a steep hillside they stand out
			// as walls with ledges over them.
			const FastNoise beds = Layer(seed, 8, 1100.0f, 3, FastNoise::FBM);
			const std::vector<float> smooth = map.Heights;
			// No two beds are as thick: 30 to 90 m each, from below the foot of the mountains to above any summit.
			std::vector<float> ledges = { 0.0f };
			for (uint32_t k = 0; ledges.back() < 6000.0f; k++)
				ledges.push_back(ledges.back() + 30.0f + 60.0f * glm::fract((float)(((seed + k * 7919u) * 2654435761u) >> 8) / 1024.0f));
			for (uint32_t z = 1; z + 1 < n; z++)
			{
				for (uint32_t x = 1; x + 1 < n; x++)
				{
					const size_t i = (size_t)z * n + x;
					const float slope = std::hypot(smooth[i + 1] - smooth[i - 1], smooth[i + n] - smooth[i - n]) / (2.0f * spacing);
					const float patch = SmoothStep(-0.1f, 0.25f, beds.GetNoise(x * spacing, z * spacing));
					const float weight = patch * SmoothStep(0.55f, 1.0f, slope) * SmoothStep(450.0f, 700.0f, smooth[i]);
					if (weight <= 0.0f)
						continue;
					// The beds dip and swell a little, or every ledge in the world is at the same height.
					const float lift = 25.0f * beds.GetNoise(x * spacing * 0.4f + 9000.0f, z * spacing * 0.4f);
					const float u = glm::clamp(smooth[i] + lift, 0.0f, 5999.0f);
					const auto above = std::upper_bound(ledges.begin(), ledges.end(), u);
					const float bottom = *(above - 1), top = *above;
					const float shaped = glm::mix(bottom, top, SmoothStep(0.3f, 0.7f, (u - bottom) / (top - bottom))) - lift;
					// A bed only a few samples up a steep face comes out as saw teeth: the shader's bands carry it there.
					const float held = SmoothStep(3.0f, 6.0f, (top - bottom) / (slope * spacing));
					map.Heights[i] = glm::mix(smooth[i], shaped, 0.7f * weight * held);
				}
			}
			CarveGullies(map, spacing);
			if (erosionSteps > 0)
				LayFans(map, receiver, order, spacing);
			lowerEdge();
			// Shave the teeth that grid-aligned valleys leave along high ridges.
			const std::vector<float> rough = map.Heights;
			for (uint32_t z = 1; z + 1 < n; z++)
			{
				for (uint32_t x = 1; x + 1 < n; x++)
				{
					const size_t i = (size_t)z * n + x;
					const float around = (rough[i - 1] + rough[i + 1] + rough[i - n] + rough[i + n]
						+ rough[i - n - 1] + rough[i - n + 1] + rough[i + n - 1] + rough[i + n + 1]) * 0.125f;
					if (rough[i] > around)
						map.Heights[i] += (around - rough[i]) * (rough[i] < 1300.0f ? 0.8f : 0.3f);
				}
			}
		}
	}

	WorldMap GenerateWorldMap(uint32_t seed, uint32_t resolution, float size, uint32_t erosionSteps,
		const std::function<float(float, float, float)>& recipe, const WorldTuning& tuning)
	{
		WorldMap map;
		map.Resolution = std::max(resolution, 3u);
		map.Seed = seed;
		map.Size = size;
		const uint32_t n = map.Resolution;
		const float spacing = size / float(n - 1);
		map.Heights.resize((size_t)n * n);

		std::vector<uint32_t> receiver, order;
		const std::vector<float> real = tuning.RealLand ? QuiltRealLand(seed) : std::vector<float>();
		if (real.empty())
			ShapeFromNoise(map, spacing, erosionSteps, recipe, tuning, receiver, order);
		else
		{
			// The measured ground, sampled at the map's own resolution. Its age is its own.
			for (uint32_t z = 0; z < n; z++)
			{
				for (uint32_t x = 0; x < n; x++)
				{
					const float u = float(x) / float(n - 1) * 1280.0f, v = float(z) / float(n - 1) * 1280.0f;
					const int i = std::min((int)u, 1279), j = std::min((int)v, 1279);
					const float* row = &real[(size_t)j * 1281 + i];
					float& height = map.Heights[(size_t)z * n + x];
					height = glm::mix(glm::mix(row[0], row[1], u - i), glm::mix(row[1281], row[1282], u - i), v - j);
					if (recipe)
						height = recipe(x * spacing - 0.5f * size, z * spacing - 0.5f * size, height);
				}
			}
			receiver.resize(map.Heights.size());
		}
		if (tuning.Sea)
			LaySea(map, spacing);
		Flood(map, map.Water, receiver, order, seed);
		Drain(map, receiver, order);
		// The routing fill has small steps in it; lake surfaces must be level. `order` runs uphill, but
		// not exactly in level-fill order, so fill again from the edge.
		FillLevel(map);
		// A shallow puddle is not a lake.
		for (size_t i = 0; i < map.Heights.size(); i++)
		{
			if (map.Water[i] - map.Heights[i] < 4.0f)
				map.Water[i] = map.Heights[i];
		}
		FindLakes(map, spacing);
		BuildRivers(map, receiver, spacing);
		ShapeShores(map, spacing);
		LaySlides(map, spacing);
		BuildWorldRoads(map);
		RaiseLandmarks(map, spacing);
		BuildWorldCaves(map);
		return map;
	}

	bool GrantsWish(const WorldMap& map, WorldWish wish)
	{
		const float spacing = map.Size / float(map.Resolution - 1);
		const int n = (int)map.Resolution;
		auto area = [&](const WorldLake& lake) { return float(lake.Samples) * spacing * spacing; };
		switch (wish)
		{
			case WorldWish::BigLake: return !map.Lakes.empty() && area(map.Lakes.front()) > 500000.0f;
			case WorldWish::ManyLakes: return map.Lakes.size() >= (map.Resolution < 1000 ? 18u : 14u); // rough maps count more
			case WorldWish::HighSummit: return *std::max_element(map.Heights.begin(), map.Heights.end()) > 3600.0f;
			case WorldWish::LakeUnderMountain: break;
		}
		for (const WorldLake& lake : map.Lakes)
		{
			if (area(lake) < 120000.0f)
				continue;
			const float x = 0.5f * (lake.MinX + lake.MaxX), z = 0.5f * (lake.MinZ + lake.MaxZ);
			const int reach = int(1500.0f / spacing), cx = int(x / spacing), cz = int(z / spacing);
			for (int j = std::max(cz - reach, 0); j <= std::min(cz + reach, n - 1); j++)
				for (int i = std::max(cx - reach, 0); i <= std::min(cx + reach, n - 1); i++)
					if (map.Heights[(size_t)j * n + i] > lake.Level + 1200.0f)
						return true;
		}
		return false;
	}

	uint32_t FindWorldSeed(uint32_t from, WorldWish wish, const WorldTuning& tuning)
	{
		for (uint32_t seed = std::max(from, 1u); seed < std::max(from, 1u) + 40; seed++)
		{
			if (GrantsWish(GenerateWorldMap(seed, 321, 10000.0f, 30, {}, tuning), wish))
				return seed;
		}
		return 0;
	}

	std::string DescribeSpot(const WorldMap& map, float x, float z, const WorldTuning& tuning)
	{
		const int n = (int)map.Resolution;
		const float spacing = map.Size / float(n - 1);
		const glm::vec2 at = glm::vec2(x, z) + map.Size * 0.5f;
		const int i = std::clamp(int(at.x / spacing + 0.5f), 1, n - 2), j = std::clamp(int(at.y / spacing + 0.5f), 1, n - 2);
		const size_t s = (size_t)j * n + i;
		const float height = map.Heights[s];
		const float slope = std::hypot(map.Heights[s + 1] - map.Heights[s - 1], map.Heights[s + n] - map.Heights[s - n]) / (2.0f * spacing);
		std::string text = std::format("{:.0f} m up, sloping {:.0f} degrees.", height, glm::degrees(std::atan(slope)));
		if (map.LakeOf[s] == WorldMap::RiverSample)
			text += "\nA river bed: water from uphill cut its way here and runs on to a lake or the edge of the world.";
		else if (map.LakeOf[s])
			text += std::format("\nUnder Lake {}: a hollow the water could not drain out of, filled to {:.0f} m.", map.LakeOf[s], map.Water[s]);
		for (const WorldFall& fall : map.Falls)
		{
			if (glm::distance(glm::vec2(fall.Top.x, fall.Top.z), at) < 30.0f)
				text += std::format("\nA waterfall: the river drops {:.0f} m here, where it was steepest.", fall.Top.y - fall.Bottom.y);
		}
		if (map.RoadAt[s])
			text += "\nOn a road: the route avoided climbs and water, and the ground was cut or filled to keep it gentle.";
		const float drained = map.Drainage[s] * spacing * spacing / 1.0e6f;
		if (!map.LakeOf[s] && drained > 0.3f)
			text += std::format("\nIn a valley that gathers the rain of {:.1f} square km, which is what wore it down.", drained);
		if (slope > 1.0f)
			text += "\nToo steep for soil, so it stands as bare rock. Loose stone slid off it and piled up below.";
		else if (!map.LakeOf[s] && slope > 0.55f && height > 450.0f)
			text += "\nA steep hillside, where beds of harder rock stand out as ledges and rain cuts gullies.";
		if (height > 700.0f)
		{
			const float kind = Layer(tuning.MountainSeed ? tuning.MountainSeed : map.Seed, 15, 4200.0f, 1, FastNoise::FBM).GetNoise(at.x, at.y);
			text += kind > 0.13f ? "\nPart of an old range, worn round." : kind < -0.13f ? "\nPart of a flat-topped range: a hard cap protects the rock under it."
				: "\nPart of a sharp young range.";
		}
		if (!map.Rubble.empty() && map.Rubble[s])
			text += "\nA landslide: the face above gave way and left its broken blocks here.";
		for (const glm::vec3& tower : map.Landmarks)
		{
			if (glm::distance(glm::vec2(tower.x, tower.z), at) < 45.0f)
				text += "\nA rock tower: a hard core left standing when the ground around it wore away.";
		}
		if (height > 2000.0f)
			text += "\nHigh enough to hold snow, more of it on the side away from the wind.";
		if (!map.LakeOf[s])
		{
			for (const WorldLake& lake : map.Lakes)
			{
				if (at.x > lake.MinX - 100.0f && at.x < lake.MaxX + 100.0f && at.y > lake.MinZ - 100.0f && at.y < lake.MaxZ + 100.0f && std::abs(height - lake.Level) < 3.0f)
				{
					text += "\nLow ground beside a lake: shore mud, sandbar or swamp.";
					break;
				}
			}
		}
		return text;
	}

}

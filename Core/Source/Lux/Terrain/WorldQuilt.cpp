// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

// The ground of a world, made of real ground: large pieces of measured mountain ranges laid side by side by the
// seed and joined. Published methods, none of them noise:
//   - patch-based terrain synthesis from height maps: Zhou, Sun, Turk and Rehg, "Terrain Synthesis from Digital
//     Elevation Models", IEEE TVCG 13(4), 2007
//   - the cut between two pieces where they differ least: Efros and Freeman, "Image Quilting", SIGGRAPH 2001
//   - keeping the real slopes and bending only the levels, so joins do not show: Perez, Gangnet and Blake,
//     "Poisson Image Editing", SIGGRAPH 2003 (screened)
//   - outlets through closed hollows along the lowest ground: Lindsay, "Efficient hybrid breaching-filling sink
//     removal methods", Hydrological Processes 30, 2016
// The pieces are U.S. Geological Survey 3DEP elevation (public domain), fetched by
// tests/worldgen/fetch_real_terrain.py. tests/worldgen/realism.py measures the result against ranges not used here.

#include "lpch.h"
#include "WorldMap.h"

#include <stb_image.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <mutex>
#include <queue>
#include <random>

namespace Lux {

	namespace
	{
		constexpr int Side = 1281;   // samples of a piece's source and of the result, 10 km
		constexpr int Piece = 640;   // 5 km
		constexpr int Overlap = 192; // 1.5 km shared with the neighbour
		constexpr int Count = 3;     // pieces along a side
		constexpr int Tries = 400;
		constexpr float Level = 1600.0f; // the height the world's ground is kept around

		using Tile = std::vector<float>;

		// The source ranges, read once. Empty when the files are not there.
		const std::vector<Tile>& Exemplars()
		{
			static std::vector<Tile> tiles;
			static std::once_flag once;
			std::call_once(once, []()
				{
					for (int i = 0;; i++)
					{
						const std::string path = "Resources/Terrain/Exemplars/" + std::to_string(i) + ".png";
						int width = 0, height = 0, channels = 0;
						stbi_us* pixels = stbi_load_16(path.c_str(), &width, &height, &channels, 1);
						if (!pixels || width != Side || height != Side)
						{
							stbi_image_free(pixels);
							break;
						}
						Tile tile((size_t)Side * Side);
						for (size_t k = 0; k < tile.size(); k++)
							tile[k] = pixels[k] * 0.1f; // decimetres
						stbi_image_free(pixels);
						tiles.push_back(std::move(tile));
					}
				});
			return tiles;
		}

		// A piece of a tile, turned a quarter `Turn` times and maybe mirrored.
		struct Source
		{
			const Tile* From = nullptr;
			int X = 0, Z = 0, Turn = 0;
			bool Mirror = false;

			float At(int x, int z) const
			{
				if (Mirror)
					x = Piece - 1 - x;
				for (int k = 0; k < Turn; k++)
				{
					const int was = x;
					x = z;
					z = Piece - 1 - was;
				}
				return (*From)[(size_t)(Z + z) * Side + X + x];
			}
		};

		// Where the new piece begins in each row of a shared strip: the path down it along which old and new differ
		// least. `error` is rows x Overlap.
		std::vector<int> Seam(std::vector<float> error)
		{
			for (int row = 1; row < Piece; row++)
			{
				for (int k = 0; k < Overlap; k++)
				{
					const float* above = &error[(size_t)(row - 1) * Overlap];
					error[(size_t)row * Overlap + k] += std::min({ above[std::max(k - 1, 0)], above[k], above[std::min(k + 1, Overlap - 1)] });
				}
			}
			std::vector<int> cut(Piece);
			const float* last = &error[(size_t)(Piece - 1) * Overlap];
			cut[Piece - 1] = int(std::min_element(last, last + Overlap) - last);
			for (int row = Piece - 2; row >= 0; row--)
			{
				const float* here = &error[(size_t)row * Overlap];
				const int from = std::max(cut[row + 1] - 1, 0), to = std::min(cut[row + 1] + 2, Overlap);
				cut[row] = int(std::min_element(here + from, here + to) - here);
			}
			return cut;
		}

		// Solves (lambda - laplacian) e = f on an n x n grid with free edges, by multigrid V-cycles.
		void Cycle(std::vector<float>& e, const std::vector<float>& f, int n, float lambda)
		{
			auto smooth = [&](int sweeps)
			{
				for (int sweep = 0; sweep < sweeps * 2; sweep++)
				{
					for (int z = 0; z < n; z++)
					{
						for (int x = (z + sweep) & 1; x < n; x += 2)
						{
							const size_t i = (size_t)z * n + x;
							float sum = f[i], weight = lambda;
							if (x > 0) sum += e[i - 1], weight += 1.0f;
							if (x + 1 < n) sum += e[i + 1], weight += 1.0f;
							if (z > 0) sum += e[i - n], weight += 1.0f;
							if (z + 1 < n) sum += e[i + n], weight += 1.0f;
							e[i] = sum / weight;
						}
					}
				}
			};
			if (n <= 8)
			{
				smooth(40);
				return;
			}
			smooth(2);
			const int half = (n + 1) / 2;
			std::vector<float> coarse((size_t)half * half, 0.0f), correction((size_t)half * half, 0.0f);
			for (int z = 0; z < n; z++)
			{
				for (int x = 0; x < n; x++)
				{
					const size_t i = (size_t)z * n + x;
					float left = f[i] - lambda * e[i];
					if (x > 0) left += e[i - 1] - e[i];
					if (x + 1 < n) left += e[i + 1] - e[i];
					if (z > 0) left += e[i - n] - e[i];
					if (z + 1 < n) left += e[i + n] - e[i];
					coarse[(size_t)(z / 2) * half + x / 2] += left; // four fine cells, whose spacing is half: they add up
				}
			}
			Cycle(correction, coarse, half, lambda * 4.0f);
			for (int z = 0; z < n; z++)
			{
				for (int x = 0; x < n; x++)
				{
					// Between the coarse cells' middles.
					const float u = std::clamp(0.5f * x - 0.25f, 0.0f, float(half - 1)), v = std::clamp(0.5f * z - 0.25f, 0.0f, float(half - 1));
					const int a = std::min((int)u, half - 2), b = std::min((int)v, half - 2);
					const float s = u - a, t = v - b;
					const float* row = &correction[(size_t)b * half + a];
					e[(size_t)z * n + x] += (row[0] * (1 - s) + row[1] * s) * (1 - t) + (row[half] * (1 - s) + row[half + 1] * s) * t;
				}
			}
			smooth(2);
		}

		// Cuts each closed hollow's way out along the lowest ground; what would need a deeper cut stays a lake.
		void Breach(std::vector<float>& heights, int n)
		{
			constexpr float deepest = 60.0f;
			std::vector<int> parent(heights.size(), -1), order;
			std::vector<uint8_t> seen(heights.size());
			using Item = std::pair<float, int>;
			std::priority_queue<Item, std::vector<Item>, std::greater<Item>> open;
			for (int i = 0; i < n * n; i++)
			{
				if (i < n || i >= n * (n - 1) || i % n == 0 || i % n == n - 1)
					seen[i] = 1, open.push({ heights[i], i });
			}
			order.reserve(heights.size());
			while (!open.empty())
			{
				const int i = open.top().second;
				open.pop();
				order.push_back(i);
				for (const int step : { -1, 1, -n, n, -n - 1, -n + 1, n - 1, n + 1 })
				{
					const int j = i + step;
					if (j >= 0 && j < n * n && !seen[j] && std::abs(j % n - i % n) < 2)
						seen[j] = 1, parent[j] = i, open.push({ heights[j], j });
				}
			}
			const std::vector<float> was = heights;
			for (size_t k = order.size(); k-- > 0;)
			{
				const int i = order[k], r = parent[i];
				if (r >= 0 && heights[r] > heights[i] - 0.02f)
					heights[r] = std::max(heights[i] - 0.02f, was[r] - deepest);
			}
		}
	}

	std::vector<float> QuiltRealLand(uint32_t seed)
	{
		const std::vector<Tile>& tiles = Exemplars();
		if (tiles.empty())
			return {};

		// The standard fixes what mt19937 returns, so a seed is the same world with every compiler.
		std::mt19937 random(seed);
		constexpr int step = Piece - Overlap, size = step * (Count - 1) + Piece;
		std::vector<float> levels((size_t)size * size);
		std::vector<uint8_t> owner((size_t)size * size, 0xFF);
		struct Laid { Source Piece; int X, Z; };
		std::vector<Laid> laid;

		for (int row = 0; row < Count; row++)
		{
			for (int col = 0; col < Count; col++)
			{
				const int left = col * step, top = row * step;
				// The samples already covered, every fourth: enough to choose by.
				std::vector<std::pair<int, int>> shared;
				for (int z = 0; z < Piece; z += 4)
				{
					for (int x = 0; x < Piece; x += 4)
					{
						if (owner[(size_t)(top + z) * size + left + x] != 0xFF)
							shared.push_back({ x, z });
					}
				}
				Source best;
				float bestScore = std::numeric_limits<float>::max(), bestOffset = 0.0f;
				for (int attempt = 0; attempt < (shared.empty() ? 1 : Tries); attempt++)
				{
					Source source;
					source.From = &tiles[random() % tiles.size()];
					source.X = int(random() % (Side - Piece));
					source.Z = int(random() % (Side - Piece));
					source.Turn = int(random() % 4);
					source.Mirror = random() % 2 != 0;
					float sum = 0.0f, squares = 0.0f;
					for (int z = 0; z < Piece; z += 16)
					{
						for (int x = 0; x < Piece; x += 16)
						{
							const float h = source.At(x, z);
							sum += h, squares += h * h;
						}
					}
					constexpr float samples = float((Piece / 16) * (Piece / 16));
					const float mean = sum / samples, relief = std::sqrt(std::max(squares / samples - mean * mean, 0.0f));
					float offset = Level - mean, score = 0.0f;
					if (!shared.empty())
					{
						float total = 0.0f, square = 0.0f;
						for (const auto& [x, z] : shared)
						{
							const float d = levels[(size_t)(top + z) * size + left + x] - source.At(x, z);
							total += d, square += d * d;
						}
						offset = total / float(shared.size());
						// The mismatch against the piece's own relief, or flat ground always wins.
						score = std::sqrt(std::max(square / float(shared.size()) - offset * offset, 0.0f)) / (relief + 1.0f)
							+ 0.0005f * std::abs(mean + offset - Level);
					}
					if (score < bestScore)
						best = source, bestScore = score, bestOffset = offset;
				}

				std::vector<int> cutLeft, cutTop;
				if (col || row)
				{
					std::vector<float> error((size_t)Piece * Overlap);
					auto differ = [&](int x, int z)
					{
						const size_t i = (size_t)(top + z) * size + left + x;
						const float d = owner[i] == 0xFF ? 0.0f : best.At(x, z) + bestOffset - levels[i];
						return d * d;
					};
					if (col)
					{
						for (int z = 0; z < Piece; z++)
							for (int k = 0; k < Overlap; k++)
								error[(size_t)z * Overlap + k] = differ(k, z);
						cutLeft = Seam(error);
					}
					if (row)
					{
						for (int x = 0; x < Piece; x++)
							for (int k = 0; k < Overlap; k++)
								error[(size_t)x * Overlap + k] = differ(x, k);
						cutTop = Seam(error);
					}
				}
				for (int z = 0; z < Piece; z++)
				{
					for (int x = 0; x < Piece; x++)
					{
						const size_t i = (size_t)(top + z) * size + left + x;
						const bool mine = owner[i] == 0xFF || ((cutLeft.empty() || x >= cutLeft[z]) && (cutTop.empty() || z >= cutTop[x]));
						if (mine)
							levels[i] = best.At(x, z) + bestOffset, owner[i] = (uint8_t)laid.size();
					}
				}
				laid.push_back({ best, left, top });
			}
		}

		// The real slopes inside every piece; where two meet, the average of what each has there. What that differs
		// from the laid levels is spread out smoothly: (lambda - laplacian) e = laplacian(levels) - div(slopes).
		auto slope = [&](int x, int z, int dx, int dz)
		{
			auto of = [&](uint8_t which)
			{
				const Laid& piece = laid[which];
				const int u = std::clamp(x - piece.X, 0, Piece - 1 - dx), v = std::clamp(z - piece.Z, 0, Piece - 1 - dz);
				return piece.Piece.At(u + dx, v + dz) - piece.Piece.At(u, v);
			};
			const uint8_t a = owner[(size_t)z * size + x], b = owner[(size_t)(z + dz) * size + x + dx];
			return a == b ? of(a) : 0.5f * (of(a) + of(b));
		};
		std::vector<float> residual((size_t)Side * Side, 0.0f);
		for (int z = 0; z < Side; z++)
		{
			for (int x = 0; x < Side; x++)
			{
				const size_t i = (size_t)z * Side + x, at = (size_t)z * size + x;
				// Each edge between neighbours, counted for both its ends.
				if (x + 1 < Side)
				{
					const float off = (levels[at + 1] - levels[at]) - slope(x, z, 1, 0);
					residual[i] += off, residual[i + 1] -= off;
				}
				if (z + 1 < Side)
				{
					const float off = (levels[at + size] - levels[at]) - slope(x, z, 0, 1);
					residual[i] += off, residual[i + Side] -= off;
				}
			}
		}
		std::vector<float> correction(residual.size(), 0.0f);
		const float lambda = std::pow(6.2831853f / 500.0f, 2.0f);
		for (int cycle = 0; cycle < 6; cycle++)
			Cycle(correction, residual, Side, lambda);

		std::vector<float> heights((size_t)Side * Side);
		for (int z = 0; z < Side; z++)
		{
			for (int x = 0; x < Side; x++)
				heights[(size_t)z * Side + x] = levels[(size_t)z * size + x] + correction[(size_t)z * Side + x];
		}
		// Brought down so the low ground sits where the rest of the generator expects it (roads, forests, snow are
		// all chosen by height): the slopes and the relief stay as measured.
		std::vector<float> sorted = heights;
		const auto low = sorted.begin() + sorted.size() / 20;
		std::nth_element(sorted.begin(), low, sorted.end());
		const float down = *low - 300.0f;
		for (float& h : heights)
			h -= down;
		Breach(heights, Side);
		return heights;
	}

}

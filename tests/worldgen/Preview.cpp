// Draws top-down pictures of generated worlds and checks that a seed repeats.
#include "Lux/Terrain/WorldMap.h"

#include "FastNoise.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <GLFW/deps/stb_image_write.h>
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

static void DrawView(const Lux::WorldMap& map, const std::string& path);

static void Draw(const Lux::WorldMap& map, const std::string& path)
{
	const int n = (int)map.Resolution;
	const float spacing = map.Size / float(n - 1);
	std::vector<uint8_t> image((size_t)n * n * 3);
	auto height = [&](int x, int z) { return map.Water[(size_t)std::clamp(z, 0, n - 1) * n + std::clamp(x, 0, n - 1)]; };
	for (int z = 0; z < n; z++)
	{
		for (int x = 0; x < n; x++)
		{
			const size_t i = (size_t)z * n + x;
			const float h = map.Heights[i];
			const float dx = (height(x + 1, z) - height(x - 1, z)) / (2 * spacing);
			const float dz = (height(x, z + 1) - height(x, z - 1)) / (2 * spacing);
			const float slope = std::sqrt(dx * dx + dz * dz);
			const float light = std::clamp(0.45f + 0.75f * (dx * 0.55f + dz * 0.55f + 0.62f) / std::sqrt(1 + slope * slope), 0.25f, 1.25f);
			float c[3] = { 106, 138, 70 };                                  // meadow
			auto mix = [&](float r, float g, float b, float t) { t = std::clamp(t, 0.0f, 1.0f); c[0] += (r - c[0]) * t; c[1] += (g - c[1]) * t; c[2] += (b - c[2]) * t; };
			mix(52, 88, 52, (h - 380) / 200 * (1 - (h - 1700) / 300));        // forest belt
			mix(132, 128, 92, (h - 1600) / 300);                             // alpine grass
			mix(128, 118, 108, (slope - 0.75f) / 0.3f);                    // rock
			mix(240, 244, 248, std::clamp((h - 2100) / 250, 0.0f, 1.0f) * std::clamp((1.9f - slope) / 0.6f, 0.0f, 1.0f));  // snow
			const bool lake = map.Water[i] > h;
			const bool river = map.Drainage[i] * spacing * spacing > 250000.0f;
			const float shade = lake ? 1.0f : light;
			if (lake || river)
				mix(52, 108, 150, 1.0f);
			for (int k = 0; k < 3; k++)
				image[i * 3 + k] = (uint8_t)std::clamp(c[k] * shade, 0.0f, 255.0f);
		}
	}
	stbi_write_png(path.c_str(), n, n, 3, image.data(), n * 3);
}

// The view from a valley toward the highest summit. The fine detail and the trees are invented here to
// stand in for what the streamed tiles will add.
static void DrawView(const Lux::WorldMap& map, const std::string& path)
{
	const int n = (int)map.Resolution, width = 3200, heightPixels = 2000;
	const float spacing = map.Size / float(n - 1);
	const size_t top = std::max_element(map.Heights.begin(), map.Heights.end()) - map.Heights.begin();
	const float tx = (top % n) * spacing, tz = (top / n) * spacing, highest = map.Heights[top] + 40.0f;

	auto sample = [&](const std::vector<float>& values, float x, float z)
	{
		const float fx = std::clamp(x / spacing, 0.0f, float(n - 2)), fz = std::clamp(z / spacing, 0.0f, float(n - 2));
		const int ix = (int)fx, iz = (int)fz;
		const float u = fx - ix, v = fz - iz;
		const size_t i = (size_t)iz * n + ix;
		return (values[i] * (1 - u) + values[i + 1] * u) * (1 - v) + (values[i + n] * (1 - u) + values[i + n + 1] * u) * v;
	};
	FastNoise rough(11);
	rough.SetNoiseType(FastNoise::PerlinFractal);
	rough.SetFractalType(FastNoise::RigidMulti);
	rough.SetFractalOctaves(5);
	rough.SetFrequency(1.0f / 260.0f);
	FastNoise soft(12);
	soft.SetNoiseType(FastNoise::PerlinFractal);
	soft.SetFractalOctaves(4);
	soft.SetFrequency(1.0f / 320.0f);
	auto slopeAt = [&](float x, float z, float& dx, float& dz)
	{
		dx = (sample(map.Heights, x + spacing, z) - sample(map.Heights, x - spacing, z)) / (2 * spacing);
		dz = (sample(map.Heights, x, z + spacing) - sample(map.Heights, x, z - spacing)) / (2 * spacing);
		return std::sqrt(dx * dx + dz * dz);
	};
	auto smooth = [](float a, float b, float v) { const float t = std::clamp((v - a) / (b - a), 0.0f, 1.0f); return t * t * (3 - 2 * t); };
	// Ground with crags on the steep parts.
	auto ground = [&](float x, float z)
	{
		float dx, dz;
		const float steep = slopeAt(x, z, dx, dz);
		return sample(map.Heights, x, z) + (rough.GetNoise(x, z) * 55.0f + rough.GetNoise(x * 5, z * 5) * 9.0f) * smooth(0.6f, 1.4f, steep);
	};
	auto forest = [&](float x, float z, float h, float slope)
	{
		return smooth(1750.0f, 1450.0f, h + soft.GetNoise(x * 2, z * 2) * 400.0f) * smooth(1.1f, 0.8f, slope)
			* smooth(-0.12f, 0.08f, soft.GetNoise(x + 3000, z) + (h - 450.0f) / 900.0f);
	};

	float cx = tx, cz = tz, best = 1e9f;
	for (int a = 0; a < 360; a++)
	{
		const float x = tx + std::cos(a * 0.0174533f) * 5500.0f, z = tz + std::sin(a * 0.0174533f) * 5500.0f;
		if (x < 300 || z < 300 || x > map.Size - 300 || z > map.Size - 300)
			continue;
		const float h = sample(map.Heights, x, z);
		if (sample(map.Water, x, z) - h > 0.5f)
			continue;
		float blocked = -1e9f;
		for (float d = 60.0f; d < 3000.0f; d += 60.0f)
			blocked = std::max(blocked, (sample(map.Heights, x + (tx - x) * d / 5500.0f, z + (tz - z) * d / 5500.0f) - h - 40.0f) / d);
		blocked += std::max(0.0f, h - 700.0f) * 0.01f; // stand in a valley, not on the next mountain
		if (blocked < best)
			best = blocked, cx = x, cz = z;
	}
	const float eye = sample(map.Water, cx, cz) + 60.0f;
	const float yaw = std::atan2(tz - cz, tx - cx), focal = width / 2 / std::tan(0.6f), horizon = heightPixels * 0.82f;
	// A late-afternoon sun from the side, so ridges throw shadows.
	const float sunX = std::cos(yaw + 1.9f) * 0.88f, sunY = 0.47f, sunZ = std::sin(yaw + 1.9f) * 0.88f;

	std::vector<uint8_t> image((size_t)width * heightPixels * 3);
	auto put = [&](int x, int y, const float* c)
	{
		for (int k = 0; k < 3; k++)
			image[((size_t)y * width + x) * 3 + k] = (uint8_t)(std::pow(std::clamp(c[k], 0.0f, 1.0f), 1.0f / 2.2f) * 255.0f);
	};
	const float zenith[3] = { 0.10f, 0.22f, 0.48f }, air[3] = { 0.44f, 0.55f, 0.70f };
	for (int x = 0; x < width; x++)
	{
		const float side = (x - width / 2) / focal;
		for (int y = 0; y < heightPixels; y++)
		{
			const float up = std::max((horizon - y) / focal, 0.0f);
			const float t = std::sqrt(std::clamp(up, 0.0f, 1.0f));
			float cloud = smooth(0.0f, 0.55f, soft.GetNoise(side / (up + 0.25f) * 330.0f + 900.0f, 1.0f / (up + 0.25f) * 900.0f)) * smooth(0.05f, 0.3f, up);
			float c[3];
			for (int k = 0; k < 3; k++)
				c[k] = (air[k] + (zenith[k] - air[k]) * t) * (1 - cloud * 0.8f) + 0.85f * cloud * 0.8f;
			put(x, y, c);
		}
		int drawn = heightPixels;
		for (float d = 6.0f; d < map.Size * 1.4f && drawn > 0; d += std::max(1.5f, d * 0.0022f))
		{
			const float px = cx + (std::cos(yaw) - std::sin(yaw) * side) * d, pz = cz + (std::sin(yaw) + std::cos(yaw) * side) * d;
			if (px < 0 || pz < 0 || px > map.Size || pz > map.Size)
				break;
			float h = ground(px, pz);
			const float water = sample(map.Water, px, pz);
			const bool wet = water - sample(map.Heights, px, pz) > 0.5f;
			float dx, dz;
			const float slope = slopeAt(px, pz, dx, dz);
			const float trees = wet ? 0.0f : forest(px, pz, h, slope);
			// Each tree is a little cone on a jittered 9 m grid.
			float crown = 0.0f;
			if (trees > 0.05f)
			{
				const int gx = (int)(px / 9.0f), gz = (int)(pz / 9.0f);
				const uint32_t r = ((uint32_t)gx * 73856093u) ^ ((uint32_t)gz * 19349663u);
				const float ox = px - (gx + 0.3f + (r % 97) / 242.0f) * 9.0f, oz = pz - (gz + 0.3f + (r / 97 % 97) / 242.0f) * 9.0f;
				if ((r >> 20) % 100 < trees * 100)
					crown = std::max(0.0f, 1.0f - std::sqrt(ox * ox + oz * oz) / 4.0f) * (9.0f + (r >> 8) % 11);
			}
			const float surface = wet ? water : h + crown;
			const int y = std::max(0, (int)(horizon - (surface - eye) / d * focal));
			if (y >= drawn)
				continue;

			float lit = 1.0f; // soft shadow: how closely the ray to the sun grazes the ground
			for (float s = 25.0f; s < 5000.0f && lit > 0.0f; s += 12.0f + s * 0.06f)
			{
				const float qx = px + sunX * s, qz = pz + sunZ * s, qy = surface + 3.0f + sunY * s;
				if (qy > highest || qx < 0 || qz < 0 || qx > map.Size || qz > map.Size)
					break;
				lit = std::min(lit, (qy - sample(map.Heights, qx, qz)) / (s * 0.04f));
			}
			lit = std::clamp(lit, 0.0f, 1.0f);

			const float e = 6.0f;
			const float nx = -(ground(px + e, pz) - ground(px - e, pz)) / (2 * e), nz = -(ground(px, pz + e) - ground(px, pz - e)) / (2 * e);
			const float length = std::sqrt(nx * nx + nz * nz + 1);
			const float facing = std::max(0.0f, (nx * sunX + sunY + nz * sunZ) / length);

			float c[3];
			auto set = [&](float r, float g, float b) { c[0] = r, c[1] = g, c[2] = b; };
			auto mix = [&](float r, float g, float b, float t) { t = std::clamp(t, 0.0f, 1.0f); c[0] += (r - c[0]) * t; c[1] += (g - c[1]) * t; c[2] += (b - c[2]) * t; };
			const float patch = soft.GetNoise(px * 3, pz * 3);
			set(0.10f, 0.15f, 0.045f);                                                     // grass
			mix(0.22f, 0.19f, 0.07f, patch * 2.0f);                                        // dry grass
			mix(0.16f, 0.14f, 0.09f, smooth(1500.0f, 1900.0f, h));                         // alpine ground
			const float band = soft.GetNoise(h * 9.0f, soft.GetNoise(px, pz) * 300.0f);    // rock strata
			const float rock = smooth(0.7f, 1.0f, slope + patch * 0.25f + smooth(1800.0f, 2300.0f, h) * 0.5f);
			const float blotch = soft.GetNoise(px * 2 + h * 3, pz * 2);
			mix(0.15f + band * 0.05f + blotch * 0.09f, 0.135f + band * 0.04f + blotch * 0.07f, 0.125f + band * 0.03f + blotch * 0.05f, rock);
			const float hollow = (sample(map.Heights, px + 24, pz) + sample(map.Heights, px - 24, pz) + sample(map.Heights, px, pz + 24) + sample(map.Heights, px, pz - 24)) / 4 - sample(map.Heights, px, pz);
			const float snow = smooth(1750.0f, 2150.0f, h + soft.GetNoise(px, pz) * 450.0f + hollow * 25.0f) * smooth(1.9f, 1.1f, slope - hollow * 0.05f + rough.GetNoise(px * 2, pz * 2) * 0.3f);
			mix(0.80f, 0.83f, 0.88f, snow);
			mix(0.018f, 0.045f, 0.022f, trees * 0.55f);                                    // forest floor
			if (crown > 0.0f)
				set(0.02f, 0.06f + patch * 0.02f, 0.028f);

			float out[3];
			const float sun[3] = { 2.3f, 2.0f, 1.6f }, sky[3] = { 0.36f, 0.48f, 0.72f };
			for (int k = 0; k < 3; k++)
				out[k] = c[k] * (sun[k] * facing * lit + sky[k] * (0.45f + 0.35f / length));
			if (wet)
			{
				const float shine = std::pow(1.0f - std::min(1.0f, (eye - water) / d * 3.0f), 3.0f);
				const float ripple = soft.GetNoise(px * 40, pz * 9) * 0.04f;
				const float deep[3] = { 0.012f, 0.05f, 0.07f };
				for (int k = 0; k < 3; k++)
					out[k] = deep[k] + (air[k] * 0.85f - deep[k]) * std::clamp(0.2f + 0.8f * shine + ripple, 0.0f, 1.0f);
			}
			const float haze = 1.0f - std::exp(-d / 17000.0f * std::exp(-surface / 3500.0f));
			for (int k = 0; k < 3; k++)
				out[k] += (air[k] - out[k]) * haze;
			for (int row = y; row < drawn; row++)
				put(x, row, out);
			drawn = y;
		}
	}
	stbi_write_png(path.c_str(), width, heightPixels, 3, image.data(), width * 3);
}

int main(int argc, char** argv)
{
	const auto a = Lux::GenerateWorldMap(7, 257, 2000.0f, 5);
	const auto b = Lux::GenerateWorldMap(7, 257, 2000.0f, 5);
	const auto c = Lux::GenerateWorldMap(8, 257, 2000.0f, 5);
	bool ok = a.Heights == b.Heights && a.Water == b.Water && a.Heights != c.Heights;
	for (size_t i = 0; i < a.Heights.size(); i++)
		ok &= std::isfinite(a.Heights[i]) && a.Water[i] >= a.Heights[i] && a.Drainage[i] >= 1.0f;
	// A lake is level: two wet neighbours share one surface height.
	for (size_t i = 0; i + 1 < a.Heights.size(); i++)
	{
		if ((i + 1) % a.Resolution && a.Water[i] > a.Heights[i] && a.Water[i + 1] > a.Heights[i + 1] && a.LakeOf[i] != Lux::WorldMap::RiverSample && a.LakeOf[i + 1] != Lux::WorldMap::RiverSample) // a river runs downhill
			ok &= a.Water[i] == a.Water[i + 1];
	}
	// A seed found on rough maps grants its wish on the full one too.
	for (int wish = 0; wish < 4; wish++)
	{
		const uint32_t seed = Lux::FindWorldSeed(100, (Lux::WorldWish)wish);
		const bool full = seed && Lux::GrantsWish(Lux::GenerateWorldMap(seed), (Lux::WorldWish)wish);
		std::printf("wish %d: seed %u, %s on the full map\n", wish, seed, full ? "true" : "NOT true");
		ok &= full;
	}
	// Ground made of measured ranges repeats exactly, and another seed is another world.
	Lux::WorldTuning real;
	real.RealLand = true;
	const auto start = std::chrono::steady_clock::now();
	const std::vector<float> first = Lux::QuiltRealLand(4217);
	std::printf("real ground: %.1f s\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
	if (first.empty())
		std::printf("no source files: run fetch_real_terrain.py\n");
	else
	{
		ok &= first == Lux::QuiltRealLand(4217) && first != Lux::QuiltRealLand(11);
		for (const float h : first)
			ok &= std::isfinite(h) && h > -100.0f && h < 6000.0f;
	}
	// A coast has a sea, and it is the biggest water.
	Lux::WorldTuning coast;
	coast.Sea = true;
	for (const uint32_t seed : { 4217u, 11u, 1234u, 8u })
	{
		const Lux::WorldMap map = Lux::GenerateWorldMap(seed, 1281, 10000.0f, 30, {}, coast);
		const float area = map.Lakes.empty() ? 0.0f : map.Lakes.front().Samples * std::pow(map.Size / float(map.Resolution - 1), 2.0f) / 1.0e6f;
		std::printf("seed %u with a sea: %.1f square km of it, %zu falls\n", seed, area, map.Falls.size());
		ok &= area > 4.0f;
	}
	std::printf("checks %s\n", ok ? "passed" : "FAILED");

	for (int arg = 2; arg < argc; arg++)
	{
		const auto start = std::chrono::steady_clock::now();
		Lux::WorldTuning shape;
		shape.RealLand = std::getenv("LUX_REALLAND") != nullptr;
		const Lux::WorldMap map = Lux::GenerateWorldMap((uint32_t)std::strtoul(argv[arg], nullptr, 10), 1281, 10000.0f, 30, {}, shape);
		// The raw ground, for realism.py to measure.
		if (FILE* file = std::fopen((std::string(argv[1]) + "/" + argv[arg] + ".r32").c_str(), "wb"))
		{
			std::fwrite(map.Heights.data(), sizeof(float), map.Heights.size(), file);
			std::fclose(file);
		}
		std::printf("seed %s: %zu rivers, %zu lakes, %zu roads\n", argv[arg], map.Rivers.size(), map.Lakes.size(), map.Roads.size());
		const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
		const auto [low, high] = std::minmax_element(map.Heights.begin(), map.Heights.end());
		std::printf("seed %s: %.1f s, %.0f to %.0f m\n", argv[arg], seconds, *low, *high);
		ok &= *high >= 2000.0f;
		// No walls: neighbours 8 m apart never differ by more than a steep cliff.
		float step = 0.0f;
		for (size_t i = 0; i + 1 < map.Heights.size(); i++)
		{
			if ((i + 1) % map.Resolution)
				step = std::max(step, std::abs(map.Heights[i] - map.Heights[i + 1]));
		}
		std::printf("seed %s: steepest step %.0f m\n", argv[arg], step);
		// Roads drive smoothly: no steep pitch, no sharp crest or dip. Measured over 20 m.
		float grade = 0.0f, kink = 0.0f;
		for (const Lux::WorldRoad& road : map.Roads)
		{
			if (road.Width <= Lux::WorldMap::TrailWidth)
				continue;
			float last = 0.0f, slope = 0.0f;
			size_t from = 0;
			bool first = true;
			for (size_t i = 1; i < road.Points.size(); i++)
			{
				last += std::hypot(road.Points[i].x - road.Points[i - 1].x, road.Points[i].z - road.Points[i - 1].z);
				if (last < 20.0f)
					continue;
				const float next = (road.Points[i].y - road.Points[from].y) / last;
				grade = std::max(grade, std::abs(next));
				if (!first)
					kink = std::max(kink, std::abs(next - slope));
				slope = next, first = false, from = i, last = 0.0f;
			}
		}
		std::printf("seed %s: roads steepest %.0f %%, sharpest change %.1f %% per 20 m\n", argv[arg], grade * 100.0f, kink * 100.0f);
		std::printf("seed %s: %zu trails, %zu rock towers\n", argv[arg], (size_t)std::count_if(map.Roads.begin(), map.Roads.end(), [](const Lux::WorldRoad& r) { return r.Width <= Lux::WorldMap::TrailWidth; }), map.Landmarks.size());
		size_t chambers = 0;
		for (const Lux::WorldCave& cave : map.Caves)
			chambers += cave.Points.size() >= 24;
		std::printf("seed %s: %zu caves, %zu with a chamber\n", argv[arg], map.Caves.size(), chambers);
		ok &= grade <= 0.15f && kink <= 0.12f;
		Draw(map, std::string(argv[1]) + "/world-" + argv[arg] + ".png");
		DrawView(map, std::string(argv[1]) + "/view-" + argv[arg] + ".png");
	}
	return ok ? 0 : 1;
}

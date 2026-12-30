// Draws top-down pictures of generated worlds and checks that a seed repeats.
#include "Lux/Terrain/WorldMap.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <GLFW/deps/stb_image_write.h>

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

// What a person 1.8 m tall sees, looking at the highest summit from about 4 km away.
static void DrawView(const Lux::WorldMap& map, const std::string& path)
{
	const int n = (int)map.Resolution, width = 1600, heightPixels = 1000;
	const float spacing = map.Size / float(n - 1);
	const size_t top = std::max_element(map.Heights.begin(), map.Heights.end()) - map.Heights.begin();
	const float tx = (top % n) * spacing, tz = (top / n) * spacing;

	auto sample = [&](const std::vector<float>& values, float x, float z)
	{
		const float fx = std::clamp(x / spacing, 0.0f, float(n - 2)), fz = std::clamp(z / spacing, 0.0f, float(n - 2));
		const int ix = (int)fx, iz = (int)fz;
		const float u = fx - ix, v = fz - iz;
		const size_t i = (size_t)iz * n + ix;
		return (values[i] * (1 - u) + values[i + 1] * u) * (1 - v) + (values[i + n] * (1 - u) + values[i + n + 1] * u) * v;
	};

	// A dry spot on a circle around the summit with the most open view of it: the one where the ground
	// in the first 2 km rises least.
	float cx = tx, cz = tz, best = 1e9f;
	for (int a = 0; a < 360; a++)
	{
		const float x = tx + std::cos(a * 0.0174533f) * 5500.0f, z = tz + std::sin(a * 0.0174533f) * 5500.0f;
		if (x < 100 || z < 100 || x > map.Size - 100 || z > map.Size - 100)
			continue;
		const float h = sample(map.Heights, x, z);
		if (sample(map.Water, x, z) - h > 0.5f)
			continue;
		float blocked = -1e9f;
		for (float d = 100.0f; d < 2000.0f; d += 100.0f)
			blocked = std::max(blocked, (sample(map.Heights, x + (tx - x) * d / 5500.0f, z + (tz - z) * d / 5500.0f) - h - 30.0f) / d);
		blocked += std::max(0.0f, h - 700.0f) * 0.01f; // stand in a valley, not on the next mountain
		if (blocked < best)
			best = blocked, cx = x, cz = z;
	}
	const float eye = sample(map.Water, cx, cz) + 30.0f; // a small rise, so nearby ground does not fill the view
	const float yaw = std::atan2(tz - cz, tx - cx), focal = width / 2 / std::tan(0.6f);
	const float horizon = heightPixels * 0.86f;

	std::vector<uint8_t> image((size_t)width * heightPixels * 3);
	auto put = [&](int x, int y, float r, float g, float b)
	{
		uint8_t* p = &image[((size_t)y * width + x) * 3];
		p[0] = (uint8_t)std::clamp(r, 0.0f, 255.0f), p[1] = (uint8_t)std::clamp(g, 0.0f, 255.0f), p[2] = (uint8_t)std::clamp(b, 0.0f, 255.0f);
	};
	for (int x = 0; x < width; x++)
	{
		const float side = (x - width / 2) / focal;
		for (int y = 0; y < heightPixels; y++)
		{
			const float t = y / float(heightPixels);
			put(x, y, 96 + 100 * t, 140 + 80 * t, 200 + 35 * t);
		}
		int drawn = heightPixels; // front to back: each step only fills what is above the nearer ground
		for (float d = 8.0f; d < map.Size * 1.4f && drawn > 0; d += std::max(2.0f, d * 0.004f))
		{
			const float px = cx + (std::cos(yaw) - std::sin(yaw) * side) * d, pz = cz + (std::sin(yaw) + std::cos(yaw) * side) * d;
			if (px < 0 || pz < 0 || px > map.Size || pz > map.Size)
				break;
			const float ground = sample(map.Heights, px, pz), surface = sample(map.Water, px, pz);
			const int y = std::max(0, (int)(horizon - (surface - eye) / d * focal));
			if (y >= drawn)
				continue;
			const float dx = (sample(map.Heights, px + spacing, pz) - sample(map.Heights, px - spacing, pz)) / (2 * spacing);
			const float dz = (sample(map.Heights, px, pz + spacing) - sample(map.Heights, px, pz - spacing)) / (2 * spacing);
			const float slope = std::sqrt(dx * dx + dz * dz);
			const float light = std::clamp((dx * 0.55f + dz * 0.55f + 0.62f) / std::sqrt(1 + slope * slope), 0.0f, 1.0f) * 0.8f + 0.35f;
			float c[3] = { 100, 130, 66 };
			auto mix = [&](float r, float g, float b, float t) { t = std::clamp(t, 0.0f, 1.0f); c[0] += (r - c[0]) * t; c[1] += (g - c[1]) * t; c[2] += (b - c[2]) * t; };
			mix(46, 76, 48, (ground - 380) / 200 * (1 - (ground - 1700) / 300));
			mix(132, 128, 92, (ground - 1600) / 300);
			mix(128, 118, 108, (slope - 0.75f) / 0.3f);
			mix(244, 247, 252, std::clamp((ground - 2100) / 250, 0.0f, 1.0f) * std::clamp((1.9f - slope) / 0.6f, 0.0f, 1.0f));
			float shade = light;
			if (surface - ground > 0.5f)
				mix(52, 108, 150, 1.0f), shade = 1.0f;
			const float haze = 1.0f - std::exp(-d / 14000.0f);
			for (int row = y; row < drawn; row++)
				put(x, row, c[0] * shade * (1 - haze) + 170 * haze, c[1] * shade * (1 - haze) + 195 * haze, c[2] * shade * (1 - haze) + 225 * haze);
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
		if ((i + 1) % a.Resolution && a.Water[i] > a.Heights[i] && a.Water[i + 1] > a.Heights[i + 1])
			ok &= a.Water[i] == a.Water[i + 1];
	}
	std::printf("checks %s\n", ok ? "passed" : "FAILED");

	for (int arg = 2; arg < argc; arg++)
	{
		const auto start = std::chrono::steady_clock::now();
		const Lux::WorldMap map = Lux::GenerateWorldMap((uint32_t)std::strtoul(argv[arg], nullptr, 10));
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
		Draw(map, std::string(argv[1]) + "/world-" + argv[arg] + ".png");
		DrawView(map, std::string(argv[1]) + "/view-" + argv[arg] + ".png");
	}
	return ok ? 0 : 1;
}

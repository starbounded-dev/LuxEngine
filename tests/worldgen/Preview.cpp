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
			mix(52, 88, 52, (h - 250) / 150 * (1 - (h - 850) / 200));        // forest belt
			mix(132, 128, 92, (h - 800) / 250);                             // alpine grass
			mix(128, 118, 108, (slope - 0.55f) / 0.25f);                    // rock
			mix(240, 244, 248, std::clamp((h - 760) / 80, 0.0f, 1.0f) * std::clamp(1 - (slope - 0.8f) * 2, 0.0f, 1.0f));  // snow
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
		Draw(map, std::string(argv[1]) + "/world-" + argv[arg] + ".png");
	}
	return ok ? 0 : 1;
}

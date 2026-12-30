// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include <cstdint>
#include <vector>

namespace Lux {

	// One of the biggest lakes: its bounding box in metres from the map's corner, and its surface height.
	struct WorldLake
	{
		float MinX = 0.0f, MinZ = 0.0f, MaxX = 0.0f, MaxZ = 0.0f, Level = 0.0f;
		uint32_t Samples = 0;
	};

	// The coarse map of a whole generated world. Row-major, Resolution samples per side.
	struct WorldMap
	{
		uint32_t Resolution = 0;
		uint32_t Seed = 0;
		float Size = 0.0f;                // metres per side
		std::vector<float> Heights;       // ground, metres
		std::vector<float> Water;         // water surface: equals the ground where it is dry, higher in lakes
		std::vector<float> Drainage;      // samples whose water passes through this one, itself included
		std::vector<WorldLake> Lakes;     // the largest first, at most MaxLakes
		std::vector<uint8_t> LakeOf;      // 1 + index into Lakes, 0 elsewhere

		static constexpr uint32_t MaxLakes = 8; // the renderer's limit of water bodies
	};

	// The same arguments give the same map on the same build. Resolution is at least 3.
	WorldMap GenerateWorldMap(uint32_t seed, uint32_t resolution = 1281, float size = 10000.0f, uint32_t erosionSteps = 30);

}

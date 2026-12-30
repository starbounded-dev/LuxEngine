// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include <cstdint>
#include <vector>

namespace Lux {

	// The coarse map of a whole generated world. Row-major, Resolution samples per side.
	struct WorldMap
	{
		uint32_t Resolution = 0;
		float Size = 0.0f;                // metres per side
		std::vector<float> Heights;       // ground, metres
		std::vector<float> Water;         // water surface: equals the ground where it is dry, higher in lakes
		std::vector<float> Drainage;      // samples whose water passes through this one, itself included
	};

	// The same arguments give the same map on the same build. Resolution is at least 3.
	WorldMap GenerateWorldMap(uint32_t seed, uint32_t resolution = 1281, float size = 10000.0f, uint32_t erosionSteps = 30);

}

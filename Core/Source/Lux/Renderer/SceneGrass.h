// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Core/Ref.h"
#include "Lux/Renderer/GrassType.h"
#include "Lux/Terrain/Terrain.h"

#include <glm/glm.hpp>

namespace Lux {

	// A terrain that grows blade grass this frame (GrassRenderer).
	struct SceneGrassField
	{
		Ref<Terrain> Terrain;
		glm::mat4 Transform{ 1.0f };
		std::array<GrassTypeData, 4> Types; // one a painted layer; Surface.w 0 where nothing grows
	};

}

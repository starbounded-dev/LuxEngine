// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Asset/Asset.h"

#include <glm/glm.hpp>

namespace Lux {

	// One kind of grass, in the layout of GrassCommon.glslh's GrassType. The defaults are the built-in meadow.
	// Lengths are in metres, angles in radians, colours linear.
	struct GrassTypeData
	{
		glm::vec4 Size{ 0.55f, 0.2f, 0.028f, 0.15f };   // height, height randomness, width, side curve
		glm::vec4 Lean{ 0.25f, 0.85f, 0.08f, 0.3f };    // tilt min and max, bend min and max
		glm::vec4 Clump{ 0.7f, 0.22f, 1.0f, 0.8f };      // size, pull to the point, shared facing, facing outward
		glm::vec4 Shape{ 0.3f, 0.7f, 1.0f, 0.0f };      // clump height randomness, own facing, vertex bias, unused
		glm::vec4 RootColor{ 0.018f, 0.045f, 0.008f, 0.55f }; // a roughness
		glm::vec4 TipColor{ 0.21f, 0.33f, 0.05f, 0.5f };      // a translucency
		glm::vec4 ClumpColor{ 0.24f, 0.26f, 0.06f, 0.5f };    // the tip of some clumps; a vein strength
		glm::vec4 Surface{ 0.3f, 0.3f, 0.0f, 1.0f };          // specular, occlusion at the root, unused, grows (0 or 1)
	};

	// A .lgrass asset.
	class GrassType : public Asset
	{
	public:
		static AssetType GetStaticType() { return AssetType::GrassType; }
		AssetType GetAssetType() const override { return GetStaticType(); }

		GrassTypeData Data;
		AssetHandle BladeDetail = 0; // linear vein brightness (R) and roughness offset (G)
		AssetHandle Mesh = 0; // a mesh scattered over the layer (flowers, plumes), Data.Shape.w a square metre
	};

}

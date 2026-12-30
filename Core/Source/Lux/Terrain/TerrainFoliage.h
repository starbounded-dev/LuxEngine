// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

// Foliage pictures painted in code, so generated worlds look leafy without any downloaded asset, and the
// flat pictures of whole trees that stand in for them far away.
#pragma once

#include "Lux/Renderer/Mesh.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <vector>

namespace Lux {

	// 8-bit RGBA, sRGB colours, row 0 at v = 0.
	struct FoliageImage
	{
		uint32_t Width = 0, Height = 0;
		std::vector<uint32_t> Pixels;
	};

	// A spruce branch seen from above: the trunk end at u = 0.
	FoliageImage PaintSpruceBranch(uint32_t seed);
	// A spray of broad leaves on a square.
	FoliageImage PaintLeafSpray(uint32_t seed);

	// Draws a mesh seen from +Z into a tile of `atlas`: x in [-halfWidth, halfWidth], y in [0, height].
	// `texture` may be null for a plain colour. The nearest surface wins.
	void DrawImpostor(FoliageImage& atlas, std::vector<float>& depth, uint32_t tileX, uint32_t tileWidth, float halfWidth, float height,
		const std::vector<Vertex>& vertices, const std::vector<Index>& indices, const FoliageImage* texture, const glm::vec3& colour);
	// Gives see-through pixels a leaf colour, so shrinking the image does not rim the leaves with black.
	void BleedColour(FoliageImage& image, const glm::vec3& colour);

}

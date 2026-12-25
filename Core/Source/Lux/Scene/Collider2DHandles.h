// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Scene/Entity.h"

#include <glm/glm.hpp>

#include <vector>

// The draggable points of an entity's 2D colliders, for the Scene View. Positions are in body space (the
// entity's translation and Z rotation removed), built the way PhysicsScene2D builds the shapes: geometry
// scaled by the entity's absolute X/Y scale, offsets unscaled.
namespace Lux::Collider2DHandles
{
	enum class Shape { Box, Circle, Capsule, Polygon, Edge };
	enum class Kind { Center, Left, Right, Bottom, Top, Radius, Height, Point, Midpoint };

	struct Handle
	{
		Shape Collider = Shape::Box;
		Kind Type = Kind::Center;
		int32_t Index = 0; // the point, or the point a midpoint follows
		glm::vec2 Position{ 0.0f };
	};

	std::vector<Handle> Get(Entity entity);

	// Moves a handle to `point`. A Midpoint inserts a point there and `handle` becomes that Point, so a drag
	// keeps moving it. Returns whether the collider changed.
	bool Drag(Entity entity, Handle& handle, glm::vec2 point);

	// Removes a polygon point (keeping at least 3) or an edge point (at least 2).
	bool Remove(Entity entity, const Handle& handle);
}

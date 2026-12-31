#pragma once

#include "Lux/Terrain/Terrain.h"

#include <glm/glm.hpp>

#include <algorithm>

namespace Lux {

	// Whether the ground rises between `eye` and `point` (both in the terrain's local space), so a hill hides it.
	// The last 2 m before the point are not tested: that is the ground the point stands on.
	inline bool TerrainHides(const Terrain& terrain, const glm::vec3& eye, const glm::vec3& point)
	{
		const glm::vec3 ray = point - eye;
		const float length = glm::length(glm::vec2(ray.x, ray.z));
		const float step = std::max(2.0f * terrain.GetSpacing(), 0.5f);
		for (float along = step; along < length - 2.0f; along += step)
		{
			const glm::vec3 sample = eye + ray * (along / length);
			float ground;
			if (terrain.GetHeight(sample.x, sample.z, ground) && ground > sample.y + 0.2f)
				return true;
		}
		return false;
	}

}

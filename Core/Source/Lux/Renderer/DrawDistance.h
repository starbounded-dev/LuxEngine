#pragma once

#include <glm/glm.hpp>

#include <algorithm>

namespace Lux {

	// Whether something with these world bounds is near enough to draw. The distance is to the bounding
	// sphere's surface, as for LOD selection; 0 or less is unlimited. Mirrored by IsWithinDrawDistance in
	// Include/GLSL/MeshLOD.glslh (edit both together).
	inline bool IsWithinDrawDistance(const glm::vec3& center, float radius, const glm::vec3& camera, float maxDistance)
	{
		return maxDistance <= 0.0f || std::max(glm::distance(camera, center) - radius, 0.0f) <= maxDistance;
	}

	// 1 up close, falling to 0 at maxDistance over its last fifth, so lights and decals do not pop.
	inline float DrawDistanceFade(const glm::vec3& center, float radius, const glm::vec3& camera, float maxDistance)
	{
		if (maxDistance <= 0.0f)
			return 1.0f;
		const float distance = std::max(glm::distance(camera, center) - radius, 0.0f);
		return std::clamp((maxDistance - distance) / (maxDistance * 0.2f), 0.0f, 1.0f);
	}

}

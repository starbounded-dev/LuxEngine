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

}

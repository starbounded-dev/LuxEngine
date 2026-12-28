// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

// std430 mirrors of the structs in Include/GLSL/CloudDensity.glslh, and the packing from the packet.

#pragma once

#include "CloudTypes.h"

#include <glm/gtc/matrix_inverse.hpp>

#include <algorithm>

namespace Lux {

	struct GPUCloud
	{
		glm::mat4 WorldToLocal;
		glm::vec4 ExtentsSoftness;
		glm::vec4 ScatteringAnisotropy;   // rgb: sigma_s per unit density, 1/m
		glm::vec4 AbsorptionErosion;      // rgb: sigma_a per unit density, 1/m
		glm::vec4 EmissionNoiseScale;
		glm::vec4 WindOffsetShadowScale;  // xyz: local metres
		glm::uvec4 Range;                 // first ellipsoid, count, light-volume slot, density source (0 ellipsoids)
	};
	static_assert(sizeof(GPUCloud) == 160);

	struct GPUCloudEllipsoid
	{
		glm::vec4 Center;
		glm::vec4 InvRadii;
	};

	// The cloud buffer starts with a uvec4 whose x is the number of GPUCloud entries that follow.
	inline constexpr uint32_t CloudBufferHeaderSize = sizeof(glm::uvec4);

	// Appends `cloud`'s ellipsoids to `ellipsoids` and returns its entry.
	inline GPUCloud PackCloud(const SceneRendererCloud& cloud, float windTime, uint32_t slot, std::vector<GPUCloudEllipsoid>& ellipsoids)
	{
		const VolumeMaterial& material = cloud.Material;
		const float density = std::max(material.DensityScale, 0.0f);

		GPUCloud result;
		result.WorldToLocal = glm::inverse(cloud.Transform);
		result.ExtentsSoftness = { cloud.Extents, std::clamp(cloud.Softness, 0.01f, 1.0f) };
		result.ScatteringAnisotropy = { glm::max(material.ScatteringColor * material.ScatteringStrength * density, glm::vec3(0.0f)),
			std::clamp(material.Anisotropy, -0.95f, 0.95f) };
		result.AbsorptionErosion = { glm::max(material.AbsorptionColor * material.AbsorptionStrength * density, glm::vec3(0.0f)),
			std::clamp(cloud.Erosion, 0.0f, 1.0f) };
		result.EmissionNoiseScale = { material.Emission, std::max(cloud.NoiseScale, 1.0f) };
		// The noise moves with the wind, so the lookup moves against it.
		const glm::vec3 wind = glm::mat3(result.WorldToLocal) * cloud.Wind;
		result.WindOffsetShadowScale = { -wind * windTime, std::max(cloud.ShadowDensityScale, 0.0f) };

		const uint32_t first = static_cast<uint32_t>(ellipsoids.size());
		uint32_t count = 0;
		if (cloud.Ellipsoids)
		{
			count = static_cast<uint32_t>(std::min<size_t>(cloud.Ellipsoids->size(), MaxCloudEllipsoids));
			for (uint32_t i = 0; i < count; i++)
			{
				const CloudEllipsoid& ellipsoid = (*cloud.Ellipsoids)[i];
				ellipsoids.push_back({ { ellipsoid.Center, 0.0f }, { 1.0f / glm::max(ellipsoid.Radii, glm::vec3(0.01f)), 0.0f } });
			}
		}
		result.Range = { first, count, slot, 0u };
		return result;
	}

}

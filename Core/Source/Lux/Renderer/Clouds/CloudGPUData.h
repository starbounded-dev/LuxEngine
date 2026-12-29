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

	// Mirrors CloudLayerData in Include/GLSL/CloudLayer.glslh.
	struct GPUCloudLayer
	{
		glm::vec4 Shape;                // base altitude, thickness, coverage minimum, coverage maximum
		glm::vec4 Noise;                // metres per shape tile, per detail tile, erosion, cloud type
		glm::vec4 WindOffsetStretch;    // xyz: metres, w: stretch along the wind
		glm::vec4 StreakAxis;           // xy: wind direction in the ground plane
		glm::vec4 ScatteringAnisotropy; // 1/m at density 1
		glm::vec4 AbsorptionShadow;     // w: shadow density scale
	};

	struct GPUCloudLayers
	{
		glm::uvec4 Count{ 0u };
		glm::vec4 Weather{ 20000.0f, 0.0f, 0.0f, 0.0f };
		glm::vec4 View{ 0.0f, 0.0f, 60000.0f, 20000.0f }; // camera x and z, draw distance, detail distance (metres)
		GPUCloudLayer Layers[3]{};
	};
	static_assert(sizeof(GPUCloudLayers) == 336);

	// Only enabled layers are packed, lowest first: the march composites them in that order.
	inline GPUCloudLayers PackCloudLayers(const CloudLayerSettings& settings, float windTime)
	{
		GPUCloudLayers result;
		if (!settings.Enabled)
			return result;
		result.Weather = { std::max(settings.WeatherScale, 100.0f), static_cast<float>(settings.Seed % 1024u) * 0.6180339f, 0.0f, 0.0f };

		std::array<const CloudLayer*, 3> order = { &settings.Layers[0], &settings.Layers[1], &settings.Layers[2] };
		std::sort(order.begin(), order.end(), [](const CloudLayer* a, const CloudLayer* b) { return a->BaseAltitude < b->BaseAltitude; });
		for (const CloudLayer* source : order)
		{
			const CloudLayer& layer = *source;
			if (!layer.Enabled)
				continue;
			const VolumeMaterial& material = layer.Material;
			const float density = std::max(material.DensityScale, 0.0f);
			const glm::vec2 wind(layer.Wind.x, layer.Wind.z);
			const float speed = glm::length(wind);

			GPUCloudLayer& packed = result.Layers[result.Count.x++];
			packed.Shape = { layer.BaseAltitude, std::max(layer.Thickness, 10.0f), std::clamp(layer.CoverageMin, 0.0f, 1.0f), std::clamp(layer.CoverageMax, 0.0f, 1.0f) };
			packed.Noise = { std::max(layer.NoiseScale, 10.0f), std::max(layer.DetailScale, 1.0f), std::clamp(layer.Erosion, 0.0f, 1.0f), std::clamp(layer.CloudType, 0.0f, 1.0f) };
			// The noise moves with the wind, so the lookup moves against it.
			packed.WindOffsetStretch = { -layer.Wind * windTime, std::max(layer.Stretch, 1.0f) };
			packed.StreakAxis = { speed > 0.001f ? wind / speed : glm::vec2(1.0f, 0.0f), 0.0f, 0.0f };
			packed.ScatteringAnisotropy = { glm::max(material.ScatteringColor * material.ScatteringStrength * density, glm::vec3(0.0f)),
				std::clamp(material.Anisotropy, -0.95f, 0.95f) };
			packed.AbsorptionShadow = { glm::max(material.AbsorptionColor * material.AbsorptionStrength * density, glm::vec3(0.0f)),
				std::max(settings.ShadowDensityScale, 0.0f) };
		}
		return result;
	}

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

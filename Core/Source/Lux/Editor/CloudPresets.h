// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Scene/Components.h"

namespace Lux {

	// The inspector's starting points for a placed cloud. Lengths are metres, strengths 1/m.
	enum class CloudPreset
	{
		FairWeather = 0, // the component's defaults
		Towering,
		Stratocumulus,
		Wisp,
		Storm
	};

	inline VolumetricCloudComponent MakeCloudPreset(CloudPreset preset)
	{
		VolumetricCloudComponent cloud;
		const auto set = [&cloud](uint32_t ellipsoids, const glm::vec3& extents, float softness, float erosion, float noise, float scattering)
		{
			cloud.Shape.EllipsoidCount = ellipsoids;
			cloud.Shape.Extents = extents;
			cloud.Softness = softness;
			cloud.Erosion = erosion;
			cloud.NoiseScale = noise;
			cloud.Material.ScatteringStrength = scattering;
		};
		switch (preset)
		{
			case CloudPreset::FairWeather:   break;
			case CloudPreset::Towering:      set(64, { 150.0f, 220.0f, 150.0f }, 0.3f, 0.35f, 120.0f, 0.08f); break;
			case CloudPreset::Stratocumulus: set(64, { 250.0f, 35.0f, 250.0f }, 0.5f, 0.5f, 150.0f, 0.04f); break;
			case CloudPreset::Wisp:          set(18, { 80.0f, 25.0f, 80.0f }, 0.8f, 0.7f, 60.0f, 0.015f); break;
			case CloudPreset::Storm:
				set(64, { 250.0f, 180.0f, 250.0f }, 0.3f, 0.3f, 180.0f, 0.08f);
				cloud.Material.AbsorptionStrength = 0.02f;
				break;
		}
		return cloud;
	}

}

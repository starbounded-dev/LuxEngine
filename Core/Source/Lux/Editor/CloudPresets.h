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

	enum class CloudLayerPreset
	{
		Clear = 0, // off
		FairWeather,
		Overcast,
		Storm
	};

	inline CloudLayerSettings MakeCloudLayerPreset(CloudLayerPreset preset)
	{
		CloudLayerSettings sky;
		sky.Enabled = preset != CloudLayerPreset::Clear;
		CloudLayer& low = sky.Layers[0];
		CloudLayer& middle = sky.Layers[1];
		CloudLayer& high = sky.Layers[2];
		const auto cover = [](CloudLayer& layer, float minimum, float maximum)
		{
			layer.Enabled = true;
			layer.CoverageMin = minimum;
			layer.CoverageMax = maximum;
		};
		switch (preset)
		{
			case CloudLayerPreset::Clear: break;
			case CloudLayerPreset::FairWeather:
				cover(high, 0.1f, 0.4f); // thin cirrus over the cumulus
				break;
			case CloudLayerPreset::Overcast:
				cover(low, 0.8f, 1.0f);
				low.CloudType = 0.2f;
				cover(middle, 0.6f, 0.9f);
				break;
			case CloudLayerPreset::Storm:
				cover(low, 0.7f, 1.0f);
				low.CloudType = 1.0f;
				low.Thickness = 6000.0f;
				low.Material.AbsorptionStrength = 0.02f;
				cover(middle, 0.7f, 0.9f);
				middle.BaseAltitude = 8000.0f; // above the tall low clouds
				cover(high, 0.4f, 0.8f);
				high.BaseAltitude = 10000.0f;
				break;
		}
		return sky;
	}

}

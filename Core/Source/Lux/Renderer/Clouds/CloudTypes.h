// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace Lux {

	inline constexpr uint32_t MaxClouds = 16;
	inline constexpr uint32_t MaxCloudEllipsoids = 64; // per cloud

	// How a participating medium treats light. Physical values only: both renderers read it, and fog,
	// smoke and fire can use it later. Coefficients are per metre at a sampled density of 1.
	struct VolumeMaterial
	{
		float DensityScale = 1.0f; // multiplies the sampled density
		glm::vec3 ScatteringColor{ 1.0f };
		float ScatteringStrength = 0.06f; // 1/m
		glm::vec3 AbsorptionColor{ 1.0f };
		float AbsorptionStrength = 0.0f; // 1/m
		float Anisotropy = 0.6f; // Henyey-Greenstein g: -1 backward, 0 even, +1 forward
		glm::vec3 Emission{ 0.0f }; // emitted radiance per metre; zero for clouds

		bool operator==(const VolumeMaterial&) const = default;
	};

	// An axis-aligned ellipsoid in a cloud's local space, in metres.
	struct CloudEllipsoid
	{
		glm::vec3 Center{ 0.0f };
		glm::vec3 Radii{ 1.0f };
	};

	struct CloudShapeParams
	{
		uint32_t Seed = 1;
		uint32_t EllipsoidCount = 35; // before pruning, at most MaxCloudEllipsoids
		glm::vec3 Extents{ 120.0f, 60.0f, 120.0f }; // half size of the bounds; every ellipsoid stays inside
		bool DropCoreEllipsoids = false;

		bool operator==(const CloudShapeParams&) const = default;
	};

	// The same parameters give the same cloud. Implemented in CloudShape.cpp.
	std::vector<CloudEllipsoid> GenerateCloudShape(const CloudShapeParams& params);

	// One sheet of the sky clouds.
	struct CloudLayer
	{
		bool Enabled = false;
		float BaseAltitude = 1500.0f; // metres
		float Thickness = 2000.0f;    // metres
		float CoverageMin = 0.25f;    // 0..1
		float CoverageMax = 0.6f;     // 0..1
		float CloudType = 0.7f;       // 0 flat .. 1 tall
		float NoiseScale = 4000.0f;   // metres per noise tile
		float DetailScale = 600.0f;   // metres per detail noise tile
		float Erosion = 0.35f;        // billow detail
		float Stretch = 1.0f;         // 1 none; above 1 streaks along the wind
		glm::vec3 Wind{ 10.0f, 0.0f, 0.0f }; // world m/s
		VolumeMaterial Material{ .ScatteringStrength = 0.05f, .Anisotropy = 0.6f };

		bool operator==(const CloudLayer&) const = default;
	};

	// The sky clouds around the whole scene: 0 low, 1 middle, 2 high.
	struct CloudLayerSettings
	{
		bool Enabled = false;
		std::array<CloudLayer, 3> Layers{ {
			{ true, 1500.0f, 2000.0f, 0.25f, 0.6f, 0.7f, 4000.0f, 600.0f, 0.35f, 1.0f, { 10.0f, 0.0f, 0.0f }, { .ScatteringStrength = 0.05f, .Anisotropy = 0.6f } },
			{ false, 4000.0f, 600.0f, 0.2f, 0.5f, 0.3f, 1800.0f, 300.0f, 0.45f, 1.0f, { 18.0f, 0.0f, 0.0f }, { .ScatteringStrength = 0.02f, .Anisotropy = 0.6f } },
			{ false, 8000.0f, 400.0f, 0.2f, 0.6f, 0.0f, 9000.0f, 2000.0f, 0.6f, 5.0f, { 30.0f, 0.0f, 0.0f }, { .ScatteringStrength = 0.004f, .Anisotropy = 0.7f } },
		} };
		float WeatherScale = 20000.0f;   // metres per weather tile
		uint32_t Seed = 1;
		float ShadowDensityScale = 1.0f; // raster only; 1 matches the path tracer

		bool operator==(const CloudLayerSettings&) const = default;
	};

	// One cloud as the main thread captures it into FrameRenderPacket.
	struct SceneRendererCloud
	{
		glm::mat4 Transform{ 1.0f }; // cloud local (metres) to world
		glm::vec3 Extents{ 120.0f, 60.0f, 120.0f };
		std::shared_ptr<const std::vector<CloudEllipsoid>> Ellipsoids; // shared, rebuilt only when CloudShapeParams change
		float Softness = 0.35f; // fraction of each ellipsoid's radius that fades out
		float Erosion = 0.4f;   // how much noise eats into the shape, 0..1
		float NoiseScale = 120.0f; // metres covered by one tile of the noise volume
		glm::vec3 Wind{ 0.0f }; // world m/s; the renderer picks the time, so the path tracer can freeze it
		VolumeMaterial Material;
		float ShadowDensityScale = 1.0f; // raster only; 1 matches the path tracer
		uint64_t EntityID = 0;
	};

	enum class CloudDebugView : uint32_t
	{
		Off = 0,
		Density,
		Transmittance,
		StepCount,
		MeanHitDistance,
		LightVolumeSlice,
		NoiseSlice,
		UpsampleWeights
	};

	// Renderer-wide cloud settings. The Atmosphere quality category drives the first block.
	struct CloudRenderSettings
	{
		uint32_t MaxSteps = 64;
		uint32_t Octaves = 3;              // raster multiple scattering, 1..4
		uint32_t LightVolumeSize = 20;     // voxels per side
		uint32_t PathTraceMaxScatters = 64; // cloud scatter events per path

		float MinStep = 2.0f;           // metres
		float MaxStep = 40.0f;          // metres
		float FarStepScale = 0.002f;    // extra step length per metre of distance
		float DenoiseStrength = 1.0f;
		// Raster multiple-scattering factors (contribution <= extinction keeps energy).
		float OctaveContribution = 0.5f;
		float OctaveExtinction = 0.5f;
		float OctaveAnisotropy = 0.5f;
		bool PathTraceWind = false; // wind restarts the accumulation every frame, so it is frozen by default

		CloudDebugView DebugView = CloudDebugView::Off;
		float DebugSlice = 0.5f; // 0..1, for the slice views
	};

}

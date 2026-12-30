// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <map>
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

	// Growing a placed cloud with the fluid simulation (CloudFluidSim), starting from its ellipsoids.
	struct CloudFluidParams
	{
		bool Enabled = false;
		float Growth = 0.5f;     // 0..1: how long it grows, 20 to 100 simulated seconds
		float Turbulence = 0.5f; // 0..1: strength of the small whirls

		bool operator==(const CloudFluidParams&) const = default;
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
		CloudFluidParams Fluid;
		uint32_t Seed = 1; // the shape's seed, for the simulation's noise
	};

	// One altitude band of the environment clouds.
	struct CloudLayer
	{
		bool Enabled = false;
		float BaseAltitude = 1500.0f; // metres
		float Thickness = 2000.0f;
		float CoverageMin = 0.25f;    // share of the sky covered, varied by the weather
		float CoverageMax = 0.6f;
		float CloudType = 0.7f;       // 0 flat stratus .. 1 tall cumulus
		float NoiseScale = 4000.0f;   // metres per tile of the shape noise
		float DetailScale = 600.0f;
		float Erosion = 0.35f;        // how much the detail noise carves the shape
		float Stretch = 1.0f;         // above 1 streaks the clouds along the wind (cirrus)
		glm::vec3 Wind{ 10.0f, 0.0f, 0.0f }; // m/s
		VolumeMaterial Material;

		bool operator==(const CloudLayer&) const = default;
	};

	inline std::array<CloudLayer, 3> DefaultCloudLayers()
	{
		std::array<CloudLayer, 3> layers;
		layers[0].Enabled = true;
		layers[0].Material.ScatteringStrength = 0.05f;

		CloudLayer& middle = layers[1]; // altocumulus
		middle.BaseAltitude = 4000.0f;
		middle.Thickness = 600.0f;
		middle.CoverageMin = 0.2f;
		middle.CoverageMax = 0.5f;
		middle.CloudType = 0.3f;
		middle.NoiseScale = 1800.0f;
		middle.DetailScale = 300.0f;
		middle.Erosion = 0.45f;
		middle.Wind = { 18.0f, 0.0f, 0.0f };
		middle.Material.ScatteringStrength = 0.02f;

		CloudLayer& high = layers[2]; // cirrus
		high.BaseAltitude = 8000.0f;
		high.Thickness = 400.0f;
		high.CoverageMin = 0.2f;
		high.CoverageMax = 0.6f;
		high.CloudType = 0.0f;
		high.NoiseScale = 9000.0f;
		high.DetailScale = 2000.0f;
		high.Erosion = 0.6f;
		high.Stretch = 5.0f;
		high.Wind = { 30.0f, 0.0f, 0.0f };
		high.Material.ScatteringStrength = 0.004f;
		high.Material.Anisotropy = 0.7f;
		return layers;
	}

	// The sky-wide clouds held by the scene's environment entity. Any field may change on any frame.
	struct CloudLayerSettings
	{
		bool Enabled = false;
		std::array<CloudLayer, 3> Layers = DefaultCloudLayers(); // low, middle, high
		float WeatherScale = 20000.0f; // metres per tile of the coverage pattern
		uint32_t Seed = 1;
		float ShadowDensityScale = 1.0f; // raster only; 1 matches the path tracer

		bool operator==(const CloudLayerSettings&) const = default;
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

	// Shader values typed by hand in the cloud panel; they replace the packed ones. Never saved.
	struct CloudRawEdits
	{
		std::map<uint64_t, std::array<glm::vec4, 5>> Clouds; // by entity: GPUCloud, extents to wind
		std::map<uint32_t, std::array<glm::vec4, 6>> Layers; // by packed (lowest first) layer: all of GPUCloudLayer
		std::map<uint32_t, std::array<glm::vec4, 1>> Weather; // key 0
	};

	// Renderer-wide cloud settings. The Atmosphere quality category drives the first block.
	struct CloudRenderSettings
	{
		uint32_t MaxSteps = 64;
		uint32_t Octaves = 4;              // raster multiple scattering, 1..4
		uint32_t LightVolumeSize = 20;     // voxels per side
		uint32_t PathTraceMaxScatters = 64; // cloud scatter events per path
		// With sky layers, the interactive view stops paths sooner: much faster, and darker clouds. Off for reference and
		// still images (golden captures turn it off). Placed clouds alone are fast enough without it. Not saved with the scene.
		bool PathTracePreview = true;
		uint32_t PathTracePreviewScatters = 8;

		bool SkyReflections = true;     // clouds in reflections and ray-traced bounce light
		bool SkyLightShading = true;    // sky clouds get less sky light under thick parts (raster)
		bool Reconstruction = false;    // half resolution rebuilt over 4 frames: sharper, but can leave trails
		float DrawDistance = 60000.0f;  // metres; clouds fade out here (placed clouds: raster only)
		float DetailDistance = 20000.0f; // metres; past it clouds drop their finest noise and take longer strides
		float MinStep = 5.0f;           // metres
		float MaxStep = 40.0f;          // metres
		float FarStepScale = 0.002f;    // extra step length per metre of distance
		float DenoiseStrength = 1.0f;
		// Raster multiple-scattering factors. Octaves keep more light than they reach deeper: an albedo-1 cloud path traced is that bright.
		float OctaveContribution = 0.85f;   // fitted to the path tracer (run_cloud_compare.py)
		float OctaveExtinction = 0.5f; 
		float OctaveAnisotropy = 0.6f;
		bool PathTraceWind = false; // wind restarts the accumulation every frame, so it is frozen by default

		CloudDebugView DebugView = CloudDebugView::Off;
		float DebugSlice = 0.5f; // 0..1, for the slice views
		CloudRawEdits Raw;
	};

}

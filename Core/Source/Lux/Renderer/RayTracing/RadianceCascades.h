// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

// Radiance cascades for ray-traced diffuse GI (docs/RADIANCE_CASCADES.md). The layout arithmetic is here so the shaders
// (RadianceCascadeCommon.glslh), the renderer and the unit tests share one definition.

#include "Lux/Renderer/ComputePass.h"
#include "Lux/Renderer/RenderCommandBuffer.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <cstdint>

namespace Lux::RadianceCascades {

	constexpr uint32_t k_MinLevels = 2;
	constexpr uint32_t k_MaxLevels = 6;
	constexpr uint32_t k_MinSpacing = 2;
	constexpr uint32_t k_MaxSpacing = 32;
	constexpr uint32_t k_Log2Tile = 2; // level 0 stores a 4 x 4 octahedral tile (16 directions) per probe

	struct Settings
	{
		uint32_t Levels = 5;
		uint32_t Spacing = 8;
		float Range = 0.25f;

		bool operator==(const Settings&) const = default;
	};

	inline Settings Sanitize(Settings settings)
	{
		settings.Levels = std::clamp(settings.Levels, k_MinLevels, k_MaxLevels);
		settings.Spacing = std::clamp(settings.Spacing, k_MinSpacing, k_MaxSpacing);
		settings.Range = std::clamp(settings.Range, 0.005f, 100.0f);
		return settings;
	}

	// Sizes of the probe atlas and the cascade images for a trace of width x height pixels.
	struct Dimensions
	{
		glm::uvec2 Probes0{ 0u };
		uint32_t AtlasWidth = 0, AtlasHeight = 0;
		uint32_t CascadeWidth = 0, CascadeHeight = 0;

		bool operator==(const Dimensions&) const = default;
	};

	inline uint32_t CeilDiv(uint32_t value, uint32_t divisor) { return (value + divisor - 1u) / divisor; }

	// Probe count of a level (the shader's RCProbeGrid).
	inline glm::uvec2 ProbeGrid(uint32_t width, uint32_t height, uint32_t spacing, uint32_t level)
	{
		const uint32_t gx = CeilDiv(std::max(width, 1u), spacing), gy = CeilDiv(std::max(height, 1u), spacing);
		return { (gx + (1u << level) - 1u) >> level, (gy + (1u << level) - 1u) >> level };
	}

	inline Dimensions ComputeDimensions(uint32_t width, uint32_t height, const Settings& settings)
	{
		Dimensions d;
		d.Probes0 = ProbeGrid(width, height, settings.Spacing, 0);
		// Level 0 fills the top block of the atlas; the other levels sit side by side below it (at most one extra column each for rounding).
		d.AtlasWidth = d.Probes0.x + settings.Levels;
		d.AtlasHeight = d.Probes0.y * 2u;
		// Every level holds probes * tile^2 texels, at most (aligned probes / 2^i) * (4 * 2^i) = aligned probes * 4 per axis.
		const uint32_t align = 1u << (settings.Levels - 1u);
		d.CascadeWidth = CeilDiv(d.Probes0.x, align) * align << k_Log2Tile;
		d.CascadeHeight = CeilDiv(d.Probes0.y, align) * align << k_Log2Tile;
		return d;
	}

	inline uint32_t RaysPerLevel(uint32_t width, uint32_t height, const Settings& settings)
	{
		const glm::uvec2 grid = ProbeGrid(width, height, settings.Spacing, 0);
		return grid.x * grid.y << (2u * k_Log2Tile);
	}

	// Counts.z of the shared path-tracing push constants (RCGetConfig).
	inline uint32_t PackConfig(uint32_t level, const Settings& settings)
	{
		return (level & 0xffu) | ((settings.Levels & 0xffu) << 8) | ((k_Log2Tile & 0xfu) << 16) | ((settings.Spacing & 0xffu) << 20);
	}

	// World-space interval of a level (RCIntervalStart / RCIntervalEnd): every level starts at the probe; the last level's end is open.
	inline float IntervalStart(uint32_t, float) { return 0.0f; }
	inline float IntervalEnd(uint32_t level, uint32_t levels, float range) { return level + 1u >= levels ? 1.0e30f : range * static_cast<float>(1u << (2u * level)); }

	// The shared PathTracePush layout, filled by the caller with lights, environment and fog before RT_Dispatch.
	struct Push
	{
		glm::uvec4 SizeFrameBounces;
		glm::uvec4 Counts;
		glm::vec4 SkyRadiance;
		glm::vec4 GroundRadiance;
		glm::vec4 Medium;
		glm::vec4 MediumAlbedo;
		glm::vec4 MediumCenter;
	};
	static_assert(sizeof(Push) == 112, "Push must match PathTracePush in PathTraceCommon.glslh");

	struct Passes
	{
		Ref<ComputePass> Probe, Links, Trace[2], Resolve;
		Settings Config;
		Dimensions Dim;
	};

	// Render thread: probe placement, every cascade from the last to level 0, then the per-pixel resolve into the RTGI images.
	void RT_Dispatch(RenderCommandBuffer& commandBuffer, Passes passes, Push push);

}

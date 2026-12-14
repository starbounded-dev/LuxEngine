// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

// Path tracing quality presets. Separate from the raster renderer's QualityPreset categories: each frame of
// a path-traced image costs by bounce count, and the image converges at TargetSamples. A preset sets only
// these cost knobs (the three fields of ScenePathTracingSettings below). It never turns a feature on or off:
// glass, subsurface, ReSTIR, SER, RTGI, NRD and the path tracer itself stay as the scene set them.
//
// The tier numbers are Lux::QualityPreset's (Low..Cinematic) and Custom, so one name table serves both.

#include <array>
#include <cstdint>
#include <string_view>

namespace Lux::PathTraceQuality {

	constexpr uint32_t k_Low = 0, k_Medium = 1, k_High = 2, k_Ultra = 3, k_Cinematic = 4, k_Custom = 5;
	constexpr uint32_t k_PresetCount = 5;
	// What a scene gets with no saved choice. High equals ScenePathTracingSettings' own defaults (checked in
	// SceneRenderer.cpp), so adding presets changed no existing image.
	constexpr uint32_t k_Default = k_High;

	struct Values
	{
		uint32_t MaxBounces;
		uint32_t TargetSamples;
		float FireflyClamp;
	};

	constexpr std::array<Values, k_PresetCount> k_Presets = {{
		{ 2u, 64u, 32.0f },      // Low: direct light and one bounce, a quick preview
		{ 3u, 128u, 48.0f },     // Medium
		{ 4u, 256u, 64.0f },     // High: the engine defaults
		{ 6u, 1024u, 128.0f },   // Ultra
		{ 12u, 4096u, 256.0f },  // Cinematic: deep paths, long convergence, little clamping
	}};

	inline constexpr const char* k_Names[] = { "Low", "Medium", "High", "Ultra", "Cinematic", "Custom" };

	inline const char* Name(uint32_t quality) { return k_Names[quality < 6u ? quality : k_Custom]; }

	inline uint32_t FromName(std::string_view name)
	{
		for (uint32_t i = 0; i < 6u; i++)
			if (name == k_Names[i])
				return i;
		return k_Custom;
	}

	// The preset whose values these are, else Custom. Editing a field back onto a preset selects it again.
	inline uint32_t Match(uint32_t maxBounces, uint32_t targetSamples, float fireflyClamp)
	{
		for (uint32_t i = 0; i < k_PresetCount; i++)
			if (k_Presets[i].MaxBounces == maxBounces && k_Presets[i].TargetSamples == targetSamples && k_Presets[i].FireflyClamp == fireflyClamp)
				return i;
		return k_Custom;
	}

}

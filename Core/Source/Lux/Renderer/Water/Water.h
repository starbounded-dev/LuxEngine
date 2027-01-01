// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

// Water bodies as the renderer, buoyancy and scripts see them (docs/WATER_PLAN.md).
#pragma once

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <vector>

namespace Lux {

	namespace WaterMath {
		using glm::vec2;
		using glm::vec4;
		using glm::sin;
		using glm::cos;
		using glm::exp;
		using glm::sqrt;
		using glm::dot;
		using glm::min;
		using glm::fract;
		using glm::smoothstep;
#include "../../../../../Editor/Resources/Shaders/Include/GLSL/WaterWaves.glslh"
	}

	inline constexpr uint32_t MaxWaterBodies = 32;
	inline constexpr uint32_t MaxWaterPatches = 96;
	inline constexpr uint32_t MaxWaterRipples = 32;

	// std140, mirrored in Shaders/Include/GLSL/Water.glslh.
	struct GPUWaterBody
	{
		glm::vec4 Colour{ 0.0f };  // rgb of deep water, clarity in metres
		glm::vec4 Waves{ 0.0f };   // height, longest length, speed, wind angle (radians)
		glm::vec4 Surface{ 0.0f }; // roughness, shore foam depth, crest foam, caustics
	};

	// A lake is one patch; a river is one sloped patch between each pair of its points.
	struct GPUWaterPatch
	{
		glm::vec4 Center{ 0.0f }; // xyz, w body index
		glm::vec4 Axis{ 0.0f };   // xz direction of the patch, half length, half width
		glm::vec4 Shape{ 0.0f };  // rise per metre along the axis, flow speed, 1 = ellipse, distance along the river at the centre
	};

	// What buoyancy needs of a body; index matches GPUWaterBody.
	struct WaterPhysics
	{
		float Density = 1000.0f;
		float Drag = 1.0f;
		bool Buoyancy = true;
	};

	struct WaterBodies
	{
		std::vector<GPUWaterBody> Bodies;
		std::vector<WaterPhysics> Physics;
		std::vector<GPUWaterPatch> Patches;
		std::vector<glm::vec4> Ripples; // xz, start time, strength
	};

	struct WaterSample
	{
		float Height = 0.0f;
		glm::vec3 Normal{ 0.0f, 1.0f, 0.0f };
		glm::vec3 Flow{ 0.0f }; // metres per second the water itself moves
		uint32_t Body = 0;
	};

	// The surface above or below a world xz position: the highest patch covering it. Matches WaterSurface() in Water.glslh.
	inline std::optional<WaterSample> SampleWater(const WaterBodies& water, const glm::vec2& xz, float time)
	{
		std::optional<WaterSample> result;
		for (const GPUWaterPatch& patch : water.Patches)
		{
			const glm::vec2 axis{ patch.Axis.x, patch.Axis.y };
			const glm::vec2 local = xz - glm::vec2(patch.Center.x, patch.Center.z);
			const float along = glm::dot(local, axis);
			const float across = glm::dot(local, glm::vec2(-axis.y, axis.x));
			const glm::vec2 unit{ along / patch.Axis.z, across / patch.Axis.w };
			if (patch.Shape.z > 0.5f ? glm::dot(unit, unit) > 1.0f : std::max(std::abs(unit.x), std::abs(unit.y)) > 1.0f)
				continue;
			const uint32_t index = static_cast<uint32_t>(patch.Center.w);
			const GPUWaterBody& body = water.Bodies[index];
			const bool river = patch.Shape.x != 0.0f; // the test Water.glslh makes
			const glm::vec2 waveSpace = river ? glm::vec2(patch.Shape.w + along - patch.Shape.y * time, across) : xz;
			const glm::vec4 wave = WaterMath::WaterWaveSum(waveSpace, time, body.Waves.x, body.Waves.y, body.Waves.z, body.Waves.w, 0.0f, WaterMath::WATER_WAVES);
			const float height = patch.Center.y + patch.Shape.x * along + wave.x;
			if (result && height <= result->Height)
				continue;
			glm::vec2 slope{ wave.y, wave.z };
			if (river)
				slope = axis * slope.x + glm::vec2(-axis.y, axis.x) * slope.y;
			slope += axis * patch.Shape.x;
			result = WaterSample{ height, glm::normalize(glm::vec3(-slope.x, 1.0f, -slope.y)),
				glm::vec3(axis.x, patch.Shape.x, axis.y) * patch.Shape.y, index };
		}
		return result;
	}

}

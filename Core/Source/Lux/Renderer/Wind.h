// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include <glm/glm.hpp>

#include <cmath>
#include <cstdint>

namespace Lux {

	// The scene's wind: one direction, with gusts that drift along it. Wind.glslh is the same field for shaders.
	struct WindState
	{
		glm::vec2 Direction{ 1.0f, 0.0f }; // in the world's XZ
		float Speed = 0.0f;       // m/s; 0 is still air
		float GustSize = 12.0f;   // metres between gusts
		float Gustiness = 0.6f;   // 0 steady .. 1 from calm to twice the speed
		glm::vec2 Offset{ 0.0f }; // how far the gusts have drifted, in gust sizes, kept below WindPeriod
		float Time = 0.0f;        // seconds, for what sways
	};

	inline constexpr float WindPeriod = 256.0f; // gust sizes after which the noise repeats

	inline float WindLattice(int32_t x, int32_t z)
	{
		const uint32_t n = static_cast<uint32_t>(x & 255) * 1597334677u ^ static_cast<uint32_t>(z & 255) * 3812015801u;
		return static_cast<float>((n * 1597334677u) >> 8) / 16777216.0f;
	}

	inline float WindNoise(const glm::vec2& p)
	{
		const glm::vec2 cell = glm::floor(p);
		const glm::vec2 f = p - cell;
		const glm::vec2 s = f * f * (3.0f - 2.0f * f);
		const int32_t x = static_cast<int32_t>(cell.x), z = static_cast<int32_t>(cell.y);
		return glm::mix(glm::mix(WindLattice(x, z), WindLattice(x + 1, z), s.x), glm::mix(WindLattice(x, z + 1), WindLattice(x + 1, z + 1), s.x), s.y);
	}

	// The wind over a place, in the world's XZ, m/s.
	inline glm::vec2 SampleWind(const WindState& wind, const glm::vec2& position)
	{
		if (wind.Speed <= 0.0f)
			return glm::vec2(0.0f);
		const glm::vec2 p = position / wind.GustSize - wind.Offset;
		const float gust = WindNoise(p) * 0.65f + WindNoise(p * 2.0f + glm::vec2(17.0f, 31.0f)) * 0.35f;
		return wind.Direction * (wind.Speed * glm::max(0.0f, 1.0f + wind.Gustiness * (2.0f * gust - 1.0f)));
	}

	// Drifts the gusts by `seconds` of the current wind, so a change of speed or direction moves on from where they are.
	inline void AdvanceWind(WindState& wind, float seconds)
	{
		const glm::vec2 offset = wind.Offset + wind.Direction * (wind.Speed * seconds / wind.GustSize);
		wind.Offset = offset - glm::floor(offset / WindPeriod) * WindPeriod;
	}

}

// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace Lux::NativeInternal
{
	// Places a mono signal around the head for headphones: the structural model of Brown and Duda, "A
	// Structural Model for Binaural Sound Synthesis" (1998). Each ear hears it later (the path around a
	// rigid sphere) and duller (the head's shadow), and five short echoes off the outer ear, whose delays
	// follow the elevation, tell up from down. Sounds behind are also duller, as the outer ear shades them.
	// A model, not a measured HRTF: no data to ship, and the same head for every player.
	// Audio thread only.
	class HeadModel
	{
	public:
		// The next Begin starts afresh.
		void Reset() { m_Primed = false; }

		// direction: unit vector to the source in the listener's frame (x right, y up, z behind).
		// Parameters glide from the last block's to this one's across the block.
		void Begin(const glm::vec3& direction, float sampleRate, uint32_t frames)
		{
			const Parameters target = Solve(direction, sampleRate);
			if (!m_Primed)
			{
				*this = {};
				m_Current = target;
				m_Primed = true;
			}
			for (size_t i = 0; i < target.size(); ++i)
				m_Step[i] = frames ? (target[i] - m_Current[i]) / static_cast<float>(frames) : 0.0f;
			// The shadow filter's bilinear transform; only its zero depends on the direction.
			const float beta = 2.0f * kSpeedOfSound / kHeadRadius, k = 2.0f * sampleRate;
			m_ShadowHigh = k / (k + beta);
			m_ShadowLow = beta / (k + beta);
			m_RearPole = std::exp(-2.0f * std::numbers::pi_v<float> * kRearCutoffHz / sampleRate);
		}

		void Process(float input, float& left, float& right)
		{
			for (size_t i = 0; i < m_Current.size(); ++i)
				m_Current[i] += m_Step[i];
			m_Write = (m_Write + 1) & kMask;
			m_Input[m_Write] = input;
			float shaped = input;
			for (size_t i = 0; i < kEchoes; ++i)
				shaped += kEchoGain[i] * Read(m_Input, m_Current[FirstEcho + i]);
			m_RearState = (1.0f - m_RearPole) * shaped + m_RearPole * m_RearState;
			if (std::abs(m_RearState) < kDenormal)
				m_RearState = 0.0f;
			shaped += m_Current[Rear] * (m_RearState - shaped);
			m_Shaped[m_Write] = shaped;
			left = Ear(0);
			right = Ear(1);
		}

	private:
		static constexpr float kSpeedOfSound = 343.0f, kHeadRadius = 0.0875f, kRearCutoffHz = 3000.0f, kRearAmount = 0.6f;
		static constexpr float kDenormal = 1.0e-20f;
		// Straight ahead each ear plays half the source, as the speaker pan law does.
		static constexpr float kLevel = 0.5f;
		static constexpr size_t kEchoes = 5;
		static constexpr std::array<float, kEchoes> kEchoGain{ 0.5f, -1.0f, 0.5f, -0.25f, 0.25f };
		static constexpr uint32_t kHistory = 512, kMask = kHistory - 1; // 2.6 ms at 192 kHz
		enum Index : size_t { DelayLeft, DelayRight, ShadowLeft, ShadowRight, Rear, FirstEcho, Count = FirstEcho + kEchoes };
		using Parameters = std::array<float, Count>;

		static Parameters Solve(const glm::vec3& direction, float sampleRate)
		{
			constexpr float pi = std::numbers::pi_v<float>;
			Parameters result{};
			for (size_t ear = 0; ear < 2; ++ear)
			{
				const float facing = std::clamp(ear == 0 ? -direction.x : direction.x, -1.0f, 1.0f);
				const float angle = std::acos(facing); // from this ear's axis
				// Path length past the head's near point, in radii: straight, then around the sphere.
				const float path = angle < pi * 0.5f ? 1.0f - facing : 1.0f + angle - pi * 0.5f;
				result[DelayLeft + ear] = path * kHeadRadius / kSpeedOfSound * sampleRate;
				// High-frequency gain: 2 facing the ear, 0.1 at 150 degrees, in the head's deepest shadow.
				result[ShadowLeft + ear] = 1.05f + 0.95f * std::cos(angle * 180.0f / 150.0f);
			}
			result[Rear] = kRearAmount * std::clamp(direction.z, 0.0f, 1.0f);
			const float azimuth = std::atan2(direction.x, -direction.z);
			const float down = pi * 0.5f - std::asin(std::clamp(direction.y, -1.0f, 1.0f)); // 0 overhead, pi below
			constexpr std::array<float, kEchoes> amplitude{ 1, 5, 5, 5, 5 }, offset{ 2, 4, 7, 11, 13 }, scale{ 1.0f, 0.5f, 0.5f, 0.5f, 0.5f };
			for (size_t i = 0; i < kEchoes; ++i) // the paper's delays are in samples at 44.1 kHz
				result[FirstEcho + i] = (amplitude[i] * std::cos(azimuth * 0.5f) * std::sin(scale[i] * down) + offset[i]) * sampleRate / 44100.0f;
			return result;
		}

		float Read(const std::array<float, kHistory>& history, float delay) const
		{
			delay = std::max(delay, 0.0f); // gliding may round just below zero
			const auto whole = static_cast<uint32_t>(delay);
			const float fraction = delay - static_cast<float>(whole);
			return history[(m_Write - whole) & kMask] * (1.0f - fraction) + history[(m_Write - whole - 1) & kMask] * fraction;
		}

		float Ear(size_t ear)
		{
			const float input = Read(m_Shaped, m_Current[DelayLeft + ear]);
			const float high = m_Current[ShadowLeft + ear] * m_ShadowHigh;
			const float output = (high + m_ShadowLow) * input + (m_ShadowLow - high) * m_EarInput[ear] - (m_ShadowLow - m_ShadowHigh) * m_EarOutput[ear];
			m_EarInput[ear] = input;
			m_EarOutput[ear] = std::abs(output) < kDenormal ? 0.0f : output;
			return output * kLevel;
		}

		bool m_Primed = false;
		uint32_t m_Write = 0;
		float m_ShadowHigh = 0.0f, m_ShadowLow = 0.0f, m_RearPole = 0.0f, m_RearState = 0.0f;
		Parameters m_Current{}, m_Step{};
		std::array<float, 2> m_EarInput{}, m_EarOutput{};
		std::array<float, kHistory> m_Input{}, m_Shaped{};
	};
}

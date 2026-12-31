// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include <glm/glm.hpp>

#include <cmath>

namespace Lux::PhysicalLight {

	// Same units and integration as Atmosphere.glslh. The clear-sky maps use a fixed incident
	// illuminance. Rescale at consumption so animating a light's power never rebakes the sky.
	inline constexpr float SkyReferenceIlluminance = 16.76f;

	// Beam transmittance at the sky model's observer, evaluated once when building a light
	// packet. Includes molecular scattering, haze, ozone and the planet occulting the sun.
	// Do not apply local fog or cloud attenuation here. Both vary over the receiving surface.
	inline glm::vec3 SunTransmittance(float sunY, float turbidity, float diameterDegrees)
	{
		constexpr float groundRadius = 6360.0f;
		constexpr float radius = groundRadius + 0.2f;
		constexpr float top = groundRadius + 100.0f;
		constexpr float ratio = groundRadius / radius;
		constexpr glm::vec3 rayleigh(5.802e-3f, 13.558e-3f, 33.1e-3f);
		constexpr glm::vec3 ozone(0.650e-3f, 1.881e-3f, 0.085e-3f);
		constexpr int steps = 12;

		const float mu = glm::clamp(sunY, -1.0f, 1.0f);
		const float horizon = -std::sqrt(1.0f - ratio * ratio);
		const float diameter = glm::radians(glm::clamp(diameterDegrees, 0.0f, 30.0f));
		const float visible = glm::smoothstep(-0.5f, 0.5f, (mu - horizon) / glm::max(diameter, 1e-6f));
		if (visible <= 0.0f)
			return glm::vec3(0.0f);

		const float projected = radius * mu;
		const float distance = std::sqrt(projected * projected + (top - radius) * (top + radius)) - projected;
		const float haze = glm::max(turbidity - 1.0f, 0.0f);
		glm::vec3 opticalDepth(0.0f);
		float previous = 0.0f;
		for (int i = 1; i <= steps; ++i)
		{
			// Quadratic spacing resolves dense air near the ground. Rationalize the height
			// subtraction to retain precision at grazing angles.
			const float fraction = static_cast<float>(i) / steps;
			const float next = fraction * fraction;
			const float t = 0.5f * (previous + next) * distance;
			const float q = 0.2f * (2.0f * groundRadius + 0.2f) + t * (2.0f * projected + t);
			const float height = glm::max(q / (std::sqrt(groundRadius * groundRadius + q) + groundRadius), 0.0f);
			const float mie = std::exp(-height / 1.2f) * haze;
			const float ozoneDensity = glm::max(1.0f - std::abs(height - 25.0f) / 15.0f, 0.0f);
			const glm::vec3 extinction = rayleigh * std::exp(-height / 8.0f) + 4.440e-3f * mie + ozone * ozoneDensity;
			opticalDepth += extinction * ((next - previous) * distance);
			previous = next;
		}
		return glm::exp(-opticalDepth) * visible;
	}

} // namespace Lux::PhysicalLight

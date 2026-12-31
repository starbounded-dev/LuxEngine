// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Texture.h"

#include <glm/glm.hpp>

#include <cmath>
#include <optional>

namespace Lux {

	class Environment : public Asset
	{
	public:
		// Set for a generated sky. Its maps hold no sun disc: the disc is far smaller than a texel, and its light is the
		// scene's directional light. Whatever shows the sky directly draws the disc from these.
		struct ClearSky
		{
			glm::vec3 SunDirection{ 0.0f, 1.0f, 0.0f }; // towards the sun, before the sky's own rotation
			float Turbidity = 2.0f;
			bool AtmosphericSunlight = false;

			// Far below the real sun, which would swamp bloom, and still the brightest thing on screen by a wide margin.
			static constexpr float DiscRadiance = 150.0f;
		};

		Ref<TextureCube> RadianceMap;
		Ref<TextureCube> IrradianceMap;
		std::optional<ClearSky> Sky;

		Environment() = default;
		Environment(const Ref<TextureCube>& radianceMap, const Ref<TextureCube>& irradianceMap)
			: RadianceMap(radianceMap), IrradianceMap(irradianceMap) {
		}

		// Radians; inclination is measured from straight up.
		static glm::vec3 SunDirectionFromAngles(float azimuth, float inclination)
		{
			return { std::sin(inclination) * std::cos(azimuth), std::cos(inclination), std::sin(inclination) * std::sin(azimuth) };
		}

		static AssetType GetStaticType() { return AssetType::EnvMap; }
		virtual AssetType GetAssetType() const override { return GetStaticType(); }

	};


}

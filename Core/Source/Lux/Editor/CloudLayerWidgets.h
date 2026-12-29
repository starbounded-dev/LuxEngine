// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Editor/CloudPresets.h"
#include "Lux/ImGui/ImGuiEx.h"

namespace Lux {

	// The sky clouds' settings, drawn the same in the inspector and the Cloud Debug panel. True on a change.
	inline bool DrawCloudLayerSettings(CloudLayerSettings& layer)
	{
		bool changed = false;
		ImGuiEx::BeginPropertyGrid();
		static const char* presets[] = { "Apply...", "Clear", "Fair-weather Cumulus", "Overcast", "Storm" };
		int32_t preset = 0;
		if (ImGuiEx::PropertyDropdown("Preset", presets, IM_ARRAYSIZE(presets), &preset, "Replaces every setting but the seed") && preset > 0)
		{
			const uint32_t seed = layer.Seed;
			layer = MakeCloudLayerPreset(static_cast<CloudLayerPreset>(preset - 1));
			layer.Seed = seed;
			changed = true;
		}
		changed |= ImGuiEx::Property("Enabled", layer.Enabled, "Clouds across the whole sky");
		changed |= ImGuiEx::Property("Weather Scale", layer.WeatherScale, 100.0f, 100.0f, 200000.0f, "Metres per weather tile");
		changed |= ImGuiEx::Property("Seed", layer.Seed, 0u, 1000000u);
		changed |= ImGuiEx::Property("Shadow Density", layer.ShadowDensityScale, 0.01f, 0.0f, 4.0f, "Raster only. 1 matches the path tracer");
		ImGuiEx::EndPropertyGrid();

		static const char* names[] = { "Low", "Middle", "High" };
		for (size_t i = 0; i < layer.Layers.size(); i++)
		{
			if (!ImGui::TreeNodeEx(names[i], i == 0 ? ImGuiTreeNodeFlags_DefaultOpen : 0))
				continue;
			CloudLayer& sheet = layer.Layers[i];
			ImGuiEx::BeginPropertyGrid();
			changed |= ImGuiEx::Property("Enabled", sheet.Enabled);
			changed |= ImGuiEx::Property("Base Altitude", sheet.BaseAltitude, 10.0f, 0.0f, 20000.0f, "Metres");
			changed |= ImGuiEx::Property("Thickness", sheet.Thickness, 10.0f, 1.0f, 15000.0f, "Metres");
			changed |= ImGuiEx::Property("Coverage Min", sheet.CoverageMin, 0.005f, 0.0f, 1.0f);
			changed |= ImGuiEx::Property("Coverage Max", sheet.CoverageMax, 0.005f, 0.0f, 1.0f);
			changed |= ImGuiEx::Property("Cloud Type", sheet.CloudType, 0.005f, 0.0f, 1.0f, "0 flat, 1 tall");
			changed |= ImGuiEx::Property("Noise Scale", sheet.NoiseScale, 10.0f, 1.0f, 50000.0f, "Metres per noise tile");
			changed |= ImGuiEx::Property("Detail Scale", sheet.DetailScale, 1.0f, 1.0f, 10000.0f, "Metres per detail noise tile");
			changed |= ImGuiEx::Property("Erosion", sheet.Erosion, 0.005f, 0.0f, 1.0f, "Billow detail");
			changed |= ImGuiEx::Property("Stretch", sheet.Stretch, 0.05f, 1.0f, 20.0f, "Above 1 draws streaks along the wind");
			changed |= ImGuiEx::Property("Wind", sheet.Wind, 0.1f, -200.0f, 200.0f, "World metres per second");
			changed |= ImGuiEx::Property("Density Scale", sheet.Material.DensityScale, 0.01f, 0.0f, 10.0f);
			changed |= ImGuiEx::PropertyColor("Scattering", sheet.Material.ScatteringColor);
			changed |= ImGuiEx::Property("Scattering Strength", sheet.Material.ScatteringStrength, 0.001f, 0.0f, 1.0f, "Per metre");
			changed |= ImGuiEx::PropertyColor("Absorption", sheet.Material.AbsorptionColor);
			changed |= ImGuiEx::Property("Absorption Strength", sheet.Material.AbsorptionStrength, 0.001f, 0.0f, 1.0f, "Per metre");
			changed |= ImGuiEx::Property("Anisotropy", sheet.Material.Anisotropy, 0.005f, -0.95f, 0.95f, "-1 scatters backward, 0 evenly, 1 forward");
			ImGuiEx::EndPropertyGrid();
			sheet.CoverageMax = std::max(sheet.CoverageMax, sheet.CoverageMin);
			ImGui::TreePop();
		}
		return changed;
	}

}

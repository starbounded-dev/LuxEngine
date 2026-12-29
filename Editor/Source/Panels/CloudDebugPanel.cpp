// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "CloudDebugPanel.h"

#include "Lux/Editor/CloudLayerWidgets.h"
#include "Lux/Scene/Components.h"
#include "Lux/Scene/Entity.h"
#include "Lux/Scene/Scene.h"

#include "Lux/ImGui/ImGuiEx.h"
#include "Lux/ImGui/PanelControls.h"
#include "Lux/Renderer/Renderer.h"

#include <imgui/imgui.h>

namespace Lux {

	void CloudDebugPanel::OnImGuiRender(bool& isOpen)
	{
		if (!isOpen)
			return;

		ImGuiEx::SetNextPanelSize(320.0f, 420.0f);
		if (!ImGui::Begin("Cloud Debug", &isOpen))
		{
			ImGui::End();
			return;
		}

		if (!m_Renderer)
		{
			ImGuiEx::PanelEmptyState("##clouds_renderer", "No viewport renderer", "Open a scene to debug its clouds.");
		}
		else if (ImGui::BeginTabBar("##cloud_tabs"))
		{
			if (ImGui::BeginTabItem("Debug View"))
			{
				DrawDebugViewTab();
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("March"))
			{
				DrawMarchTab();
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Sky Layer"))
			{
				DrawLayerTab();
				ImGui::EndTabItem();
			}
			ImGui::EndTabBar();
		}

		ImGui::End();
	}

	void CloudDebugPanel::DrawDebugViewTab()
	{
		static const char* views[] = { "Off", "Density", "Transmittance", "Step Count", "Mean Hit Distance",
			"Light Volume Slice", "Noise Slice", "Upsample Weights" };
		CloudRenderSettings& settings = m_Renderer->GetOptions().Clouds;

		ImGuiEx::BeginPropertyGrid();
		ImGuiEx::PropertyDropdown("View", views, IM_ARRAYSIZE(views), settings.DebugView, "Replaces the image with one value of the cloud march");
		if (settings.DebugView == CloudDebugView::LightVolumeSlice || settings.DebugView == CloudDebugView::NoiseSlice)
			ImGuiEx::PropertySlider("Slice", settings.DebugSlice, 0.0f, 1.0f, "Depth of the slice through the volume, 0 to 1", true, 0.5f);
		ImGuiEx::EndPropertyGrid();

		if (!m_Renderer->GetClouds())
		{
			ImGui::TextDisabled("No cloud in the scene");
			return;
		}
		if (const auto* profile = m_Renderer->FindPassProfile("VolumetricClouds"); profile && profile->Active)
			ImGui::Text("GPU %.3f ms   CPU %.3f ms", profile->GPUTime, profile->CPUTime);

		if (ImGui::Button("Reload Cloud Shaders"))
		{
			const auto library = Renderer::GetShaderLibrary();
			for (const char* name : { "CloudNoiseBake", "CloudShapeBake", "CloudFluid", "CloudLightVolume", "CloudShadow",
				"VolumetricClouds", "CloudDenoise", "VolumetricCloudComposite" })
			{
				if (library->GetShaders().contains(name))
					{
					Ref<Shader> shader = library->Get(name);
					shader->Reload(true);
				}
			}
		}
	}

	void CloudDebugPanel::DrawLayerTab()
	{
		if (m_Scene)
		{
			for (auto entityID : m_Scene->GetAllEntitiesWith<CloudLayerComponent>())
			{
				DrawCloudLayerSettings(Entity{ entityID, m_Scene.Raw() }.GetComponent<CloudLayerComponent>());
				return;
			}
		}
		ImGui::TextDisabled("No scene open");
	}

	void CloudDebugPanel::DrawMarchTab()
	{
		CloudRenderSettings& settings = m_Renderer->GetOptions().Clouds;
		const CloudRenderSettings defaults;

		// The first five belong to the Atmosphere quality category.
		bool quality = false;
		ImGuiEx::BeginPropertyGrid();
		quality |= ImGuiEx::Property("Max Steps", settings.MaxSteps, 8u, 256u, "March steps per ray", true, defaults.MaxSteps);
		quality |= ImGuiEx::Property("Octaves", settings.Octaves, 1u, 4u, "Raster multiple scattering; 1 is single scattering", true, defaults.Octaves);
		quality |= ImGuiEx::Property("Light Volume", settings.LightVolumeSize, 8u, 64u, "Voxels per side of each cloud's sunlight cache", true, defaults.LightVolumeSize);
		quality |= ImGuiEx::Property("Draw Distance", settings.DrawDistance, 500.0f, 1000.0f, 200000.0f, "Metres. Clouds fade out here; the path tracer applies it to sky layers only", true, defaults.DrawDistance);
		quality |= ImGuiEx::Property("Detail Distance", settings.DetailDistance, 250.0f, 100.0f, 200000.0f, "Metres. Past it clouds drop their finest noise and take longer strides", true, defaults.DetailDistance);
		quality |= ImGuiEx::Property("Clouds in Reflections", settings.SkyReflections, "Smooth surfaces reflect the clouds, and ray-traced bounce light sees them");
		ImGuiEx::Property("Min Step", settings.MinStep, 0.1f, 0.1f, 100.0f, "Metres", true, defaults.MinStep);
		ImGuiEx::Property("Max Step", settings.MaxStep, 0.5f, 0.1f, 500.0f, "Metres", true, defaults.MaxStep);
		ImGuiEx::Property("Far Step Scale", settings.FarStepScale, 0.0001f, 0.0f, 0.05f, "Extra step length per metre of distance", true, defaults.FarStepScale);
		ImGuiEx::Property("Denoise", settings.DenoiseStrength, 0.01f, 0.0f, 1.0f, "Spatial blur strength, 0 to 1", true, defaults.DenoiseStrength);
		ImGuiEx::Property("Octave Light", settings.OctaveContribution, 0.01f, 0.0f, 1.0f, "Light each octave keeps", true, defaults.OctaveContribution);
		ImGuiEx::Property("Octave Extinction", settings.OctaveExtinction, 0.01f, 0.0f, 1.0f, "Extinction each octave keeps", true, defaults.OctaveExtinction);
		ImGuiEx::Property("Octave Anisotropy", settings.OctaveAnisotropy, 0.01f, 0.0f, 1.0f, "Forward scattering each octave keeps", true, defaults.OctaveAnisotropy);
		ImGuiEx::EndPropertyGrid();

		settings.MaxStep = std::max(settings.MaxStep, settings.MinStep);
		if (quality)
			m_Renderer->MarkCategoryCustom(QualityCategory::Atmosphere);
	}

}

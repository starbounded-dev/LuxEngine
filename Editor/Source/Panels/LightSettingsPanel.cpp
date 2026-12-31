// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "LightSettingsPanel.h"

#include "Lux/Scene/Scene.h"
#include "Lux/Scene/Components.h"
#include "Lux/Scene/Entity.h"

#include "Lux/ImGui/ImGuiEx.h"
#include "Lux/ImGui/PanelControls.h"
#include "Lux/Renderer/SceneEnvironment.h"
#include "Lux/Core/Events/KeyEvent.h"

#include <imgui/imgui.h>
#include <glm/gtc/type_ptr.hpp>

namespace Lux {

	LightSettingsPanel::LightSettingsPanel()
	{
	}

	void LightSettingsPanel::OnImGuiRender(bool& isOpen)
	{
		m_IsFocused = false;
		if (!isOpen)
			return;

		ImGuiEx::SetNextPanelSize(320.0f, 560.0f);
		if (!ImGui::Begin("Light Settings", &isOpen))
		{
			ImGui::End();
			return;
		}
		m_IsFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);

		auto scene = GetSceneContext();
		if (!scene)
		{
			ImGuiEx::PanelEmptyState("##lights_scene", "No scene selected",
									 "Open a scene to edit its lights.");
			ImGui::End();
			return;
		}

		const float top = ImGui::GetCursorPosY();
		RenderDirectionalLight();
		RenderPointLights();
		RenderSpotLights();
		RenderSkyLight();
		if (ImGui::GetCursorPosY() == top)
			ImGuiEx::PanelEmptyState("##lights_none", "No lights", "Lights you add to the scene show up here.");

		ImGui::End();
	}

	void LightSettingsPanel::OnEvent(Event& event)
	{
		if (!m_IsFocused)
			return;
		EventDispatcher dispatcher(event);
		dispatcher.Dispatch<KeyPressedEvent>(
			[](KeyPressedEvent&) { return ImGui::GetIO().WantTextInput || GImGui->OpenPopupStack.Size > 0; });
	}

	void LightSettingsPanel::RenderDirectionalLight()
	{
		ImGuiEx::ScopedID section("DirectionalLights");
		auto scene = GetSceneContext();
		if (!scene)
			return;

		auto view = scene->GetAllEntitiesWith<DirectionalLightComponent>();
		if (view.begin() == view.end())
			return;

		if (ImGuiEx::BoundedCollapsingHeader("Directional Light", ImGuiTreeNodeFlags_DefaultOpen))
		{
			for (auto e : view)
			{
				Entity entity = { e, scene.get() };
				auto& light = entity.GetComponent<DirectionalLightComponent>();
				const auto& name = entity.GetComponent<TagComponent>().Tag;

				ImGuiEx::ScopedID id(reinterpret_cast<const void*>(static_cast<uint64_t>(entity.GetUUID())));
				ImGui::TextWrapped("%s", name.c_str());

				ImGuiEx::BeginPropertyGrid(2, ImGui::GetFontSize() * 12.0f, ImGui::GetFontSize() * 28.0f);

				glm::vec3 color = light.Radiance;
				if (ImGuiEx::PropertyColor("Color", color))
				{
					light.Radiance = color;
				}

				if (ImGuiEx::Property("Intensity", light.Intensity, 0.1f, 0.0f, 100.0f))
				{
				}

				glm::vec3 rotation = glm::degrees(entity.GetComponent<TransformComponent>().GetRotationEuler());
				if (ImGuiEx::Property("Rotation", rotation, 1.0f))
				{
					entity.GetComponent<TransformComponent>().SetRotationEuler(glm::radians(rotation));
				}

				ImGuiEx::Property("Cast Shadows", light.CastShadows);
				ImGuiEx::Property("Soft Shadows", light.SoftShadows);
				ImGuiEx::Property("Sun Size (degrees)", light.LightSize, 0.01f, 0.0f, 10.0f);
				ImGuiEx::Property("Shadow Amount", light.ShadowAmount, 0.01f, 0.0f, 1.0f);
				ImGuiEx::Property("Shadow Distance", light.ShadowDistance, 1.0f, 0.0f, 10000.0f);
				ImGuiEx::Property("Shadow Tier", light.ShadowResolutionTier, 0u, 3u);

				ImGuiEx::EndPropertyGrid();
			}
		}
	}

	void LightSettingsPanel::RenderPointLights()
	{
		ImGuiEx::ScopedID section("PointLights");
		auto scene = GetSceneContext();
		if (!scene)
			return;

		auto view = scene->GetAllEntitiesWith<PointLightComponent>();
		if (view.begin() == view.end())
			return;

		if (ImGuiEx::BoundedCollapsingHeader("Point Lights", ImGuiTreeNodeFlags_DefaultOpen))
		{
			for (auto e : view)
			{
				Entity entity = { e, scene.get() };
				auto& light = entity.GetComponent<PointLightComponent>();
				const auto& name = entity.GetComponent<TagComponent>().Tag;

				ImGuiEx::ScopedID id(reinterpret_cast<const void*>(static_cast<uint64_t>(entity.GetUUID())));
				ImGui::TextWrapped("%s", name.c_str());

				ImGuiEx::BeginPropertyGrid(2, ImGui::GetFontSize() * 12.0f, ImGui::GetFontSize() * 28.0f);

				glm::vec3 color = light.Radiance;
				if (ImGuiEx::PropertyColor("Color", color))
				{
					light.Radiance = color;
				}

				ImGuiEx::Property("Intensity", light.Intensity, 0.1f, 0.0f, 100.0f);
				ImGuiEx::Property("Radius", light.Radius, 0.1f, 0.0f, 100.0f);
				ImGuiEx::Property("Light Size", light.LightSize, 0.01f, 0.0f, 10.0f);
				ImGuiEx::Property("Cast Shadows", light.CastsShadows);
				ImGuiEx::Property("Soft Shadows", light.SoftShadows);

				ImGuiEx::EndPropertyGrid();
			}
		}
	}

	void LightSettingsPanel::RenderSpotLights()
	{
		ImGuiEx::ScopedID section("SpotLights");
		auto scene = GetSceneContext();
		if (!scene)
			return;

		auto view = scene->GetAllEntitiesWith<SpotLightComponent>();
		if (view.begin() == view.end())
			return;

		if (ImGuiEx::BoundedCollapsingHeader("Spot Lights", ImGuiTreeNodeFlags_DefaultOpen))
		{
			for (auto e : view)
			{
				Entity entity = { e, scene.get() };
				auto& light = entity.GetComponent<SpotLightComponent>();
				const auto& name = entity.GetComponent<TagComponent>().Tag;

				ImGuiEx::ScopedID id(reinterpret_cast<const void*>(static_cast<uint64_t>(entity.GetUUID())));
				ImGui::TextWrapped("%s", name.c_str());

				ImGuiEx::BeginPropertyGrid(2, ImGui::GetFontSize() * 12.0f, ImGui::GetFontSize() * 28.0f);

				glm::vec3 color = light.Radiance;
				if (ImGuiEx::PropertyColor("Color", color))
				{
					light.Radiance = color;
				}

				ImGuiEx::Property("Intensity", light.Intensity, 0.1f, 0.0f, 100.0f);
				ImGuiEx::Property("Range", light.Range, 0.1f, 0.0f, 100.0f);
				ImGuiEx::Property("Light Size", light.Falloff, 0.01f, 0.0f, 10.0f);
				ImGuiEx::Property("Angle", light.Angle, 1.0f, 0.0f, 180.0f);
				ImGuiEx::Property("Angle Atten", light.AngleAttenuation, 0.1f, 0.0f, 1.0f);
				ImGuiEx::Property("Cast Shadows", light.CastsShadows);
				ImGuiEx::Property("Soft Shadows", light.SoftShadows);
				ImGuiEx::Property("Shadow Distance", light.ShadowDistance, 1.0f, 0.0f, 10000.0f);
				ImGuiEx::Property("Shadow Tier", light.ShadowResolutionTier, 0u, 3u);

				ImGuiEx::EndPropertyGrid();
			}
		}
	}

	void LightSettingsPanel::RenderSkyLight()
	{
		ImGuiEx::ScopedID section("SkyLights");
		auto scene = GetSceneContext();
		if (!scene)
			return;

		auto view = scene->GetAllEntitiesWith<SkyLightComponent>();
		if (view.begin() == view.end())
			return;

		if (ImGuiEx::BoundedCollapsingHeader("Sky Light (IBL)", ImGuiTreeNodeFlags_DefaultOpen))
		{
			for (auto e : view)
			{
				Entity entity = { e, scene.get() };
				auto& light = entity.GetComponent<SkyLightComponent>();
				const auto& name = entity.GetComponent<TagComponent>().Tag;

				ImGuiEx::ScopedID id(reinterpret_cast<const void*>(static_cast<uint64_t>(entity.GetUUID())));
				ImGui::TextWrapped("%s", name.c_str());

				ImGuiEx::BeginPropertyGrid(2, ImGui::GetFontSize() * 12.0f, ImGui::GetFontSize() * 28.0f);
				ImGuiEx::Property("Intensity", light.Intensity, 0.1f, 0.0f, 100.0f);
				ImGuiEx::Property("Lod", light.Lod, 0.01f, 0.0f, 10.0f);
				ImGuiEx::Property("Stars", light.Stars, 0.01f, 0.0f, 10.0f, "Brightness of the stars; 0 is none");
				ImGuiEx::Property("Moon Size", light.MoonSize, 0.05f, 0.0f, 20.0f, "Degrees across; 0 is no moon. It sits where the first directional light comes from");
				if (ImGuiEx::Property("Dynamic Sky", light.DynamicSky) && light.DynamicSky)
					light.SceneEnvironment = 0;
				if (light.DynamicSky)
				{
					ImGuiEx::Property("Turbidity", light.TurbidityAzimuthInclination.x, 0.01f, 1.0f, 20.0f, "Haze: 1 is perfectly clean air, 2 a clear day, 10 thick haze");
					ImGuiEx::Property("Sun Follows Light", light.SunFollowsLight, "The sky's sun sits where the scene's first directional light comes from");
					if (light.SunFollowsLight)
						ImGuiEx::Property("Atmospheric Sunlight", light.AtmosphericSunlight, "Use the directional light's intensity above the atmosphere. Haze and sun elevation colour and attenuate sunlight. Sky intensity scales the scattered light. Inactive under a moon.");
					if (!light.SunFollowsLight)
					{
						glm::vec2 angles = glm::degrees(glm::vec2(light.TurbidityAzimuthInclination.y, light.TurbidityAzimuthInclination.z));
						if (ImGuiEx::Property("Sun Azimuth", angles.x, 0.5f, -360.0f, 360.0f, "Compass direction of the sun, in degrees"))
							light.TurbidityAzimuthInclination.y = glm::radians(angles.x);
						if (ImGuiEx::Property("Sun Inclination", angles.y, 0.5f, -180.0f, 180.0f, "Angle of the sun from straight up, in degrees; 90 is the horizon"))
							light.TurbidityAzimuthInclination.z = glm::radians(angles.y);
					}
				}
				ImGuiEx::EndPropertyGrid();

				ImGuiEx::BeginPropertyGrid(2, ImGui::GetFontSize() * 12.0f, ImGui::GetFontSize() * 28.0f);
				if (ImGuiEx::PropertyAssetReference<Environment>(
					"Environment Map", light.SceneEnvironment,
					"Choose an environment map from the project, or drag one from Content Browser."))
					light.DynamicSky = !light.SceneEnvironment;
				ImGuiEx::EndPropertyGrid();
			}
		}
	}

}

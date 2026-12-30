// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

// Everything about the clouds in one panel, shared by the editor's cloud panel and the in-game F6 panel.
// Header only, like CloudLayerWidgets.h.

#pragma once

#include "Lux/Editor/CloudLayerWidgets.h"
#include "Lux/Editor/EditorStack.h"
#include "Lux/Editor/SelectionManager.h"
#include "Lux/ImGui/Colors.h"
#include "Lux/Renderer/Clouds/CloudRenderer.h"
#include "Lux/Renderer/Renderer.h"
#include "Lux/Renderer/SceneRenderer.h"
#include "Lux/Scene/Components.h"
#include "Lux/Scene/Entity.h"
#include "Lux/Scene/Scene.h"

#include <imgui/imgui.h>

#include <cstring>

namespace Lux {

	struct CloudEditorState
	{
		UUID Selected = 0;
		int32_t AddPreset = 0;
		int32_t Tab = 0;
	};

	// What the panel reads from the renderer, so it can also be drawn without one.
	struct CloudEditorContext
	{
		CloudRenderSettings& Settings;
		glm::mat4 Camera{ 1.0f };
		Ref<CloudRenderer> Clouds;
		float GPUTime = -1.0f; // ms; below 0 when the pass did not run
	};

	namespace CloudEditorUI {

		// The panel floats over the picture: see-through, soft white controls, amber for the one main action.
		// Call around ImGui::Begin / End.
		inline void PushPanelStyle()
		{
			const auto white = [](float alpha) { return ImVec4(1.0f, 1.0f, 1.0f, alpha); };
			const auto amber = [](float alpha) { return ImVec4(1.0f, 0.698f, 0.141f, alpha); };
			const auto ground = [](float alpha) { return ImVec4(0.047f, 0.051f, 0.059f, alpha); };
			const std::pair<ImGuiCol, ImVec4> colours[] = {
				{ ImGuiCol_WindowBg, ground(0.70f) }, { ImGuiCol_TitleBg, ground(0.82f) }, { ImGuiCol_TitleBgActive, ground(0.82f) },
				{ ImGuiCol_TitleBgCollapsed, ground(0.70f) }, { ImGuiCol_ChildBg, ImVec4(0.0f, 0.0f, 0.0f, 0.22f) },
				{ ImGuiCol_Border, white(0.09f) }, { ImGuiCol_Separator, white(0.12f) },
				{ ImGuiCol_FrameBg, white(0.07f) }, { ImGuiCol_FrameBgHovered, white(0.12f) }, { ImGuiCol_FrameBgActive, white(0.16f) },
				{ ImGuiCol_Button, white(0.11f) }, { ImGuiCol_ButtonHovered, white(0.19f) }, { ImGuiCol_ButtonActive, amber(0.55f) },
				{ ImGuiCol_Header, amber(0.22f) }, { ImGuiCol_HeaderHovered, white(0.10f) }, { ImGuiCol_HeaderActive, amber(0.34f) },
				{ ImGuiCol_ScrollbarBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f) },
			};
			for (const auto& [index, colour] : colours)
				ImGui::PushStyleColor(index, colour);
			ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 10.0f);
			ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 6.0f);
			ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 5.0f);
			ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 8.0f));
			ImGui::PushStyleVar(ImGuiStyleVar_WindowTitleAlign, ImVec2(0.5f, 0.5f));
		}

		inline void PopPanelStyle()
		{
			ImGui::PopStyleVar(5);
			ImGui::PopStyleColor(17);
		}

		// A button in a fixed colour: the amber main action, or the red one that deletes.
		inline bool ColouredButton(const char* label, ImU32 fill, ImU32 hovered, ImU32 text, const ImVec2& size = ImVec2(0.0f, 0.0f))
		{
			ImGui::PushStyleColor(ImGuiCol_Button, fill);
			ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hovered);
			ImGui::PushStyleColor(ImGuiCol_ButtonActive, hovered);
			ImGui::PushStyleColor(ImGuiCol_Text, text);
			const bool clicked = ImGui::Button(label, size);
			ImGui::PopStyleColor(4);
			return clicked;
		}

		inline bool PrimaryButton(const char* label, const ImVec2& size = ImVec2(0.0f, 0.0f))
		{
			return ColouredButton(label, Colors::Theme::accent, Colors::Theme::highlight, Colors::Theme::titlebar, size);
		}

		// Equal, centred tabs across the whole width.
		inline void Tabs(int32_t& selected)
		{
			static const char* names[] = { "Clouds", "Sky", "Rendering", "Shaders", "Water" };
			const float gap = 4.0f;
			const float width = (ImGui::GetContentRegionAvail().x - 4.0f * gap) / 5.0f;
			for (int32_t i = 0; i < 5; i++)
			{
				if (i > 0)
					ImGui::SameLine(0.0f, gap);
				const ImVec2 size(width, ImGui::GetFrameHeight() + 6.0f);
				if (selected == i)
					PrimaryButton(names[i], size);
				else if (ImGui::Button(names[i], size))
					selected = i;
			}
			ImGui::Spacing();
		}

		inline void DrawCloud(Scene& scene, Entity entity)
		{
			auto& cloud = entity.GetComponent<VolumetricCloudComponent>();
			auto& transform = entity.GetComponent<TransformComponent>();
			bool changed = false;

			ImGuiEx::BeginPropertyGrid();
			static const char* presets[] = { "Apply...", "Fair Weather", "Towering", "Stratocumulus", "Wisp", "Storm" };
			int32_t preset = 0;
			if (ImGuiEx::PropertyDropdown("Preset", presets, IM_ARRAYSIZE(presets), &preset, "Replaces the shape and material; keeps the seed and wind", false) && preset > 0)
			{
				const VolumetricCloudComponent before = cloud;
				cloud = MakeCloudPreset(static_cast<CloudPreset>(preset - 1));
				cloud.Enabled = before.Enabled;
				cloud.Shape.Seed = before.Shape.Seed;
				cloud.Wind = before.Wind;
				cloud.Fluid = before.Fluid;
				changed = true;
			}
			changed |= ImGuiEx::Property("Name", entity.Name(), "", false);
			changed |= ImGuiEx::Property("Position", transform.Translation, 1.0f, 0.0f, 0.0f, "Metres, relative to its parent", false);
			glm::vec3 degrees = glm::degrees(transform.GetRotationEuler());
			if (ImGuiEx::Property("Rotation", degrees, 0.5f, 0.0f, 0.0f, "Degrees", false))
			{
				transform.SetRotationEuler(glm::radians(degrees));
				changed = true;
			}
			changed |= ImGuiEx::Property("Scale", transform.Scale, 0.01f, 0.01f, 100.0f, "", false);

			ImGuiEx::EndPropertyGrid();
			ImGui::SeparatorText("Shape");
			ImGuiEx::BeginPropertyGrid();
			changed |= ImGuiEx::Property("Seed", cloud.Shape.Seed, 0u, 1000000u, "", false);
			changed |= ImGuiEx::Property("Ellipsoids", cloud.Shape.EllipsoidCount, 1u, MaxCloudEllipsoids, "Before the hidden ones are dropped", false);
			changed |= ImGuiEx::Property("Extents", cloud.Shape.Extents, 1.0f, 1.0f, 5000.0f, "Half size of the bounds in metres", false);
			changed |= ImGuiEx::Property("Drop Core", cloud.Shape.DropCoreEllipsoids, "Drop the ellipsoids hidden inside the others", false);
			changed |= ImGuiEx::Property("Softness", cloud.Softness, 0.005f, 0.01f, 1.0f, "Share of each ellipsoid that fades out", false);
			changed |= ImGuiEx::Property("Erosion", cloud.Erosion, 0.005f, 0.0f, 1.0f, "How much noise eats into the shape", false);
			changed |= ImGuiEx::Property("Noise Scale", cloud.NoiseScale, 1.0f, 1.0f, 5000.0f, "Metres per noise tile", false);
			changed |= ImGuiEx::Property("Wind", cloud.Wind, 0.1f, -200.0f, 200.0f, "World metres per second", false);
			ImGuiEx::EndPropertyGrid();
			ImGui::SeparatorText("Look");
			ImGuiEx::BeginPropertyGrid();
			changed |= ImGuiEx::Property("Shadow Density", cloud.ShadowDensityScale, 0.01f, 0.0f, 4.0f, "", false);
			changed |= ImGuiEx::Property("Density Scale", cloud.Material.DensityScale, 0.01f, 0.0f, 10.0f, "", false);
			changed |= ImGuiEx::PropertyColor("Scattering", cloud.Material.ScatteringColor, "", false);
			changed |= ImGuiEx::Property("Scattering Strength", cloud.Material.ScatteringStrength, 0.001f, 0.0f, 1.0f, "Per metre", false);
			changed |= ImGuiEx::PropertyColor("Absorption", cloud.Material.AbsorptionColor, "", false);
			changed |= ImGuiEx::Property("Absorption Strength", cloud.Material.AbsorptionStrength, 0.001f, 0.0f, 1.0f, "Per metre", false);
			changed |= ImGuiEx::Property("Anisotropy", cloud.Material.Anisotropy, 0.005f, -0.95f, 0.95f, "", false);
			changed |= ImGuiEx::Property("Emission", cloud.Material.Emission, 0.001f, 0.0f, 100.0f, "Radiance per metre", false);
			ImGuiEx::EndPropertyGrid();
			ImGui::SeparatorText("Simulation");
			ImGuiEx::BeginPropertyGrid();
			changed |= ImGuiEx::Property("Fluid Simulation", cloud.Fluid.Enabled, "Grow the shape with a fluid simulation, once after an edit", false);
			changed |= ImGuiEx::Property("Growth", cloud.Fluid.Growth, 0.005f, 0.0f, 1.0f, "", false);
			changed |= ImGuiEx::Property("Turbulence", cloud.Fluid.Turbulence, 0.005f, 0.0f, 1.0f, "", false);
			ImGuiEx::EndPropertyGrid();
			if (changed)
				EditorStack::Get().MarkSceneEdited("Edit Cloud");
		}

		inline void DrawCloudsTab(Scene& scene, const glm::mat4& view, CloudEditorState& state)
		{
			static const char* presets[] = { "Fair Weather", "Towering", "Stratocumulus", "Wisp", "Storm" };
			const float addWidth = 110.0f;
			ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - addWidth - ImGui::GetStyle().ItemSpacing.x);
			ImGui::Combo("##preset", &state.AddPreset, presets, IM_ARRAYSIZE(presets));
			ImGui::SameLine();
			if (PrimaryButton("Add Cloud", ImVec2(addWidth, 0.0f)))
			{
				const glm::mat4 camera = view;
				const glm::vec3 position(camera[3]);
				const glm::vec3 forward = -glm::normalize(glm::vec3(camera[2]));
				Entity entity = scene.CreateEntity("Cloud");
				entity.AddComponent<VolumetricCloudComponent>() = MakeCloudPreset(static_cast<CloudPreset>(state.AddPreset));
				glm::vec3& translation = entity.GetComponent<TransformComponent>().Translation;
				translation = position + forward * 800.0f;
				translation.y = std::max(translation.y, position.y + 200.0f);
				state.Selected = entity.GetUUID();
				EditorStack::Get().MarkSceneEdited("Add Cloud");
			}

			uint32_t count = 0;
			const glm::vec3 camera(view[3]);
			if (ImGui::BeginChild("##clouds", ImVec2(0.0f, 116.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeY))
			{
				for (auto entityID : scene.GetAllEntitiesWith<VolumetricCloudComponent>())
				{
					Entity entity{ entityID, &scene };
					auto& cloud = entity.GetComponent<VolumetricCloudComponent>();
					const UUID id = entity.GetUUID();
					ImGui::PushID(static_cast<int>(static_cast<uint32_t>(entityID)));
					if (ImGui::Checkbox("##on", &cloud.Enabled))
						EditorStack::Get().MarkSceneEdited("Toggle Cloud");
					ImGui::SameLine();
					const float away = glm::distance(camera, glm::vec3(scene.GetWorldSpaceTransformMatrix(entity)[3]));
					if (ImGui::Selectable(std::format("{}  ({:.0f} m)", entity.Name(), away).c_str(), state.Selected == id))
						state.Selected = id;
					ImGui::PopID();
					count++;
				}
			}
			if (count == 0)
				ImGui::TextDisabled("No clouds placed yet. Pick a shape and press Add Cloud.");
			ImGui::EndChild();
			ImGui::TextDisabled("%u placed, up to %u drawn", count, MaxClouds);

			Entity selected = scene.TryGetEntityWithUUID(state.Selected);
			if (!selected || !selected.HasComponent<VolumetricCloudComponent>())
				return;
			ImGui::Spacing();
			const float half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
			if (ImGui::Button("Move to Camera", ImVec2(half, 0.0f)))
			{
				selected.GetComponent<TransformComponent>().Translation = glm::vec3(view[3]) - glm::normalize(glm::vec3(view[2])) * 800.0f;
				EditorStack::Get().MarkSceneEdited("Move Cloud");
			}
			ImGui::SameLine();
			const bool remove = ColouredButton("Remove Cloud", IM_COL32(255, 122, 107, 52), IM_COL32(255, 122, 107, 100), IM_COL32(255, 160, 148, 255), ImVec2(half, 0.0f));
			if (remove)
			{
				SelectionManager::Deselect(SelectionContext::Scene, state.Selected);
				scene.DestroyEntity(selected);
				state.Selected = 0;
				EditorStack::Get().MarkSceneEdited("Remove Cloud");
				return;
			}
			DrawCloud(scene, selected);
		}

		inline void DrawSkyTab(Scene& scene)
		{
			for (auto entityID : scene.GetAllEntitiesWith<CloudLayerComponent>())
			{
				if (DrawCloudLayerSettings(Entity{ entityID, &scene }.GetComponent<CloudLayerComponent>()))
					EditorStack::Get().MarkSceneEdited("Edit Sky Clouds");
				return;
			}
			if (PrimaryButton("Add Sky Clouds", ImVec2(-FLT_MIN, 0.0f)))
				scene.CreateEntity("Environment Clouds").AddComponent<CloudLayerComponent>().Enabled = true;
		}

		inline void DrawWaterTab(Scene& scene)
		{
			bool edited = false;
			for (auto entityID : scene.GetAllEntitiesWith<WaterComponent>())
			{
				Entity entity{ entityID, &scene };
				ImGui::PushID(static_cast<int>(entityID));
				if (ImGui::CollapsingHeader(entity.Name().c_str(), ImGuiTreeNodeFlags_DefaultOpen))
				{
					auto& water = entity.GetComponent<WaterComponent>();
					edited |= ImGui::Checkbox("Enabled", &water.Enabled);
					edited |= ImGui::ColorEdit3("Deep Colour", &water.Colour.x);
					edited |= ImGui::SliderFloat("Clarity", &water.Clarity, 0.2f, 50.0f, "%.1f m", ImGuiSliderFlags_Logarithmic);
					edited |= ImGui::SliderFloat("Wave Height", &water.WaveHeight, 0.0f, 3.0f, "%.2f m", ImGuiSliderFlags_Logarithmic);
					edited |= ImGui::SliderFloat("Wave Length", &water.WaveLength, 0.5f, 100.0f, "%.1f m", ImGuiSliderFlags_Logarithmic);
					edited |= ImGui::SliderFloat("Wave Speed", &water.WaveSpeed, 0.0f, 3.0f);
					edited |= ImGui::SliderFloat("Wind", &water.WindDirection, -180.0f, 180.0f, "%.0f deg");
					edited |= ImGui::SliderFloat("Roughness", &water.Roughness, 0.0f, 1.0f);
					edited |= ImGui::SliderFloat("Shore Foam", &water.ShoreFoam, 0.0f, 2.0f, "%.2f m");
					edited |= ImGui::SliderFloat("Crest Foam", &water.CrestFoam, 0.0f, 1.0f);
					edited |= ImGui::SliderFloat("Caustics", &water.Caustics, 0.0f, 1.0f);
					if (water.Shape == WaterShape::River)
						edited |= ImGui::SliderFloat("Flow", &water.FlowSpeed, -5.0f, 5.0f, "%.1f m/s");
				}
				ImGui::PopID();
			}
			if (edited)
				EditorStack::Get().MarkSceneEdited("Edit Water");

			ImGui::SeparatorText("Quality");
			auto& quality = scene.GetPostProcessSettings().Water;
			ImGui::SliderInt("March Steps", &quality.MarchSteps, 4, 128);
			ImGui::SliderInt("Reflection Steps", &quality.ReflectionSteps, 0, 128);
			ImGui::Checkbox("Ray Traced Reflections", &quality.RayTracedReflections);
			ImGui::Checkbox("Underwater Light Shafts", &quality.LightShafts);
		}

		inline bool DrawRenderingTab(const CloudEditorContext& context)
		{
			CloudRenderSettings& settings = context.Settings;
			const CloudRenderSettings defaults;
			static const char* views[] = { "Off", "Density", "Transmittance", "Step Count", "Mean Hit Distance",
				"Light Volume Slice", "Noise Slice", "Upsample Weights" };

			// The first six belong to the Atmosphere quality category.
			bool quality = false;
			ImGuiEx::BeginPropertyGrid();
			quality |= ImGuiEx::Property("Max Steps", settings.MaxSteps, 8u, 256u, "March steps per ray", true, defaults.MaxSteps);
			quality |= ImGuiEx::Property("Octaves", settings.Octaves, 1u, 4u, "Raster multiple scattering; 1 is single scattering", true, defaults.Octaves);
			quality |= ImGuiEx::Property("Light Volume", settings.LightVolumeSize, 8u, 64u, "Voxels per side of each cloud's sunlight cache", true, defaults.LightVolumeSize);
			ImGuiEx::EndPropertyGrid();
			ImGui::SeparatorText("Distance");
			ImGuiEx::BeginPropertyGrid();
			quality |= ImGuiEx::Property("Draw Distance", settings.DrawDistance, 500.0f, 1000.0f, 200000.0f, "Metres. Clouds fade out here", true, defaults.DrawDistance);
			quality |= ImGuiEx::Property("Detail Distance", settings.DetailDistance, 250.0f, 100.0f, 200000.0f, "Metres. Past it clouds drop their finest noise and take longer strides", true, defaults.DetailDistance);
			ImGuiEx::Property("Sky Light Shading", settings.SkyLightShading, "Darker under the thick parts of sky clouds, lighter under the thin");
			ImGuiEx::Property("Rebuild over 4 Frames", settings.Reconstruction, "Sharper clouds at half resolution, one pixel in four traced each frame. Can leave trails when things move");
		quality |= ImGuiEx::Property("Clouds in Reflections", settings.SkyReflections, "Smooth surfaces reflect the clouds, and ray-traced bounce light sees them");
			ImGuiEx::EndPropertyGrid();
			ImGui::SeparatorText("Fine tuning");
			ImGuiEx::BeginPropertyGrid();
			ImGuiEx::Property("Min Step", settings.MinStep, 0.1f, 0.1f, 100.0f, "Metres", true, defaults.MinStep);
			ImGuiEx::Property("Max Step", settings.MaxStep, 0.5f, 0.1f, 500.0f, "Metres", true, defaults.MaxStep);
			ImGuiEx::Property("Far Step Scale", settings.FarStepScale, 0.0001f, 0.0f, 0.05f, "Extra step length per metre of distance", true, defaults.FarStepScale);
			ImGuiEx::Property("Denoise", settings.DenoiseStrength, 0.01f, 0.0f, 1.0f, "Spatial blur strength, 0 to 1", true, defaults.DenoiseStrength);
			ImGuiEx::Property("Octave Light", settings.OctaveContribution, 0.01f, 0.0f, 1.0f, "Light each octave keeps", true, defaults.OctaveContribution);
			ImGuiEx::Property("Octave Extinction", settings.OctaveExtinction, 0.01f, 0.0f, 1.0f, "Extinction each octave keeps", true, defaults.OctaveExtinction);
			ImGuiEx::Property("Octave Anisotropy", settings.OctaveAnisotropy, 0.01f, 0.0f, 1.0f, "Forward scattering each octave keeps", true, defaults.OctaveAnisotropy);
			ImGuiEx::PropertyDropdown("Debug View", views, IM_ARRAYSIZE(views), settings.DebugView, "Replaces the image with one value of the cloud march");
			if (settings.DebugView == CloudDebugView::LightVolumeSlice || settings.DebugView == CloudDebugView::NoiseSlice)
				ImGuiEx::PropertySlider("Slice", settings.DebugSlice, 0.0f, 1.0f, "Depth of the slice through the volume", true, 0.5f);
			ImGuiEx::EndPropertyGrid();

			settings.MaxStep = std::max(settings.MaxStep, settings.MinStep);
			if (context.GPUTime >= 0.0f)
				ImGui::TextDisabled("Clouds: GPU %.3f ms", context.GPUTime);
			return quality;
		}

		// The numbers the shaders read. "Override" freezes a block and lets every value be edited.
		inline void DrawShaderDataTab(const Scene* scene, const CloudEditorContext& context)
		{
			CloudRenderSettings& settings = context.Settings;
			const Ref<CloudRenderer>& clouds = context.Clouds;
			if (ImGui::Button("Reload Cloud Shaders", ImVec2(-FLT_MIN, 0.0f)))
			{
				const auto library = Renderer::GetShaderLibrary();
				for (const char* name : { "CloudNoiseBake", "CloudShapeBake", "CloudFluid", "CloudLightVolume", "CloudShadow",
					"VolumetricClouds", "CloudDenoise", "VolumetricCloudComposite" })
				{
					if (!library->GetShaders().contains(name))
						continue;
					Ref<Shader> shader = library->Get(name);
					shader->Reload(true);
				}
			}
			if (!clouds)
			{
				ImGui::TextDisabled("No clouds are being drawn");
				return;
			}
			ImGui::TextWrapped("Overridden values replace what the settings produce, until you turn the override off. They are not saved.");

			// Shows `count` vec4s: the override when there is one, the current values otherwise.
			const auto block = [](auto& overrides, auto key, const glm::vec4* current, const char* const* names, size_t count)
			{
				auto found = overrides.find(key);
				bool on = found != overrides.end();
				if (ImGui::Checkbox("Override", &on))
				{
					if (on)
					{
						found = overrides.emplace(key, typename std::remove_reference_t<decltype(overrides)>::mapped_type{}).first;
						std::memcpy(found->second.data(), current, count * sizeof(glm::vec4));
					}
					else
					{
						overrides.erase(found);
						found = overrides.end();
					}
				}
				for (size_t i = 0; i < count; i++)
				{
					glm::vec4 value = found != overrides.end() ? found->second[i] : current[i];
					ImGui::BeginDisabled(found == overrides.end());
					// Small values (per-metre coefficients) need a fine step, large ones (metres) a coarse one.
					const float largest = glm::max(glm::max(glm::abs(value.x), glm::abs(value.y)), glm::max(glm::abs(value.z), glm::abs(value.w)));
					if (ImGui::DragFloat4(names[i], &value.x, glm::max(largest * 0.005f, 0.001f), 0.0f, 0.0f, "%.4g") && found != overrides.end())
						found->second[i] = value;
					ImGui::EndDisabled();
				}
			};

			static const char* layerNames[] = { "altitude, thickness, cover min, max", "shape tile, detail tile, erosion, type",
				"wind offset, stretch", "wind direction", "scattering /m, anisotropy", "absorption /m, shadow" };
			const GPUCloudLayers& layers = clouds->GetLayerData();
			for (uint32_t i = 0; i < std::min(layers.Count.x, 3u); i++)
			{
				if (!ImGui::TreeNode(std::format("Sky layer {} (lowest first)", i + 1).c_str()))
					continue;
				block(settings.Raw.Layers, i, &layers.Layers[i].Shape, layerNames, 6);
				ImGui::TreePop();
			}
			if (layers.Count.x > 0 && ImGui::TreeNode("Sky weather"))
			{
				static const char* weatherNames[] = { "metres per tile, offset" };
				block(settings.Raw.Weather, 0u, &layers.Weather, weatherNames, 1);
				ImGui::TreePop();
			}

			static const char* cloudNames[] = { "extents, softness", "scattering /m, anisotropy", "absorption /m, erosion",
				"emission, noise tile", "wind offset, shadow" };
			for (const auto& [entity, data] : clouds->GetCloudData())
			{
				const Entity named = scene ? scene->TryGetEntityWithUUID(entity) : Entity{};
				if (!ImGui::TreeNode(std::format("{}##{}", named ? named.Name() : "Cloud", entity).c_str()))
					continue;
				block(settings.Raw.Clouds, entity, &data.ExtentsSoftness, cloudNames, 5);
				ImGui::Text("first ellipsoid %u, count %u, light slot %u", data.Range.x, data.Range.y, data.Range.z);
				ImGui::TreePop();
			}
		}
	}

	// The panel's content. True when a setting of the Atmosphere quality category changed.
	inline bool DrawCloudEditor(Scene* scene, const CloudEditorContext& context, CloudEditorState& state)
	{
		bool quality = false;
		CloudEditorUI::Tabs(state.Tab);
		if (ImGui::BeginChild("##cloud_page", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground))
		{
			if (state.Tab == 0 && scene)
				CloudEditorUI::DrawCloudsTab(*scene, context.Camera, state);
			else if (state.Tab == 1 && scene)
				CloudEditorUI::DrawSkyTab(*scene);
			else if (state.Tab == 2)
				quality = CloudEditorUI::DrawRenderingTab(context);
			else if (state.Tab == 3)
				CloudEditorUI::DrawShaderDataTab(scene, context);
			else if (state.Tab == 4 && scene)
				CloudEditorUI::DrawWaterTab(*scene);
		}
		ImGui::EndChild();
		return quality;
	}

	// `renderer` holds the settings; `view` is the one drawing the picture (the Game View's during Play), and may be
	// the same.
	inline void DrawCloudEditor(Scene* scene, SceneRenderer& renderer, const SceneRenderer& view, CloudEditorState& state)
	{
		const auto* profile = view.FindPassProfile("VolumetricClouds");
		const CloudEditorContext context{ renderer.GetOptions().Clouds, view.GetCameraTransform(), view.GetClouds(),
			profile && profile->Active ? profile->GPUTime : -1.0f };
		if (DrawCloudEditor(scene, context, state))
			renderer.MarkCategoryCustom(QualityCategory::Atmosphere);
	}

}

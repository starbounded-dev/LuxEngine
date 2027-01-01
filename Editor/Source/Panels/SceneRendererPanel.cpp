// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "SceneRendererPanel.h"

#include "Lux/ImGui/Colors.h"
#include "Lux/ImGui/ImGuiEx.h"
#include "Lux/ImGui/ImGuiWidgets.h"
#include "Lux/ImGui/PanelControls.h"
#include "Lux/Core/Events/KeyEvent.h"
#include "Lux/Editor/EditorStack.h"
#include "Lux/Editor/FontAwesome.h"
#include "Lux/Project/Project.h"
#include "Lux/Renderer/Renderer.h"
#include "Lux/Renderer/Shader.h"
#include "Lux/Renderer/RHI/RHIDevice.h"
#include "Lux/Renderer/RayTracing/PathTraceQuality.h"
#include "Lux/Serialization/Yaml.h"
#include "Lux/Utilities/StringUtils.h"

#include <imgui/imgui.h>
#include <imgui/imgui_internal.h>

#include <algorithm>
#include <format>
#include <string>
#include <string_view>
#include <utility>

namespace Lux {

	namespace {

		bool DrawComboProperty(const char* label, int& value, const char* const* options, int optionCount)
		{
			bool modified = false;
			ImGuiEx::PropertyLabel(label);
			ImGui::NextColumn();
			ImGui::PushItemWidth(ImGuiEx::GetPropertyItemWidth());

			const int clampedValue = std::clamp(value, 0, optionCount - 1);
			if (ImGui::BeginCombo(std::format("##{0}", label).c_str(), options[clampedValue]))
			{
				for (int i = 0; i < optionCount; i++)
				{
					const bool selected = value == i;
					if (ImGui::Selectable(options[i], selected))
					{
						value = i;
						modified = true;
					}
					if (selected)
						ImGui::SetItemDefaultFocus();
				}
				ImGui::EndCombo();
			}

			ImGui::PopItemWidth();
			ImGui::NextColumn();
			return modified;
		}

		int EffectScaleToComboIndex(SceneRendererOptions::EffectResolutionScale scale)
		{
			switch (scale)
			{
				case SceneRendererOptions::EffectResolutionScale::Full: return 0;
				case SceneRendererOptions::EffectResolutionScale::Half: return 1;
				case SceneRendererOptions::EffectResolutionScale::Quarter: return 2;
				default: return 1;
			}
		}

		SceneRendererOptions::EffectResolutionScale ComboIndexToEffectScale(int index)
		{
			switch (index)
			{
				case 0: return SceneRendererOptions::EffectResolutionScale::Full;
				case 2: return SceneRendererOptions::EffectResolutionScale::Quarter;
				case 1:
				default: return SceneRendererOptions::EffectResolutionScale::Half;
			}
		}

		bool DrawEffectScaleProperty(const char* label, SceneRendererOptions::EffectResolutionScale& scale)
		{
			const char* effectScaleLabels[] = { "100%", "50%", "25%" };
			int scaleIndex = EffectScaleToComboIndex(scale);
			if (!DrawComboProperty(label, scaleIndex, effectScaleLabels, IM_ARRAYSIZE(effectScaleLabels)))
				return false;

			scale = ComboIndexToEffectScale(scaleIndex);
			return true;
		}

		SceneRendererOptions::EffectResolutionScale ResolutionScaleFromSSRQuality(SceneRendererOptions::SSRQualityPreset quality)
		{
			switch (quality)
			{
				case SceneRendererOptions::SSRQualityPreset::Full:
					return SceneRendererOptions::EffectResolutionScale::Full;
				case SceneRendererOptions::SSRQualityPreset::QuarterDebug:
					return SceneRendererOptions::EffectResolutionScale::Quarter;
				case SceneRendererOptions::SSRQualityPreset::HalfBilateral:
				default:
					return SceneRendererOptions::EffectResolutionScale::Half;
			}
		}

		void ResetDebugViews(SceneRendererOptions& options)
		{
			options.ShowGrid = false;
			options.ShowSelectedInWireframe = false;
			options.ShowPhysicsColliders = false;
			options.PhysicsColliderMode = SceneRendererOptions::PhysicsColliderView::SelectedEntity;
			options.ShowPhysicsCollidersOnTop = false;
			options.ShowShadowCascades = false;
			options.ShowCascadeFrustums = false;
			options.ShowLightComplexity = false;
			options.ShowMaterialComplexity = false;
		}

		// ---- Revamped-panel presentation helpers -------------------------------------------------

		// True when the search box is empty or the label contains the query, ignoring ASCII case.
		bool MatchesSearch(std::string_view query, const char* label)
		{
			if (query.empty())
				return true;
			return ImStristr(label, nullptr, query.data(), query.data() + query.size()) != nullptr;
		}

		// Any of a card's row labels (or its title) match — used to hide empty cards while searching.
		bool CardHasMatch(std::string_view query, const char* title, std::initializer_list<const char*> labels)
		{
			if (query.empty())
				return true;
			if (MatchesSearch(query, title))
				return true;
			for (const char* label : labels)
			{
				if (MatchesSearch(query, label))
					return true;
			}
			return false;
		}

		// Card header + auto-sizing bordered body. Returns whether the body is open (caller renders
		// rows only when true, and always calls EndSettingsCard).
		bool BeginSettingsCard(const char* id, const char* icon, const char* title, bool& open, bool forceOpen)
		{
			ImGui::PushID(id);
			ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::ColorConvertU32ToFloat4(Colors::Theme::background));
			const bool visible = ImGui::BeginChild("##card", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AutoResizeY);
			if (!visible)
				return false;

			ImGui::SetNextItemOpen(forceOpen || open, ImGuiCond_Always);
			const std::string heading = std::format("{} {}", icon, title);
			const bool shown = ImGuiEx::BoundedCollapsingHeader(heading.c_str());
			if (!forceOpen)
				open = shown;

			return shown;
		}

		void EndSettingsCard()
		{
			ImGui::EndChild();
			ImGui::PopStyleColor();
			ImGui::PopID();
		}

		bool ToggleRow(const char* label, bool& value)
		{
			return ImGuiEx::Property(label, value, "", false);
		}

	}

	void SceneRendererPanel::EndLightingComparison()
	{
		if (!m_Context)
			return;
		auto& options = m_Context->GetOptions();
		options.PathTracerDiffHeatmap = false;
		if (m_LightingPreview.Active)
		{
			options.EnableRTGI = m_LightingPreview.RTGI;
			options.EnableLightmaps = m_LightingPreview.Lightmaps;
			options.EnableRealtimeGI = m_LightingPreview.RealtimeGI;
			m_LightingPreview = {};
		}
	}

	void SceneRendererPanel::SetContext(const Ref<SceneRenderer>& context)
	{
		if (m_Context != context)
		{
			EndLightingComparison();
			m_LastRTTimings.fill(0.0f);
		}
		m_Context = context;
		ApplyProjectSettingsToContext();
	}

	void SceneRendererPanel::OnEvent(Event& event)
	{
		if (m_IsFocused && ImGui::GetCurrentContext() && ImGui::GetIO().WantTextInput &&
			event.IsInCategory(EventCategoryKeyboard))
			event.Handled = true;
	}

	void SceneRendererPanel::OnProjectChanged(const Ref<Project>&)
	{
		m_IsFocused = false;
		m_SearchBuffer[0] = '\0';
		m_ProjectRendererSettingsDirty = false;
		m_SaveError.clear();
	}

	void SceneRendererPanel::SetDebugViewCallbacks(std::function<void()> onResetDebugViews, std::function<void()> onDebugViewsChanged)
	{
		m_OnResetDebugViews = std::move(onResetDebugViews);
		m_OnDebugViewsChanged = std::move(onDebugViewsChanged);
	}

	void SceneRendererPanel::SetDebugViewsRuntimeSuspended(bool suspended)
	{
		m_DebugViewsRuntimeSuspended = suspended;
	}

	void SceneRendererPanel::ApplyProjectSettingsToContext()
	{
		Ref<Project> project = Project::GetActive();
		if (!m_Context || !project)
			return;

		m_Context->ApplyProjectSettings(project->GetConfig().SceneRenderer);
	}

	void SceneRendererPanel::SyncProjectSettingsFromContext()
	{
		Ref<Project> project = Project::GetActive();
		if (!m_Context || !project)
			return;

		m_Context->WriteProjectSettings(project->GetConfig().SceneRenderer);
		m_ProjectRendererSettingsDirty = true;
	}

	bool SceneRendererPanel::SaveProjectRendererSettings()
	{
		Ref<Project> project = Project::GetActive();
		if (!m_Context || !project || project->GetProjectFilePath().empty())
			return false;

		SyncProjectSettingsFromContext();
		if (!Project::SaveActive(project->GetProjectFilePath()))
		{
			m_SaveError = "Could not save " + Utils::PathToUTF8(project->GetProjectFilePath()) +
						  ". Check the destination and try Save again. Your settings remain in memory.";
			return false;
		}

		m_ProjectRendererSettingsDirty = false;
		m_SaveError.clear();
		return true;
	}

	void SceneRendererPanel::OnImGuiRender(bool& isOpen)
	{
		ImGuiEx::SetNextPanelSize(360.0f, 640.0f);
		if (!ImGui::Begin("Scene Renderer", &isOpen))
		{
			m_IsFocused = false;
			ImGui::End();
			return;
		}
		m_IsFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);

		if (!m_Context)
		{
			ImGuiEx::PanelEmptyState("renderer_empty", "No renderer",
									 "Open a project to inspect its scene renderer.");
			ImGui::End();
			return;
		}

		// Shaders and pipelines compile on worker threads after the first frames. Say so while any is running, since a pass
		// that waits for its pipeline is left out of the picture until it is ready.
		{
			const uint32_t pipelines = RHIDevice::BackgroundCompileCount();
			const uint32_t shaders = ShaderCompiler::IsAvailable() && ShaderCompiler::Get().PendingRecompiles ? ShaderCompiler::Get().PendingRecompiles() : 0;
			if (pipelines + shaders > 0)
			{
				ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(Colors::Theme::textWarning));
				if (shaders > 0 && pipelines > 0)
					ImGui::TextWrapped("Compiling in the background: %u shader%s and %u pipeline%s. A pass waiting for its pipeline is skipped until it is ready.", shaders, shaders == 1 ? "" : "s", pipelines, pipelines == 1 ? "" : "s");
				else if (shaders > 0)
					ImGui::TextWrapped("Compiling %u shader%s in the background. The old version keeps drawing until the new one is ready.", shaders, shaders == 1 ? "" : "s");
				else
					ImGui::TextWrapped("Compiling %u pipeline%s in the background. A pass waiting for its pipeline is skipped until it is ready.", pipelines, pipelines == 1 ? "" : "s");
				ImGui::PopStyleColor();
				ImGui::Separator();
			}
		}

		auto& options = m_Context->GetOptions();
		auto& bloom = m_Context->GetBloomSettings();
		auto& dof = m_Context->GetDOFSettings();
		auto& ssr = m_Context->GetSSROptions();
		bool projectSettingsChanged = false;
		bool screenSpaceResourcesChanged = false;

		const Ref<Project> project = Project::GetActive();
		const bool canSave = project && !project->GetProjectFilePath().empty();
		const ImGuiEx::PanelAction actions[] = {
			{0, "Save Renderer Settings", LUX_ICON_FLOPPY_O, nullptr, canSave, false, true, false, true},
			{1, "Reset Debug Views", nullptr, nullptr, !m_DebugViewsRuntimeSuspended, false, false, true}};
		const int action = ImGuiEx::PanelActionBar("renderer_actions", actions, true);
		ImGui::SameLine();
		const char* qualityLabels[] = {"Low", "Medium", "High", "Ultra", "Cinematic", "Custom"};
		const int currentQuality = std::clamp(static_cast<int>(options.Quality), 0, 5);
		ImGui::SetNextItemWidth(-1.0f);
		const std::string qualityPreview = std::format("Raster Quality: {}", qualityLabels[currentQuality]);
		if (ImGui::BeginCombo("##renderer_quality", qualityPreview.c_str()))
		{
			for (int i = 0; i < 5; ++i)
			{
				if (ImGui::Selectable(qualityLabels[i], currentQuality == i) && currentQuality != i)
				{
					m_Context->SetQualityPreset(static_cast<QualityPreset>(i));
					projectSettingsChanged = true;
				}
			}
			ImGui::EndCombo();
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Raster renderer quality (shadows, AO, reflections, AA, textures, resolution, post). Path tracing has its own selector under Path Tracing.");
		if (action == 0)
			SaveProjectRendererSettings();
		else if (action == 1)
		{
			if (m_OnResetDebugViews)
				m_OnResetDebugViews();
			else
				ResetDebugViews(options);
		}
		if (m_ProjectRendererSettingsDirty)
			ImGuiEx::PanelMessage("Unsaved renderer settings", "Save to keep these settings in the project.");
		if (!m_SaveError.empty())
			ImGuiEx::PanelMessage("Renderer settings were not saved", m_SaveError.c_str(), true);
		ImGui::SetNextItemWidth(-1.0f);
		ImGuiEx::Widgets::SearchWidget<sizeof(m_SearchBuffer)>(m_SearchBuffer, "Search settings...");
		const std::string_view query(m_SearchBuffer);
		const bool searching = !query.empty();

		if (!ImGui::BeginChild("renderer_content", {0.0f, 0.0f}))
		{
			ImGui::EndChild();
			if (projectSettingsChanged)
				SyncProjectSettingsFromContext();
			ImGui::End();
			return;
		}
		ImGuiEx::PanelMessage("Renderer",
							  std::format("Ready: {} | View: {}x{} | Output: {}x{} | Scale: {:.0f}%",
										  m_Context->IsReady() ? "Yes" : "No", m_Context->GetViewportWidth(),
										  m_Context->GetViewportHeight(), m_Context->GetOutputViewportWidth(),
										  m_Context->GetOutputViewportHeight(),
										  m_Context->GetRenderResolutionScale() * 100.0f)
								  .c_str());
		if (!searching)
			ImGui::SetNextItemOpen(m_QualityCategoriesOpen, ImGuiCond_Always);
		const bool qualityCategoriesShown = !searching && ImGuiEx::BoundedCollapsingHeader("Quality per category");
		if (!searching)
			m_QualityCategoriesOpen = qualityCategoriesShown;
		if (qualityCategoriesShown)
		{
			const char* tierLabels[] = {"Low", "Medium", "High", "Ultra", "Cinematic", "Custom"};
			ImGuiEx::BeginPropertyGrid(2, ImGui::GetFontSize() * 14.0f, ImGui::GetFontSize() * 28.0f);
			for (uint32_t i = 0; i < static_cast<uint32_t>(QualityCategory::COUNT); ++i)
			{
				const QualityCategory category = static_cast<QualityCategory>(i);
				int tier = static_cast<int>(m_Context->GetCategoryQuality(category));
				if (!DrawComboProperty(QualityCategoryToDisplayString(category), tier, tierLabels,
									   IM_ARRAYSIZE(tierLabels)))
					continue;
				if (tier == static_cast<int>(QualityPreset::Custom))
					m_Context->MarkCategoryCustom(category);
				else
				{
					m_Context->SetCategoryQuality(category, static_cast<QualityPreset>(tier));
					m_Context->RefreshRenderResolutionScale();
					m_Context->RefreshScreenSpaceEffectResources();
				}
				projectSettingsChanged = true;
			}
			ImGuiEx::EndPropertyGrid();
		}

		auto match = [&](const char* label) { return MatchesSearch(query, label); };
		// Categories whose tier-owned values were edited by hand this frame (see SceneRenderer::Apply*Quality).
		bool editedCategories[static_cast<uint32_t>(QualityCategory::COUNT)] = {};
		auto owned = [&](QualityCategory category, bool changed)
		{
			if (changed)
				editedCategories[static_cast<uint32_t>(category)] = true;
			return changed;
		};
		auto toggle = [&](const char* label, bool& value, const char* help = "") -> bool
		{
			if (!match(label))
				return false;
			return ImGuiEx::Property(label, value, help, false);
		};

		// ---- Debug Views ---------------------------------------------------------------------
		if (CardHasMatch(query, "Debug Views", { "Show Grid", "Show Selected Wireframe", "Show Physics Colliders", "Show Shadow Cascades", "Show Cascade Frustums", "Show Light Complexity", "Show Material Complexity" }))
		{
			if (BeginSettingsCard("card_debug", LUX_ICON_EYE, "Debug Views", m_CardDebugViews, searching))
			{
				if (!searching)
					ImGuiEx::PanelMessage("Editor-only debug views",
										  m_DebugViewsRuntimeSuspended
											  ? "Suspended while Play is running (colliders excepted); restored on Stop."
											  : "Reset is available in More.");

				bool debugViewsChanged = false;
				ImGuiEx::BeginPropertyGrid(2, ImGui::GetFontSize() * 14.0f, ImGui::GetFontSize() * 28.0f);
				// Colliders stay available in Play: that is where they are checked against moving bodies.
				debugViewsChanged |= toggle("Show Physics Colliders", options.ShowPhysicsColliders);
				if (m_DebugViewsRuntimeSuspended)
					ImGui::BeginDisabled();
				debugViewsChanged |= toggle("Show Grid", options.ShowGrid);
				debugViewsChanged |= toggle("Show Grass Tiles", options.ShowGrassTiles);
				debugViewsChanged |= toggle("Show Selected Wireframe", options.ShowSelectedInWireframe);
				debugViewsChanged |= toggle("Show Shadow Cascades", options.ShowShadowCascades);
				debugViewsChanged |= toggle("Show Cascade Frustums", options.ShowCascadeFrustums);
				debugViewsChanged |= toggle("Show Light Complexity", options.ShowLightComplexity);
				debugViewsChanged |= toggle("Show Material Complexity", options.ShowMaterialComplexity);
				if (m_DebugViewsRuntimeSuspended)
					ImGui::EndDisabled();
				ImGuiEx::EndPropertyGrid();

				if (debugViewsChanged && m_OnDebugViewsChanged)
					m_OnDebugViewsChanged();
			}
			EndSettingsCard();
		}

		// ---- Quality & Performance -----------------------------------------------------------
		if (CardHasMatch(query, "Quality Performance", { "Frustum Culling", "Occlusion Culling", "Occlusion Depth Bias", "Occlusion Bounds Scale", "GPU Driven Indirect", "Mesh LODs", "LOD Crossfade", "LOD Distance Scale", "Mesh Shaders", "Merged Draws", "GPU Animated Culling", "GPU Picking", "GPU 2D Particles", "Variable Rate Shading", "Render Scale", "Scale", "Upscale Sharpness", "Fixed Render Width", "Fixed Render Height", "Dynamic Min Scale", "Dynamic Max Scale", "Target GPU ms", "Texture Mip Bias", "Distance Mip Bias", "Mip Bias Start", "Mip Bias End", "Mip Bias Max" }))
		{
			if (BeginSettingsCard("card_quality", LUX_ICON_TACHOMETER, "Quality & Performance", m_CardQuality, searching))
			{
				ImGuiEx::BeginPropertyGrid(2, ImGui::GetFontSize() * 14.0f, ImGui::GetFontSize() * 28.0f);
				projectSettingsChanged |= toggle("Frustum Culling", options.EnableFrustumCulling);
				projectSettingsChanged |= toggle("Occlusion Culling", options.EnableOcclusionCulling);
				if (options.EnableOcclusionCulling)
				{
					if (match("Occlusion Depth Bias"))
						projectSettingsChanged |= ImGuiEx::Property("Occlusion Depth Bias", options.OcclusionDepthBias, 0.0005f, 0.0f, 0.1f);
					if (match("Occlusion Bounds Scale"))
						projectSettingsChanged |= ImGuiEx::Property("Occlusion Bounds Scale", options.OcclusionBoundsScale, 0.01f, 1.0f, 2.0f);
				}
				projectSettingsChanged |= toggle("GPU Driven Indirect", options.EnableGPUDrivenRendering);
				projectSettingsChanged |= toggle("Mesh LODs", options.EnableMeshLODs);
				if (options.EnableMeshLODs)
					projectSettingsChanged |= toggle("LOD Crossfade", options.LODCrossFade, "Dithers from one level to the next just before the switch distance, instead of popping.");
				if (options.EnableMeshLODs && match("LOD Distance Scale"))
				{
					if (ImGuiEx::Property("LOD Distance Scale", options.MeshLODDistanceScale, 0.05f, 0.25f, 4.0f))
					{
						options.MeshLODDistanceScale = std::clamp(options.MeshLODDistanceScale, 0.25f, 4.0f);
						projectSettingsChanged = true;
					}
				}
				if (match("Max Draw Distance") && ImGuiEx::Property("Max Draw Distance (0 = off)", options.MaxDrawDistance, 1.0f, 0.0f, 100000.0f))
				{
					options.MaxDrawDistance = std::max(options.MaxDrawDistance, 0.0f);
					projectSettingsChanged = true;
				}
				projectSettingsChanged |= toggle("Skinned Mesh LODs", options.SkinnedMeshLODs, "Generate LODs for rigged meshes too. Applies to meshes loaded afterwards: reload the project.");
				projectSettingsChanged |= toggle("16-bit Mesh Indices", options.CompactMeshIndices, "Halves index memory for meshes whose submeshes have at most 65536 vertices. Lossless. Applies to meshes loaded afterwards: reload the project. Those meshes are left out of Merged Draws.");
				projectSettingsChanged |= toggle("Merged Draws", options.EnableMergedDraws, "Draw different meshes with one multi-draw: their geometry is copied into a shared pool (more video memory). Pays off with many distinct meshes.");
				projectSettingsChanged |= toggle("GPU Animated Culling", options.EnableGPUAnimatedCulling, "The GPU tests which animated meshes are visible and skins only those. Pays off with large crowds. Off while ray tracing is on.");
				projectSettingsChanged |= toggle("GPU Picking", options.EnableGPUPicking, "A click in the viewport reads the object under the cursor from the GPU instead of casting a ray on the CPU. Editor only.");
				projectSettingsChanged |= toggle("GPU 2D Particles", options.EnableGPU2DParticles, "2D particle systems are simulated and drawn by the GPU, like 3D ones. Pays off with many particles. Turning it on or off restarts them.");
				if (Renderer::SupportsMeshShaders())
				{
					projectSettingsChanged |= toggle("Mesh Shaders", options.EnableMeshShaders, "Draw the depth prepass, G-buffer and shadows from small culled triangle groups on compatible GPUs. Scenes with skinned meshes, and frames with merged draws, use indexed draws.");
				}
				else if (match("Mesh Shaders (Unsupported)"))
				{
					ImGui::BeginDisabled();
					bool unsupported = false;
					ToggleRow("Mesh Shaders (Unsupported)", unsupported);
					ImGui::EndDisabled();
				}
				if (Renderer::SupportsVariableRateShading())
				{
					projectSettingsChanged |= toggle("Variable Rate Shading", options.EnableVariableRateShading);
				}
				else if (match("Variable Rate Shading (Unsupported)"))
				{
					ImGui::BeginDisabled();
					bool unsupported = false;
					ToggleRow("Variable Rate Shading (Unsupported)", unsupported);
					ImGui::EndDisabled();
				}
				const char* renderScaleLabels[] = { "100%", "75%", "50%", "Dynamic", "Fixed Resolution", "Custom" };
				int renderScaleMode = static_cast<int>(options.ResolutionScaleMode);
				if (match("Render Scale") && DrawComboProperty("Render Scale", renderScaleMode, renderScaleLabels, IM_ARRAYSIZE(renderScaleLabels)))
				{
					options.ResolutionScaleMode = static_cast<SceneRendererOptions::RenderResolutionScaleMode>(renderScaleMode);
					owned(QualityCategory::ResolutionScale, true);
					m_Context->RefreshRenderResolutionScale();
					projectSettingsChanged = true;
				}
				if (options.ResolutionScaleMode == SceneRendererOptions::RenderResolutionScaleMode::Custom)
				{
					// Above 1 is supersampling.
					if (match("Scale") && ImGuiEx::Property("Scale", options.CustomRenderScale, 0.01f, 0.5f, 2.0f))
					{
						options.CustomRenderScale = std::clamp(options.CustomRenderScale, 0.5f, 2.0f);
						owned(QualityCategory::ResolutionScale, true);
						m_Context->RefreshRenderResolutionScale();
						projectSettingsChanged = true;
					}
				}
				if (match("Upscale Sharpness") && ImGuiEx::Property("Upscale Sharpness", options.UpscaleSharpness, 0.01f, 0.0f, 1.0f))
				{
					options.UpscaleSharpness = std::clamp(options.UpscaleSharpness, 0.0f, 1.0f);
					projectSettingsChanged = true;
				}
				if (options.ResolutionScaleMode == SceneRendererOptions::RenderResolutionScaleMode::FixedResolution)
				{
					int32_t fixedWidth = (int32_t)options.FixedRenderWidth;
					int32_t fixedHeight = (int32_t)options.FixedRenderHeight;
					bool fixedResolutionChanged = false;
					if (match("Fixed Render Width"))
						fixedResolutionChanged |= ImGuiEx::Property("Fixed Render Width", fixedWidth, 64, 16384);
					if (match("Fixed Render Height"))
						fixedResolutionChanged |= ImGuiEx::Property("Fixed Render Height", fixedHeight, 64, 16384);
					if (fixedResolutionChanged)
					{
						options.FixedRenderWidth = (uint32_t)std::clamp(fixedWidth, 64, 16384);
						options.FixedRenderHeight = (uint32_t)std::clamp(fixedHeight, 64, 16384);
						m_Context->RefreshRenderResolutionScale();
						projectSettingsChanged = true;
					}
					if (!searching)
					{
						// Break out of the property grid to draw the full-width preset buttons, then
						// reopen it for the remaining rows. End/Begin must stay balanced: a bare
						// Columns(1) + second BeginPropertyGrid would leak a pushed ID and two style
						// vars every frame this mode is active.
						ImGuiEx::EndPropertyGrid();
						const ImGuiEx::PanelAction presets[] = {
							{0, "1920x1080"}, {1, "2560x1440"}, {2, "1280x720"}};
						const int preset = ImGuiEx::PanelActionBar("fixed_resolution", presets);
						if (preset >= 0 && preset < 3)
						{
							const uint32_t widths[] = {1920, 2560, 1280};
							const uint32_t heights[] = {1080, 1440, 720};
							options.FixedRenderWidth = widths[preset];
							options.FixedRenderHeight = heights[preset];
							m_Context->RefreshRenderResolutionScale();
							projectSettingsChanged = true;
						}
						ImGuiEx::BeginPropertyGrid(2, ImGui::GetFontSize() * 14.0f,
												   ImGui::GetFontSize() * 28.0f);
					}
				}
				if (options.ResolutionScaleMode == SceneRendererOptions::RenderResolutionScaleMode::Dynamic)
				{
					bool dynamicScaleChanged = false;
					if (match("Dynamic Min Scale"))
						dynamicScaleChanged |= ImGuiEx::Property("Dynamic Min Scale", options.DynamicResolutionMinScale, 0.01f, 0.25f, 1.0f);
					if (match("Dynamic Max Scale"))
						dynamicScaleChanged |= ImGuiEx::Property("Dynamic Max Scale", options.DynamicResolutionMaxScale, 0.01f, 0.25f, 1.0f);
					if (match("Target GPU ms"))
						dynamicScaleChanged |= ImGuiEx::Property("Target GPU ms", options.DynamicResolutionTargetGPUTime, 0.1f, 1.0f, 100.0f);
					if (owned(QualityCategory::ResolutionScale, dynamicScaleChanged))
					{
						options.DynamicResolutionMinScale = std::clamp(options.DynamicResolutionMinScale, 0.25f, 1.0f);
						options.DynamicResolutionMaxScale = std::clamp(options.DynamicResolutionMaxScale, options.DynamicResolutionMinScale, 1.0f);
						options.DynamicResolutionScale = std::clamp(options.DynamicResolutionScale, options.DynamicResolutionMinScale, options.DynamicResolutionMaxScale);
						m_Context->RefreshRenderResolutionScale();
						projectSettingsChanged = true;
					}
				}
				if (match("Texture Mip Bias"))
					projectSettingsChanged |= owned(QualityCategory::Textures, ImGuiEx::Property("Texture Mip Bias", options.TextureMipBias, 0.05f, -4.0f, 8.0f));
				projectSettingsChanged |= owned(QualityCategory::Textures, toggle("Distance Mip Bias", options.EnableDistanceMipBias));
				if (options.EnableDistanceMipBias)
				{
					bool mipBiasChanged = false;
					if (match("Mip Bias Start"))
						mipBiasChanged |= ImGuiEx::Property("Mip Bias Start", options.DistanceMipBiasStart, 1.0f, 0.0f, 10000.0f);
					if (match("Mip Bias End"))
						mipBiasChanged |= ImGuiEx::Property("Mip Bias End", options.DistanceMipBiasEnd, 1.0f, 1.0f, 10000.0f);
					if (match("Mip Bias Max"))
						mipBiasChanged |= ImGuiEx::Property("Mip Bias Max", options.DistanceMipBiasMax, 0.05f, 0.0f, 8.0f);
					if (owned(QualityCategory::Textures, mipBiasChanged))
					{
						options.DistanceMipBiasStart = std::max(0.0f, options.DistanceMipBiasStart);
						options.DistanceMipBiasEnd = std::max(options.DistanceMipBiasStart + 1.0f, options.DistanceMipBiasEnd);
						options.DistanceMipBiasMax = std::clamp(options.DistanceMipBiasMax, 0.0f, 8.0f);
						projectSettingsChanged = true;
					}
				}
				ImGuiEx::EndPropertyGrid();
			}
			EndSettingsCard();
		}

		// ---- Screen-Space Effects ------------------------------------------------------------
		if (CardHasMatch(query, "Screen Space Effects", { "GTAO", "GTAO Bent Normals", "GTAO Visibility Bitmask", "GTAO Thickness", "GTAO Noise Passes", "GTAO Resolution", "GTAO Denoise Passes", "SSR", "SSR Quality", "Visibility MSAA", "SMAA", "SMAA Threshold", "SMAA Local Contrast", "Jump Flood Outline", "Async Compute" }))
		{
			if (BeginSettingsCard("card_ss", LUX_ICON_MAGIC, "Screen-Space Effects", m_CardScreenSpace, searching))
			{
				ImGuiEx::BeginPropertyGrid(2, ImGui::GetFontSize() * 14.0f, ImGui::GetFontSize() * 28.0f);
				bool gtaoSettingsChanged = false;
				gtaoSettingsChanged |= owned(QualityCategory::AmbientOcclusion, toggle("GTAO", options.EnableGTAO));
				gtaoSettingsChanged |= owned(QualityCategory::AmbientOcclusion, toggle("GTAO Bent Normals", options.GTAOBentNormals));
				projectSettingsChanged |= toggle("GTAO Visibility Bitmask", options.GTAOVisibilityBitmask);
				if (options.GTAOVisibilityBitmask && match("GTAO Thickness"))
					projectSettingsChanged |= ImGuiEx::Property("GTAO Thickness", options.GTAOThickness, 0.01f, 0.01f, 10.0f,
						"Assumed depth of every occluder, in metres. Thin values let light past thin objects.");
				if (match("GTAO Noise Passes"))
					projectSettingsChanged |= owned(QualityCategory::AmbientOcclusion, ImGuiEx::Property("GTAO Noise Passes", options.GTAONoisePasses, 1u, 3u));
				if (match("GTAO Resolution") && owned(QualityCategory::AmbientOcclusion, DrawEffectScaleProperty("GTAO Resolution", options.GTAOResolutionScale)))
				{
					screenSpaceResourcesChanged = true;
					projectSettingsChanged = true;
				}
				projectSettingsChanged |= gtaoSettingsChanged;
				if (match("GTAO Denoise Passes"))
					projectSettingsChanged |= owned(QualityCategory::AmbientOcclusion, ImGuiEx::Property("GTAO Denoise Passes", options.GTAODenoisePasses, 0, 8));
				gtaoSettingsChanged |= owned(QualityCategory::Reflections, toggle("SSR", options.EnableSSR));
				const char* ssrQualityLabels[] = { "Full", "Half + Bilateral Upscale", "Quarter Debug Only" };
				int ssrQuality = static_cast<int>(options.SSRQuality);
				if (match("SSR Quality") && DrawComboProperty("SSR Quality", ssrQuality, ssrQualityLabels, IM_ARRAYSIZE(ssrQualityLabels)))
				{
					options.SSRQuality = static_cast<SceneRendererOptions::SSRQualityPreset>(std::clamp(ssrQuality, 0, 2));
					owned(QualityCategory::Reflections, true);
					options.SSRResolutionScale = ResolutionScaleFromSSRQuality(options.SSRQuality);
					ssr.HalfRes = options.SSRResolutionScale != SceneRendererOptions::EffectResolutionScale::Full;
					ssr.ResolutionScale = static_cast<uint32_t>(options.SSRResolutionScale);
					screenSpaceResourcesChanged = true;
					projectSettingsChanged = true;
				}
				if (options.SSRQuality == SceneRendererOptions::SSRQualityPreset::QuarterDebug && !searching)
					ImGuiEx::PanelMessage("Quarter SSR",
										  "Debug-only; use Full or Half + Bilateral for normal rendering.");
				if (match("Visibility MSAA"))
				{
					// Only the counts this device has.
					const char* labels[] = { "Off", "2x", "4x", "8x" };
					int count = 1;
					while (count < IM_ARRAYSIZE(labels) && RHIDevice::ResolveVisibilitySamples(1u << count) == 1u << count)
						count++;
					int selection = 0;
					while (selection + 1 < count && (1u << (selection + 1)) <= options.MSAASamples)
						selection++;
					if (DrawComboProperty("Visibility MSAA", selection, labels, count))
					{
						options.MSAASamples = 1u << std::clamp(selection, 0, count - 1);
						projectSettingsChanged = true;
					}
					if (options.MSAASamples > 1)
					{
						const uint32_t actual = m_Context->GetVisibilitySamples();
						if (actual < options.MSAASamples)
							ImGuiEx::PanelMessage("Visibility MSAA fallback", actual == 1 ? "Unsupported on this device. Coverage is off." : "This device has fewer samples; it uses the most it has.");
						else
							ImGuiEx::PanelMessage("Multisampled depth", "Adds a depth pass to smooth opaque silhouettes. Shading runs once per pixel.");
					}
				}
				projectSettingsChanged |= owned(QualityCategory::AntiAliasing, toggle("SMAA", options.EnableSMAA));
				if (options.EnableSMAA)
				{
					if (match("SMAA Threshold"))
						projectSettingsChanged |= owned(QualityCategory::AntiAliasing, ImGuiEx::Property("SMAA Threshold", options.SMAAThreshold, 0.005f, 0.01f, 0.5f));
					if (match("SMAA Local Contrast"))
						projectSettingsChanged |= owned(QualityCategory::AntiAliasing, ImGuiEx::Property("SMAA Local Contrast", options.SMAALocalContrastAdaptationFactor, 0.05f, 1.0f, 8.0f));
					if (!m_Context->IsSMAAReady() && !searching)
						ImGuiEx::PanelMessage("SMAA unavailable",
											  "Lookup textures missing - see Core/vendor/smaa.", true);
				}
				projectSettingsChanged |= gtaoSettingsChanged;
				if (gtaoSettingsChanged)
					m_Context->UpdateGTAOData();
				projectSettingsChanged |= toggle("Jump Flood Outline", options.EnableJumpFlood);
				projectSettingsChanged |= toggle("Async Compute", options.EnableAsyncCompute, "Schedule light clustering alongside graphics when a compute queue is available. Check GPU time on your hardware.");
				ImGuiEx::EndPropertyGrid();
			}
			EndSettingsCard();
		}

		// ---- Shadows -------------------------------------------------------------------------
		if (CardHasMatch(query, "Shadows", { "Soft Shadows", "Shadow Culling", "Max Distance", "Distance Fade", "Active Cascades", "Split Lambda", "Near Offset", "Far Offset", "Cascade Fade", "Filter", "PCSS Cascades", "PCSS Blocker Samples", "PCSS Filter Samples", "PCF Radius", "Spot PCF Radius", "Resolution Limit" }))
		{
			if (BeginSettingsCard("card_shadows", LUX_ICON_SUN_O, "Shadows", m_CardShadows, searching))
			{
				ImGuiEx::BeginPropertyGrid(2, ImGui::GetFontSize() * 14.0f, ImGui::GetFontSize() * 28.0f);
				projectSettingsChanged |= owned(QualityCategory::Shadows, toggle("Soft Shadows", options.SoftShadows));
				projectSettingsChanged |= toggle("Shadow Culling", options.EnableShadowCulling);
				if (match("Max Distance"))
					projectSettingsChanged |= owned(QualityCategory::Shadows, ImGuiEx::Property("Max Distance", options.MaxShadowDistance, 1.0f, 1.0f, 1000.0f));
				if (match("Distance Fade"))
					projectSettingsChanged |= owned(QualityCategory::Shadows, ImGuiEx::Property("Distance Fade", options.ShadowFade, 0.25f, 0.01f, 250.0f));
				if (match("Active Cascades"))
					projectSettingsChanged |= owned(QualityCategory::Shadows, ImGuiEx::Property("Active Cascades", options.ActiveShadowCascadeCount, 1u, SceneRenderer::ShadowCascadeCount));
				if (match("Split Lambda"))
					projectSettingsChanged |= owned(QualityCategory::Shadows, ImGuiEx::Property("Split Lambda", options.ShadowCascadeSplitLambda, 0.01f, 0.0f, 1.0f));
				if (match("Near Offset"))
					projectSettingsChanged |= ImGuiEx::Property("Near Offset", options.ShadowCascadeNearPlaneOffset, 0.1f, 0.0f, 200.0f);
				if (match("Far Offset"))
					projectSettingsChanged |= ImGuiEx::Property("Far Offset", options.ShadowCascadeFarPlaneOffset, 0.5f, 0.0f, 500.0f);
				if (match("Cascade Fade"))
					projectSettingsChanged |= ImGuiEx::Property("Cascade Fade", options.ShadowCascadeTransitionFade, 0.05f, 0.0f, 25.0f);
				const char* shadowFilterLabels[] = { "Tuned PCF", "PCSS", "Hybrid" };
				int shadowFilter = static_cast<int>(options.ShadowFilter);
				if (match("Filter") && DrawComboProperty("Filter", shadowFilter, shadowFilterLabels, IM_ARRAYSIZE(shadowFilterLabels)))
				{
					options.ShadowFilter = static_cast<SceneRendererOptions::ShadowFilterMode>(std::clamp(shadowFilter, 0, 2));
					owned(QualityCategory::Shadows, true);
					projectSettingsChanged = true;
				}
				if (match("PCSS Cascades"))
					projectSettingsChanged |= owned(QualityCategory::Shadows, ImGuiEx::Property("PCSS Cascades", options.DirectionalPCSSCascadeCount, 0u, options.ActiveShadowCascadeCount));
				if (match("PCSS Blocker Samples"))
					projectSettingsChanged |= owned(QualityCategory::Shadows, ImGuiEx::Property("PCSS Blocker Samples", options.ShadowBlockerSamples, 1u, SceneRenderer::ShadowKernelSize));
				if (match("PCSS Filter Samples"))
					projectSettingsChanged |= owned(QualityCategory::Shadows, ImGuiEx::Property("PCSS Filter Samples", options.ShadowFilterSamples, 1u, SceneRenderer::ShadowKernelSize));
				if (match("PCF Radius"))
					projectSettingsChanged |= owned(QualityCategory::Shadows, ImGuiEx::Property("PCF Radius", options.ShadowPCFRadiusTexels, 0.05f, 0.25f, 8.0f));
				if (match("Spot PCF Radius"))
					projectSettingsChanged |= owned(QualityCategory::Shadows, ImGuiEx::Property("Spot PCF Radius", options.SpotShadowPCFRadiusTexels, 0.05f, 0.25f, 8.0f));
				const char* shadowResolutionLabels[] = { "1K", "2K", "4K", "8K" };
				int shadowResolution = static_cast<int>(options.ShadowResolution);
				if (match("Resolution Limit") && DrawComboProperty("Resolution Limit", shadowResolution, shadowResolutionLabels, IM_ARRAYSIZE(shadowResolutionLabels)))
				{
					options.ShadowResolution = static_cast<SceneRendererOptions::ShadowResolutionTier>(std::clamp(shadowResolution, 0, 3));
					owned(QualityCategory::Shadows, true);
					projectSettingsChanged = true;
				}
				ImGuiEx::EndPropertyGrid();
			}
			EndSettingsCard();
		}

		// ---- Path Tracing --------------------------------------------------------------------
		if (CardHasMatch(query, "Path Tracing", { "Enable Path Tracer", "Path Tracing Quality", "Fast Path Tracing", "DLSS Ray Reconstruction", "Reconstruction Preset", "Reconstruction Resolution", "Reconstruction Samples", "DLSS 5 Neural Rendering", "Uniform Environment (furnace test)", "Diff vs Raster (heat map)", "Diff Scale", "Diff Peak (HDR)", "Max Bounces", "Target Samples", "Firefly Clamp", "Pause Accumulation", "Step Sample", "Reset Accumulation", "Use Lightmaps", "Bake Quality", "Bake Lightmaps", "Diff Lightmap", "Realtime GI", "GI Rays Per Probe", "Adaptive Probe Placement", "GI Bounces", "Diff Realtime GI", "Ray-Traced GI", "RTGI Bounces", "Diff RTGI", "Power Light Sampling", "Sample Emissive Meshes", "Multiple Importance Sampling", "Adaptive Threshold", "Sample Count Heat Map", "ReSTIR DI (biased)", "Ray Sorting (experimental, slower)", "Shader Execution Reordering", "RTGI History", "ReSTIR GI Reuse (biased)", "Radiance Cascades", "Cascade Levels", "Cascade Probe Spacing", "Cascade Range", "RTGI Denoiser", "NVIDIA NRD", "Half-Resolution RTGI", "Compact BLASes", "Refit Skinned BLASes", "Refit TLAS", "Lobes (clearcoat, sheen, anisotropy)", "Glass (refraction)", "Subsurface Scattering", "Fog Density", "Fog Albedo", "Fog Anisotropy", "Fog Radius", "Fog Center", "Ray-Traced Reflections", "Reflection Roughness Cutoff", "Reflection Rays", "Adaptive Reflection Rays", "Reflection Denoiser", "Reflections Replace Sky", "Ray-Traced Shadows", "RT Translucent Shadows", "RT Caustics", "Caustic Photons", "RT Area-Light Shadows", "Area Shadow Rays", "RT Contact Shadows", "Contact Shadow Distance", "RT Ambient Occlusion", "Ambient Occlusion Radius", "Ambient Occlusion Rays", "Shadow Light Radius", "Shadow Rays", "Debug View", "Probe Spacing" }))
		{
			if (BeginSettingsCard("card_pathtracing", LUX_ICON_CUBE, "Path Tracing", m_CardPathTracing, searching))
			{
				if (RHIDevice::IsInitialized())
				{
					const auto& device = RHIDevice::GetDesc();
					ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
					ImGui::TextWrapped("%s | NRI ray tracing tier %u", device.adapterDesc.name, static_cast<unsigned>(device.tiers.rayTracing));
					ImGui::PopStyleColor();
				}
				if (!RHIDevice::SupportsRayQuery())
				{
					ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(Colors::Theme::textWarning));
					ImGui::TextWrapped("Path tracing requires GPU support for ray queries.");
					ImGui::PopStyleColor();
				}
				else if (options.EnablePathTracer && m_Context && m_Context->IsPathTracerCompiling())
				{
					ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(Colors::Theme::textWarning));
					ImGui::TextWrapped("Compiling path tracer shaders in the background (first run only, up to a minute). The viewport stays raster until they are ready.");
					ImGui::PopStyleColor();
				}
				else if (options.EnablePathTracer)
				{
					if (m_Context && m_Context->IsUsingRayReconstruction())
						ImGui::TextWrapped("DLSS Ray Reconstruction active");
					else
						ImGui::TextWrapped("Samples: %u / %u", m_Context ? m_Context->GetPathTraceSampleCount() : 0u, options.PathTracerTargetSamples);
					float mae = 0.0f, psnr = 0.0f;
					if (options.PathTracerDiffHeatmap && m_Context && m_Context->GetPathTraceDiffStats(mae, psnr))
						ImGui::TextWrapped("Diff vs raster: MAE %.4f, PSNR %.1f dB", mae, psnr);
				}
				constexpr std::array<std::pair<std::string_view, const char*>, 6> timingLabels {{
					{ "RTBLASBuild", "BLAS build" }, { "RTBLASRefit", "BLAS refit" },
					{ "RTTLASBuild", "TLAS build" }, { "RTTLASRefit", "TLAS refit" },
					{ "RTPathTrace", "Path trace" }, { "RTGITrace", "RTGI trace" }
				}};
				if (m_Context && RHIDevice::SupportsRayQuery())
				{
					for (size_t i = 0; i < timingLabels.size(); ++i)
						if (const auto* entry = m_Context->FindPassProfile(timingLabels[i].first); entry && entry->GPUTime > 0.0f)
							m_LastRTTimings[i] = entry->GPUTime;
					for (size_t i = 0; i < timingLabels.size(); ++i)
						if (m_LastRTTimings[i] > 0.0f)
							ImGui::TextWrapped("%s %.3f ms GPU", timingLabels[i].second, m_LastRTTimings[i]);
				}
				// What this card changes is saved into the scene at its end, except by the Diff buttons (debug setups).
				const SceneRayTracingSettings rayTracingBefore = options;
				bool diffSetup = false;
				const auto beginComparison = [&]()
				{
					EndLightingComparison();
					m_LightingPreview = { true, options.EnableRTGI, options.EnableLightmaps, options.EnableRealtimeGI };
					options.EnablePathTracer = true;
					options.PathTracerDiffHeatmap = true;
					diffSetup = true;
				};
				ImGuiEx::BeginPropertyGrid(2, ImGui::GetFontSize() * 14.0f, ImGui::GetFontSize() * 28.0f);
				if (const uint32_t compiling = RHIDevice::WarmingPipelineCount(); compiling > 0)
				{
					ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(Colors::Theme::textWarning));
					ImGui::TextWrapped("Compiling %u ray-tracing shader%s in the background (first use only, it can take minutes). The viewport keeps rendering; the option turns on when it is ready.", compiling, compiling == 1 ? "" : "s");
					ImGui::PopStyleColor();
				}
				bool sceneSettingsChanged = false;
				auto* pathTracing = m_Scene ? &m_Scene->GetPathTracingSettings() : nullptr;
				if (toggle("Enable Path Tracer", options.EnablePathTracer, "Trace camera rays and light bounces. Turn off to preview raster lighting, probes and baked lightmaps."))
				{
					if (!options.EnablePathTracer)
					{
						diffSetup = m_LightingPreview.Active;
						EndLightingComparison();
					}
					options.PathTracerResetCounter++;
					if (pathTracing)
					{
						pathTracing->Enabled = options.EnablePathTracer;
						sceneSettingsChanged = true;
					}
				}
				if (match("Path Tracing Quality"))
				{
					int tier = static_cast<int>(std::min(options.PathTracerQuality, PathTraceQuality::k_Custom));
					const char* tierNames[] = { "Low", "Medium", "High", "Ultra", "Cinematic", "Custom" };
					if (ImGuiEx::PropertyDropdown("Path Tracing Quality", tierNames, 6, &tier,
						"Bounces, target samples and firefly clamp as one tier. Separate from the raster Quality selector. It changes no feature toggle."))
					{
						options.PathTracerQuality = static_cast<uint32_t>(tier);
						if (tier < static_cast<int>(PathTraceQuality::k_PresetCount))
						{
							const PathTraceQuality::Values& preset = PathTraceQuality::k_Presets[tier];
							options.PathTracerMaxBounces = preset.MaxBounces;
							options.PathTracerTargetSamples = preset.TargetSamples;
							options.PathTracerFireflyClamp = preset.FireflyClamp;
						}
						options.PathTracerResetCounter++; // a new tier restarts accumulation
						if (pathTracing)
						{
							pathTracing->Quality = options.PathTracerQuality;
							pathTracing->MaxBounces = options.PathTracerMaxBounces;
							pathTracing->TargetSamples = options.PathTracerTargetSamples;
							pathTracing->FireflyClamp = options.PathTracerFireflyClamp;
							sceneSettingsChanged = true;
						}
					}
				}
				toggle("Uniform Environment (furnace test)", options.PathTracerUniformEnvironment, "Testing aid: lights the scene with a plain white sky to check that materials neither gain nor lose energy.");
				if (toggle("Diff vs Raster (heat map)", options.PathTracerDiffHeatmap, "Colours each pixel by how much the normal renderer differs from the path tracer.") && !options.PathTracerDiffHeatmap)
				{
					diffSetup = m_LightingPreview.Active;
					EndLightingComparison();
				}
				if (match("Diff Scale"))
					ImGuiEx::Property("Diff Scale", options.PathTracerDiffScale, 0.01f, 0.01f, 1.0f, "Error shown as the hottest colour of the diff heat map.");
				if (match("Diff Peak (HDR)"))
					ImGuiEx::Property("Diff Peak (HDR)", options.PathTracerDiffPeak, 0.1f, 1.0f, 64.0f, "Brightness at which the diff stops counting, so bright areas are compared too.");
				if (match("Max Bounces") && ImGuiEx::Property("Max Bounces", options.PathTracerMaxBounces, 1u, 16u, "How many times a light path can bounce. More bounces brighten indoor scenes and cost more.") && pathTracing)
				{
					pathTracing->MaxBounces = options.PathTracerMaxBounces;
					pathTracing->Quality = options.PathTracerQuality = PathTraceQuality::Match(options.PathTracerMaxBounces, options.PathTracerTargetSamples, options.PathTracerFireflyClamp);
					sceneSettingsChanged = true;
				}
				if (match("Target Samples") && ImGuiEx::Property("Target Samples", options.PathTracerTargetSamples, 1u, 65536u, "Samples per pixel after which the image is finished and stops refining.") && pathTracing)
				{
					pathTracing->TargetSamples = options.PathTracerTargetSamples;
					pathTracing->Quality = options.PathTracerQuality = PathTraceQuality::Match(options.PathTracerMaxBounces, options.PathTracerTargetSamples, options.PathTracerFireflyClamp);
					sceneSettingsChanged = true;
				}
				if (match("Firefly Clamp") && ImGuiEx::Property("Firefly Clamp", options.PathTracerFireflyClamp,
					1.0f, 0.0f, 65504.0f, "Limits the brightest channel of each HDR sample while preserving its hue. Zero disables the clamp.") && pathTracing)
				{
					pathTracing->FireflyClamp = options.PathTracerFireflyClamp;
					pathTracing->Quality = options.PathTracerQuality = PathTraceQuality::Match(options.PathTracerMaxBounces, options.PathTracerTargetSamples, options.PathTracerFireflyClamp);
					sceneSettingsChanged = true;
				}
				if (const Ref<CloudRenderer>& clouds = m_Context->GetClouds(); clouds && clouds->IsValid())
				{
					ImGui::TextWrapped("The scene has clouds, so Fast Path Tracing, Ray Reconstruction, ReSTIR DI, Ray Sorting and Shader Execution Reordering are off: they do not know about clouds yet and would smear or ignore them.");
					toggle("Cloud Wind While Path Tracing", options.Clouds.PathTraceWind, "Off keeps clouds still so the image can converge. On moves them, which restarts accumulation every frame.");
					toggle("Cloud Preview (Darker Clouds)", options.Clouds.PathTracePreview, "Only with sky cloud layers: stops each light path after fewer scatters in a cloud. Much faster, but clouds look darker than they are. Turn it off for reference and still images.");
					if (options.Clouds.PathTracePreview)
					{
						if (match("Preview Scatter Limit"))
							ImGuiEx::Property("Preview Scatter Limit", options.Clouds.PathTracePreviewScatters, 1u, 64u, "Cloud scatters per path while Cloud Preview is on. Lower is faster and darker.");
					}
					else if (match("Cloud Scatter Limit"))
						ImGuiEx::Property("Cloud Scatter Limit", options.Clouds.PathTraceMaxScatters, 1u, 1024u, "Cloud scatters per path for the full image. Path Tracing Quality sets it.");
				}
				ImGui::BeginDisabled(!options.EnablePathTracer);
				toggle("Pause Accumulation", options.PathTracerPaused, "Freezes the image as it is.");
				ImGui::EndDisabled();
				toggle("Fast Path Tracing", options.PathTracerFast, "Trace one pixel in each 4 by 4 block per frame and reconstruct the rest from geometry and previous frames. Dark areas take time to settle.");
				ImGui::BeginDisabled(!options.PathTracerFast);
				toggle("Faster Noise Filter", options.PathTracerFasterFilter, "Fast Path Tracing only. Cleans up the picture by reading half as many pixels: quicker, with a little more noise until a view settles.");
				ImGui::EndDisabled();
				if (match("DLSS Ray Reconstruction"))
				{
					ImGui::BeginDisabled(!SceneRenderer::HasRayReconstruction());
					if (ImGuiEx::Property("DLSS Ray Reconstruction", options.PathTracerReconstruction,
						"Denoises and upscales one path-traced sample per frame. Replaces Fast Path Tracing while on. Pause, debug and diff views, adaptive sampling, ReSTIR DI, sorting and SER use accumulation.", false))
					{
						options.PathTracerResetCounter++;
						if (pathTracing)
						{
							pathTracing->RayReconstruction = options.PathTracerReconstruction;
							sceneSettingsChanged = true;
						}
					}
					ImGui::EndDisabled();
				}
				if (match("Reconstruction Preset"))
				{
					// Shortcuts for the two settings below; nothing of its own is saved.
					struct Preset { uint32_t Mode, Samples; };
					constexpr Preset presets[] = { { 3, 1 }, { 1, 1 }, { 0, 4 }, { 0, 16 } };
					const char* presetNames[] = { "Performance", "Balanced", "Quality", "Still Image", "Custom" };
					int preset = 0;
					while (preset < 4 && (presets[preset].Mode != options.PathTracerReconstructionMode || presets[preset].Samples != options.PathTracerReconstructionSamples))
						++preset;
					ImGui::BeginDisabled(!SceneRenderer::HasRayReconstruction() || !options.PathTracerReconstruction);
					if (ImGuiEx::PropertyDropdown("Reconstruction Preset", presetNames, 5, &preset,
						"Performance traces at 50% and Balanced at 67%, both with 1 sample. Quality (the default) is full resolution with 4 samples. Still Image uses 16 and is slow.") && preset < 4)
					{
						options.PathTracerReconstructionMode = presets[preset].Mode;
						options.PathTracerReconstructionSamples = presets[preset].Samples;
						if (pathTracing)
						{
							pathTracing->ReconstructionMode = presets[preset].Mode;
							pathTracing->ReconstructionSamples = presets[preset].Samples;
							sceneSettingsChanged = true;
						}
					}
					ImGui::EndDisabled();
				}
				if (match("Reconstruction Resolution"))
				{
					ImGui::BeginDisabled(!SceneRenderer::HasRayReconstruction() || !options.PathTracerReconstruction);
					const char* modeNames[] = { "100%", "67%", "58%", "50%" };
					int mode = static_cast<int>(std::min(options.PathTracerReconstructionMode, 3u));
					if (ImGuiEx::PropertyDropdown("Reconstruction Resolution", modeNames, 4, &mode,
						"Resolution the path tracer traces at before upscaling. Leave Render Scale at 100%."))
					{
						options.PathTracerReconstructionMode = static_cast<uint32_t>(mode);
						if (pathTracing)
						{
							pathTracing->ReconstructionMode = options.PathTracerReconstructionMode;
							sceneSettingsChanged = true;
						}
					}
					ImGui::EndDisabled();
				}
				if (match("DLSS 5 Neural Rendering"))
				{
					// NVIDIA has published no sl.dlss_nr plugin or model (checked 2026-12-27) and lists RTX 50 only.
					ImGui::BeginDisabled();
					bool enabled = false;
					ImGuiEx::Property("DLSS 5 (unavailable)", enabled,
						"DLSS 5 neural rendering is not in this engine: NVIDIA has no public developer plugin for it yet, and lists RTX 50 Series GPUs only.", false);
					ImGui::EndDisabled();
				}
				if (match("Reconstruction Samples"))
				{
					ImGui::BeginDisabled(!SceneRenderer::HasRayReconstruction() || !options.PathTracerReconstruction);
					const char* sampleNames[] = { "1", "2", "4", "8", "16" };
					int level = 0;
					while (level < 4 && (1u << level) < options.PathTracerReconstructionSamples)
						++level;
					if (ImGuiEx::PropertyDropdown("Reconstruction Samples", sampleNames, 5, &level,
						"Light samples per traced pixel. More means less noise and flicker, and costs about that many times more tracing. For sharper edges, use Reconstruction Resolution: 100%."))
					{
						options.PathTracerReconstructionSamples = 1u << level;
						if (pathTracing)
						{
							pathTracing->ReconstructionSamples = options.PathTracerReconstructionSamples;
							sceneSettingsChanged = true;
						}
					}
					ImGui::EndDisabled();
				}
				if (sceneSettingsChanged)
					EditorStack::Get().MarkSceneEdited("Path Tracing Settings");
				toggle("Power Light Sampling", options.PathTracerPowerLightSampling, "Pick brighter lights more often to spend fewer rays on weak contributors.");
				toggle("Sample Emissive Meshes", options.PathTracerSampleEmissiveMeshes, "Include glowing triangles as direct light sources. Use MIS or ReSTIR DI.");
				toggle("Multiple Importance Sampling", options.PathTracerMIS, "Combine directions sampled from lights and materials to reduce bright outliers.");
				if (match("Adaptive Threshold"))
					ImGuiEx::Property("Adaptive Threshold", options.PathTracerAdaptiveThreshold, 0.005f, 0.0f, 0.5f, "Stops sampling pixels whose noise is below this level. Zero samples every pixel.");
				toggle("Sample Count Heat Map", options.PathTracerSampleHeatmap, "Show which pixels have received the most samples.");
				toggle("ReSTIR DI (biased)", options.PathTracerReSTIRDI, "Reuse direct light candidates across pixels and frames. Helps scenes with many lights but can bias brightness. Works with Fast Path Tracing.");
				toggle("Ray Sorting (experimental, slower)", options.PathTracerRaySort, "Group similar rays for more coherent GPU work. Sorting costs time and memory and can reduce FPS. Uses the full tracer.");
				if (RHIDevice::SupportsShaderExecutionReordering())
					toggle("Shader Execution Reordering", options.PathTracerShaderExecutionReordering, "Let supported hardware regroup divergent ray work. Gains depend on material complexity. Uses the full tracer.");
				toggle("Lobes (clearcoat, sheen, anisotropy)", options.PathTracerLobes, "Additional material responses for varnish, fabric highlights and directional reflections on brushed metal.");
				toggle("Glass (refraction)", options.PathTracerGlass, "Bend rays through transparent glass. Extra bounces may be needed to exit thick objects.");
				toggle("Subsurface Scattering", options.PathTracerSubsurface, "Scatter light below the surface of materials such as skin and wax.");
				if (match("Fog Density"))
					ImGuiEx::Property("Fog Density", options.PathTracerFogDensity, 0.01f, 0.0f, 10.0f, "Extinction per unit distance for direct lighting and ray-traced transport.");
				if (match("Fog Albedo"))
					ImGuiEx::PropertyColor("Fog Albedo", options.PathTracerFogAlbedo, "Colour of the light the fog scatters.");
				if (match("Fog Anisotropy"))
					ImGuiEx::Property("Fog Anisotropy", options.PathTracerFogAnisotropy, 0.01f, -0.95f, 0.95f, "Positive values scatter light forward, negative values back toward the source.");
				if (match("Fog Radius"))
					ImGuiEx::Property("Fog Radius", options.PathTracerFogRadius, 0.1f, 0.0f, 1000.0f, "Sphere radius in world units. Zero selects unbounded fog.");
				if (match("Fog Center"))
					ImGuiEx::Property("Fog Center", options.PathTracerFogCenter, 0.1f, 0.0f, 0.0f, "World position of the bounded fog sphere.");
				ImGuiEx::EndPropertyGrid();
				if (match("Debug View"))
				{
					static const char* views[] = { "Off", "Bounces per path", "Rays per path", "Noise estimate", "Samples per pixel" };
					int view = static_cast<int>(std::min(options.PathTracerDebugView, 4u));
					ImGui::TextUnformatted("Debug View");
					ImGui::SetNextItemWidth(-FLT_MIN);
					if (ImGui::Combo("##path_trace_debug_view", &view, views, 5))
						options.PathTracerDebugView = static_cast<uint32_t>(view);
				}
				if (match("Step Sample"))
				{
					ImGui::BeginDisabled(!options.EnablePathTracer || !options.PathTracerPaused || !m_Context ||
						m_Context->GetPathTraceSampleCount() >= options.PathTracerTargetSamples);
					if (ImGui::Button("Step Sample", ImVec2(-FLT_MIN, 0.0f)))
						options.PathTracerStepCounter++;
					ImGui::EndDisabled();
				}
				if (match("Reset Accumulation") && ImGui::Button("Reset Accumulation", ImVec2(-FLT_MIN, 0.0f)))
					options.PathTracerResetCounter++;

				ImGui::Separator();
				ImGui::TextWrapped("Ray-Traced GI");
				ImGuiEx::BeginPropertyGrid(2, ImGui::GetFontSize() * 14.0f, ImGui::GetFontSize() * 28.0f);
				auto* rayTracedGI = m_Scene ? &m_Scene->GetRayTracedGISettings() : nullptr;
				if (toggle("Ray-Traced GI", options.EnableRTGI, "Add indirect diffuse light to raster rendering by tracing rays from visible surfaces.") && rayTracedGI)
				{
					rayTracedGI->Enabled = options.EnableRTGI;
					EditorStack::Get().MarkSceneEdited("Ray-Traced GI Settings");
				}
				if (match("RTGI Bounces"))
					ImGuiEx::Property("RTGI Bounces", options.RTGIBounces, 1u, 4u, "How many times indirect light can bounce. Higher values cost more.");
				if (match("RTGI History"))
					ImGuiEx::Property("RTGI History", options.RTGIHistoryLength, 1u, 256u, "More history reduces noise but reacts more slowly to changes in lighting.");
				toggle("ReSTIR GI Reuse (biased)", options.RTGIReuse, "Reuse indirect paths across space and time. Can introduce bias or stale lighting during movement.");
				toggle("RTGI Denoiser", options.RTGIDenoiser, "Filter noisy indirect light while following surface boundaries.");
				if (match("NVIDIA NRD"))
				{
					ImGui::BeginDisabled(!SceneRenderer::HasNRDSdk());
					if (ImGuiEx::Property("NVIDIA NRD", options.RTGINRD,
						"RELAX diffuse denoises native-resolution ray-traced GI. Half-resolution and ReSTIR GI use the built-in denoiser.", false) && rayTracedGI)
					{
						rayTracedGI->UseNRD = options.RTGINRD;
						EditorStack::Get().MarkSceneEdited("Ray-Traced GI Settings");
					}
					ImGui::EndDisabled();
				}
				toggle("Half-Resolution RTGI", options.RTGIHalfResolution, "Trace at half width and height. Saves rays at the expense of fine lighting detail.");
				if (toggle("Radiance Cascades", options.RTGIRadianceCascades, "Trace nearby light densely and distant light in more directions. Enable Ray-Traced GI. Increasing probe spacing reduces work.") && rayTracedGI)
				{
					rayTracedGI->RadianceCascades = options.RTGIRadianceCascades;
					EditorStack::Get().MarkSceneEdited("Ray-Traced GI Settings");
				}
				if (options.RTGIRadianceCascades)
				{
					if (match("Cascade Levels"))
						ImGuiEx::Property("Cascade Levels", options.RTGIRadianceCascadeLevels, 2u, 6u, "Each level reaches four times further than the one below it and holds four times the directions.");
					if (match("Cascade Probe Spacing"))
						ImGuiEx::Property("Cascade Probe Spacing", options.RTGIRadianceCascadeSpacing, 2u, 32u, "Pixels between level-0 probes. Wider is cheaper and softer.");
					if (match("Cascade Range"))
						ImGuiEx::Property("Cascade Range", options.RTGIRadianceCascadeRange, 0.01f, 0.01f, 10.0f, "Length in metres of the level-0 ray interval. Replaces the ReSTIR GI and NRD traces.");
				}
				toggle("Ray-Traced Reflections", options.EnableRTReflections, "Trace reflected rays to include objects outside the camera view.");
				if (match("Reflection Roughness Cutoff"))
					ImGuiEx::Property("Reflection Roughness Cutoff", options.RTReflectionRoughnessCutoff, 0.01f, 0.0f, 1.0f, "Surfaces rougher than this use the cheaper sky and probe reflections.");
				if (match("Reflection Rays"))
					ImGuiEx::Property("Reflection Rays", options.RTReflectionRays, 1u, 16u, "Maximum rays per rough surface pixel.");
				toggle("Adaptive Reflection Rays", options.RTReflectionAdaptiveBudget, "Vary ray count with surface roughness to save work on smooth reflections.");
				toggle("Reflection Denoiser", options.RTReflectionDenoiser, "Smooth grain in rough reflections.");
				toggle("Reflections Replace Sky", options.RTReflectionReplaceEnvironment, "Use traced reflections in place of the environment reflection.");
				toggle("Ray-Traced Shadows", options.EnableRTShadows, "Test visibility toward the directional light. Increase shadow rays to reduce grain on soft edges.");
				toggle("RT Translucent Shadows", options.EnableRTTranslucentShadows, "Allow translucent objects to transmit light into shadows.");
				toggle("RT Caustics", options.EnableRTCaustics, "Trace focused light patterns produced by glass.");
				if (match("Caustic Photons"))
					ImGuiEx::Property("Caustic Photons", options.RTCausticPhotons, 4096u, 262144u, "Photons traced to draw the bright patterns glass focuses on surfaces.");
				toggle("RT Area-Light Shadows", options.EnableRTAreaLightShadows, "Sample visibility across an extended light source for soft shadows.");
				if (match("Area Shadow Rays"))
					ImGuiEx::Property("Area Shadow Rays", options.RTAreaShadowRays, 1u, 32u, "Rays per pixel for soft shadows from area lights. More is smoother and slower.");
				toggle("RT Contact Shadows", options.EnableRTContactShadows, "Trace short rays near surfaces to anchor small details.");
				if (match("Contact Shadow Distance"))
					ImGuiEx::Property("Contact Shadow Distance", options.RTContactShadowDistance, 0.01f, 0.01f, 10.0f, "Length in metres of the short contact shadow rays.");
				toggle("RT Ambient Occlusion", options.EnableRTAmbientOcclusion, "Darken crevices where nearby geometry blocks ambient light.");
				if (match("Ambient Occlusion Radius"))
					ImGuiEx::Property("Ambient Occlusion Radius", options.RTAmbientOcclusionRadius, 0.02f, 0.01f, 25.0f, "Distance within which geometry darkens a surface.");
				if (match("Ambient Occlusion Rays"))
					ImGuiEx::Property("Ambient Occlusion Rays", options.RTAmbientOcclusionRays, 1u, 16u, "Rays per pixel for ambient occlusion. More is smoother and slower.");
				if (match("Shadow Light Radius"))
					ImGuiEx::Property("Shadow Light Radius", options.RTShadowAngularRadiusDegrees, 0.05f, 0.0f, 30.0f, "Angular radius in degrees. Atmospheric Sunlight uses half the directional light's Sun Size instead.");
				if (match("Shadow Rays"))
					ImGuiEx::Property("Shadow Rays", options.RTShadowRays, 1u, 64u, "Rays per pixel for sun shadows. More is smoother and slower.");
				toggle("Compact BLASes", options.RTCompactBLAS, "Reduce memory used by per-mesh ray tracing structures at an extra build cost.");
				toggle("Refit Skinned BLASes", options.RTRefitSkinned, "Update acceleration bounds for deformed meshes without rebuilding the entire tree.");
				toggle("Refit TLAS", options.RTUpdateTLAS, "Update the scene acceleration structure as instances move.");
				ImGuiEx::EndPropertyGrid();
				if (match("Diff RTGI") && ImGui::Button("Diff RTGI", ImVec2(-FLT_MIN, 0.0f)) && m_Context)
				{
					beginComparison();
					options.EnableRTGI = true;
					options.EnableLightmaps = false;
					options.EnableRealtimeGI = false;
				}

				ImGui::Separator();
				ImGui::TextWrapped("Light Probes");
				ImGuiEx::BeginPropertyGrid(2, ImGui::GetFontSize() * 14.0f, ImGui::GetFontSize() * 28.0f);
				toggle("Realtime GI", options.EnableRealtimeGI, "Sample indirect light at points in space called probes and interpolate between them.");
				if (match("GI Rays Per Probe"))
					ImGuiEx::Property("GI Rays Per Probe", options.RealtimeGIRaysPerProbe, 8u, 128u, "A light probe is a point that stores the light arriving there. More rays make it steadier and cost more.");
				if (match("Probe Spacing"))
					ImGuiEx::Property("Probe Spacing", options.RealtimeGIProbeSpacing, 0.05f, 0.0f, 10.0f, "Distance between light probes. Zero picks it from the scene size.");
				toggle("Adaptive Probe Placement", options.RealtimeGIAdaptiveProbes, "Adjust probe positions to better capture nearby surfaces.");
				if (match("GI Bounces"))
					ImGuiEx::Property("GI Bounces", options.RealtimeGIBounces, 1u, 4u, "How many times indirect light bounces between surfaces for the probes.");
				ImGuiEx::EndPropertyGrid();
				if (match("Diff Realtime GI") && ImGui::Button("Diff Realtime GI", ImVec2(-FLT_MIN, 0.0f)) && m_Context)
				{
					beginComparison();
					options.EnableRealtimeGI = true;
					options.EnableLightmaps = false;
				}

				ImGui::Separator();
				ImGui::TextWrapped("Lightmaps");
				ImGuiEx::BeginPropertyGrid(2, ImGui::GetFontSize() * 14.0f, ImGui::GetFontSize() * 28.0f);
				toggle("Use Lightmaps", options.EnableLightmaps, "Use baked diffuse light in raster mode. Fast Path Tracing can reuse it where the live lighting agrees. Full Path Tracing stays independent.");
				const bool baking = m_Context && m_Context->IsLightmapBaking();
				struct BakeQuality { uint32_t Samples; float TexelsPerMetre; };
				constexpr BakeQuality bakeQualities[] = { { 64, 8.0f }, { 128, 16.0f }, { 512, 24.0f }, { 1024, 32.0f } };
				if (match("Bake Quality"))
				{
					const char* names[] = { "Preview", "Medium", "High", "Very High" };
					ImGui::BeginDisabled(baking);
					ImGuiEx::PropertyDropdown("Bake Quality", names, 4, &m_BakeQuality,
						"Preview: 8 texels per metre, 64 samples. Medium: 16, 128. High: 24, 512. Very High: 32, 1024. Higher takes longer; a large scene may not fit the atlas.");
					ImGui::EndDisabled();
				}
				ImGuiEx::EndPropertyGrid();
				if (match("Bake Lightmaps"))
				{
					ImGui::BeginDisabled(baking || !RHIDevice::SupportsRayQuery());
					if (ImGui::Button("Bake Lightmaps", ImVec2(-FLT_MIN, 0.0f)) && m_Context)
						m_Context->StartLightmapBake(bakeQualities[m_BakeQuality].Samples, bakeQualities[m_BakeQuality].TexelsPerMetre);
					ImGui::EndDisabled();
					if (baking)
					{
						ImGui::ProgressBar(m_Context->GetLightmapBakeProgress(), ImVec2(-FLT_MIN, 0.0f));
						if (ImGui::Button("Cancel Bake", ImVec2(-FLT_MIN, 0.0f)))
							m_Context->CancelLightmapBake();
					}
					else
						ImGui::TextWrapped("%s", m_Context && m_Context->HasLightmap() ? "Lightmap loaded" : "No lightmap for this scene");
				}
				if (!baking && m_Context && m_Context->HasLightmap() && match("Use Lightmaps") &&
					(!options.EnableLightmaps || options.EnablePathTracer) && ImGui::Button("Preview Baked Lighting", ImVec2(-FLT_MIN, 0.0f)))
				{
					diffSetup = m_LightingPreview.Active;
					EndLightingComparison();
					options.EnableLightmaps = true;
					options.EnablePathTracer = false;
					++options.PathTracerResetCounter;
					if (pathTracing && pathTracing->Enabled)
					{
						pathTracing->Enabled = false;
						sceneSettingsChanged = true;
					}
				}
				if (match("Diff Lightmap") && ImGui::Button("Diff Lightmap", ImVec2(-FLT_MIN, 0.0f)) && m_Context)
				{
					// The raster frame with the lightmap against the path-traced reference.
					beginComparison();
					options.EnableLightmaps = true;
				}
				if (m_Scene && !diffSetup)
				{
					bool changed = false;
					SceneRayTracingSettings::ForEachField([&](const char*, auto member, float, float)
					{
						if (options.*member != rayTracingBefore.*member)
						{
							m_Scene->GetRayTracingSettings().*member = options.*member;
							changed = true;
						}
					});
					if (changed)
						EditorStack::Get().MarkSceneEdited("Ray Tracing Settings");
				}
			}
			EndSettingsCard();
		}

		// ---- Post FX -------------------------------------------------------------------------
		if (CardHasMatch(query, "Post FX", { "Bloom", "Bloom Resolution", "Bloom Threshold", "Bloom Knee", "Bloom Intensity", "Bloom Dirt Intensity", "Bloom Streaks", "Bloom Streak Length", "Bloom Streak Intensity", "Bloom Streak Rotation", "Bloom Halo Intensity", "Bloom Chromatic Spread", "DOF", "DOF Resolution", "DOF Focus Distance", "DOF Blur Size", "SSR Max Steps", "SSR Brightness", "SSR Depth Tolerance" }))
		{
			if (BeginSettingsCard("card_postfx", LUX_ICON_FILM, "Post FX", m_CardPostFX, searching))
			{
				ImGuiEx::BeginPropertyGrid(2, ImGui::GetFontSize() * 14.0f, ImGui::GetFontSize() * 28.0f);
				projectSettingsChanged |= owned(QualityCategory::PostProcessing, toggle("Bloom", bloom.Enabled));
				if (match("Bloom Resolution") && owned(QualityCategory::PostProcessing, DrawEffectScaleProperty("Bloom Resolution", bloom.ResolutionScale)))
				{
					screenSpaceResourcesChanged = true;
					projectSettingsChanged = true;
				}
				if (match("Bloom Threshold"))
					projectSettingsChanged |= owned(QualityCategory::PostProcessing, ImGuiEx::Property("Bloom Threshold", bloom.Threshold, 0.01f, 0.0f, 25.0f));
				if (match("Bloom Knee"))
					projectSettingsChanged |= owned(QualityCategory::PostProcessing, ImGuiEx::Property("Bloom Knee", bloom.Knee, 0.01f, 0.0f, 1.0f));
				if (match("Bloom Intensity"))
					projectSettingsChanged |= owned(QualityCategory::PostProcessing, ImGuiEx::Property("Bloom Intensity", bloom.Intensity, 0.01f, 0.0f, 10.0f));
				if (match("Bloom Dirt Intensity"))
					projectSettingsChanged |= owned(QualityCategory::PostProcessing, ImGuiEx::Property("Bloom Dirt Intensity", bloom.DirtIntensity, 0.01f, 0.0f, 10.0f));
				if (match("Bloom Streaks"))
					projectSettingsChanged |= owned(QualityCategory::PostProcessing, ImGuiEx::Property("Bloom Streaks", bloom.StreakCount, 0u, BloomSettings::MaxStreakCount,
						"Glare streak lines through each bright point; each line makes two rays. 0 = none."));
				if (match("Bloom Streak Length"))
					projectSettingsChanged |= owned(QualityCategory::PostProcessing, ImGuiEx::Property("Bloom Streak Length", bloom.StreakLength, 0.01f, 0.0f, 4.0f));
				if (match("Bloom Streak Intensity"))
					projectSettingsChanged |= owned(QualityCategory::PostProcessing, ImGuiEx::Property("Bloom Streak Intensity", bloom.StreakIntensity, 0.01f, 0.0f, 10.0f));
				if (match("Bloom Streak Rotation"))
					projectSettingsChanged |= owned(QualityCategory::PostProcessing, ImGuiEx::Property("Bloom Streak Rotation", bloom.StreakRotation, 0.5f, -180.0f, 180.0f, "Degrees."));
				if (match("Bloom Halo Intensity"))
					projectSettingsChanged |= owned(QualityCategory::PostProcessing, ImGuiEx::Property("Bloom Halo Intensity", bloom.HaloIntensity, 0.01f, 0.0f, 10.0f));
				if (match("Bloom Chromatic Spread"))
					projectSettingsChanged |= owned(QualityCategory::PostProcessing, ImGuiEx::Property("Bloom Chromatic Spread", bloom.ChromaticSpread, 0.005f, 0.0f, 0.5f,
						"Red glare spreads this much wider than green, blue this much narrower."));
				projectSettingsChanged |= toggle("DOF", dof.Enabled);
				if (match("DOF Resolution") && owned(QualityCategory::PostProcessing, DrawEffectScaleProperty("DOF Resolution", dof.ResolutionScale)))
				{
					screenSpaceResourcesChanged = true;
					projectSettingsChanged = true;
				}
				if (match("DOF Focus Distance"))
					projectSettingsChanged |= ImGuiEx::Property("DOF Focus Distance", dof.FocusDistance, 0.1f, 0.0f, 1000.0f);
				if (match("DOF Blur Size"))
					projectSettingsChanged |= ImGuiEx::Property("DOF Blur Size", dof.BlurSize, 0.05f, 0.0f, 20.0f);
				if (match("SSR Max Steps"))
				{
					int32_t ssrMaxSteps = ssr.MaxSteps;
					if (ImGuiEx::Property("SSR Max Steps", ssrMaxSteps, 1, 256))
					{
						ssr.MaxSteps = ssrMaxSteps;
						owned(QualityCategory::Reflections, true);
						projectSettingsChanged = true;
					}
				}
				if (match("SSR Brightness"))
					projectSettingsChanged |= owned(QualityCategory::Reflections, ImGuiEx::Property("SSR Brightness", ssr.Brightness, 0.01f, 0.0f, 5.0f));
				if (match("SSR Depth Tolerance"))
					projectSettingsChanged |= owned(QualityCategory::Reflections, ImGuiEx::Property("SSR Depth Tolerance", ssr.DepthTolerance, 0.01f, 0.0f, 5.0f));
				ImGuiEx::EndPropertyGrid();
			}
			EndSettingsCard();
		}

		if (m_Scene && CardHasMatch(query, "Water", { "Enable Water", "Water March Steps", "Water Reflection Steps", "Water Ray Traced Reflections", "Water Light Shafts" }))
		{
			if (BeginSettingsCard("card_water", LUX_ICON_SUN_O, "Water", m_CardWater, searching))
			{
				auto& water = m_Scene->GetPostProcessSettings().Water;
				ImGuiEx::BeginPropertyGrid();
				toggle("Enable Water", water.Enabled);
				if (match("Water March Steps"))
					ImGuiEx::Property("Water March Steps", water.MarchSteps, 4, 128);
				if (match("Water Reflection Steps"))
					ImGuiEx::Property("Water Reflection Steps", water.ReflectionSteps, 0, 128);
				toggle("Water Ray Traced Reflections", water.RayTracedReflections);
				toggle("Water Light Shafts", water.LightShafts);
				ImGuiEx::EndPropertyGrid();
			}
			EndSettingsCard();
		}

		if (m_Scene && CardHasMatch(query, "Height Fog", { "Enable Height Fog", "Density at Reference Height", "Reference Height", "Height Falloff", "Fog Start Distance", "Fog Max Distance", "Fog Colour" }))
		{
			if (BeginSettingsCard("card_height_fog", LUX_ICON_SUN_O, "Height Fog", m_CardHeightFog, searching))
			{
				auto& fog = m_Scene->GetPostProcessSettings().HeightFog;
				ImGuiEx::BeginPropertyGrid();
				toggle("Enable Height Fog", fog.Enabled);
				if (match("Density at Reference Height"))
					ImGuiEx::Property("Density at Reference Height", fog.Density, 0.001f, 0.0f, 10.0f);
				if (match("Reference Height"))
					ImGuiEx::Property("Reference Height", fog.ReferenceHeight, 0.1f, -10000.0f, 10000.0f);
				if (match("Height Falloff"))
					ImGuiEx::Property("Height Falloff", fog.HeightFalloff, 0.01f, 0.0f, 10.0f);
				if (match("Fog Start Distance"))
					ImGuiEx::Property("Fog Start Distance", fog.StartDistance, 0.1f, 0.0f, 10000.0f);
				if (match("Fog Max Distance"))
					ImGuiEx::Property("Fog Max Distance", fog.MaxDistance, 0.1f, 0.0f, 10000.0f);
				if (match("Fog Colour"))
					ImGuiEx::PropertyColor("Fog Colour", fog.Colour);
				ImGuiEx::EndPropertyGrid();
			}
			EndSettingsCard();
		}

		if (m_Scene && CardHasMatch(query, "Volumetric Fog", { "Fog Enable Volumetric Fog", "Fog Rainbow", "Fog Map Density", "Fog Map Height", "Fog Map Falloff", "Fog Map Patch Size", "Fog Map Coverage", "Fog Map Follows Terrain", "Fog Rain Density", "Fog Rain Height", "Fog Terrain Shadows", "Fog Noise Strength", "Fog Noise Scale", "Fog Wind", "Fog Albedo", "Fog Emissive", "Fog Sun Shadows", "Fog Local Lights", "Fog Density", "Fog Reference Height", "Fog Height Falloff", "Fog Start Distance", "Fog Volume Distance", "Fog Far Distance", "Fog Anisotropy", "Fog Soft Lobe Weight", "Fog Back Scatter", "Fog Sun Intensity", "Fog Ambient Intensity", "Fog Smoothing" }))
		{
			if (BeginSettingsCard("card_volumetric_fog", LUX_ICON_SUN_O, "Volumetric Fog", m_CardVolumetricFog, searching))
			{
				auto& fog = m_Scene->GetPostProcessSettings().VolumetricFog;
				ImGuiEx::BeginPropertyGrid();
				toggle("Fog Enable Volumetric Fog", fog.Enabled);
				if (match("Fog Density"))
					ImGuiEx::Property("Fog Density", fog.Density, 0.001f, 0.0f, 10.0f);
				if (match("Fog Reference Height"))
					ImGuiEx::Property("Fog Reference Height", fog.ReferenceHeight, 0.1f, -10000.0f, 10000.0f);
				if (match("Fog Height Falloff"))
					ImGuiEx::Property("Fog Height Falloff", fog.HeightFalloff, 0.005f, 0.0f, 10.0f);
				if (match("Fog Start Distance"))
					ImGuiEx::Property("Fog Start Distance", fog.StartDistance, 0.1f, 0.0f, 10000.0f);
				if (match("Fog Volume Distance"))
					ImGuiEx::Property("Fog Volume Distance", fog.Distance, 1.0f, 10.0f, 1000.0f);
				if (match("Fog Far Distance"))
					ImGuiEx::Property("Fog Far Distance", fog.FarDistance, 10.0f, 10.0f, 100000.0f);
				if (match("Fog Anisotropy"))
					ImGuiEx::Property("Fog Anisotropy", fog.Anisotropy, 0.01f, -0.95f, 0.95f);
				if (match("Fog Soft Lobe Weight"))
					ImGuiEx::Property("Fog Soft Lobe Weight", fog.SecondOctave, 0.01f, 0.0f, 1.0f);
				if (match("Fog Back Scatter"))
					ImGuiEx::Property("Fog Back Scatter", fog.BackScatter, 0.01f, 0.0f, 1.0f);
				if (match("Fog Sun Intensity"))
					ImGuiEx::Property("Fog Sun Intensity", fog.SunIntensity, 0.05f, 0.0f, 20.0f);
				if (match("Fog Ambient Intensity"))
					ImGuiEx::Property("Fog Ambient Intensity", fog.AmbientIntensity, 0.05f, 0.0f, 20.0f);
				if (match("Fog Smoothing"))
					ImGuiEx::Property("Fog Smoothing", fog.Smoothing, 0.01f, 0.0f, 0.98f);
				if (match("Fog Albedo"))
					ImGuiEx::PropertyColor("Fog Albedo", fog.Albedo);
				if (match("Fog Emissive"))
					ImGuiEx::PropertyColor("Fog Emissive", fog.Emissive);
				if (match("Fog Map Density"))
					ImGuiEx::Property("Fog Map Density", fog.MapDensity, 0.001f, 0.0f, 10.0f);
				if (match("Fog Map Height"))
					ImGuiEx::Property("Fog Map Height", fog.MapHeight, 0.1f, -10000.0f, 10000.0f);
				if (match("Fog Map Falloff"))
					ImGuiEx::Property("Fog Map Falloff", fog.MapFalloff, 0.1f, 0.1f, 1000.0f);
				if (match("Fog Map Patch Size"))
					ImGuiEx::Property("Fog Map Patch Size", fog.MapScale, 1.0f, 1.0f, 10000.0f);
				if (match("Fog Map Coverage"))
					ImGuiEx::Property("Fog Map Coverage", fog.MapCoverage, 0.01f, 0.0f, 1.0f);
				if (match("Fog Rain Density"))
					ImGuiEx::Property("Fog Rain Density", fog.RainDensity, 0.001f, 0.0f, 1.0f);
				if (match("Fog Rain Height"))
					ImGuiEx::Property("Fog Rain Height", fog.RainHeight, 1.0f, 1.0f, 20000.0f);
				toggle("Fog Map Follows Terrain", fog.MapFollowsTerrain);
				toggle("Fog Terrain Shadows", fog.TerrainShadows);
				toggle("Fog Sky Occlusion", fog.SkyOcclusion);
				if (match("Fog Aerial Perspective"))
					ImGuiEx::Property("Fog Aerial Perspective", fog.AerialPerspective, 0.5f, 0.0f, 1000.0f);
				if (match("Fog Rainbow"))
					ImGuiEx::Property("Fog Rainbow", fog.WaterDroplets, 0.01f, 0.0f, 2.0f);
				if (match("Fog Noise Strength"))
					ImGuiEx::Property("Fog Noise Strength", fog.NoiseStrength, 0.01f, 0.0f, 1.0f);
				if (match("Fog Noise Scale"))
					ImGuiEx::Property("Fog Noise Scale", fog.NoiseScale, 0.1f, 0.05f, 1000.0f);
				if (match("Fog Wind"))
					ImGuiEx::Property("Fog Wind", fog.Wind, 0.05f, -100.0f, 100.0f);
				toggle("Fog Sun Shadows", fog.SunShadows);
				toggle("Fog Local Lights", fog.LocalLights);
				ImGuiEx::EndPropertyGrid();
			}
			EndSettingsCard();
		}

		// ---- Color Grading (scene post-processing) -------------------------------------------
		if (m_Scene && CardHasMatch(query, "Color Grading Exposure Tonemap", { "Mode", "Aperture (f-stop)", "Shutter Speed (s)", "ISO", "EV100", "Exposure Compensation", "Min EV100", "Max EV100", "Adapt Up (EV/s)", "Adapt Down (EV/s)", "Tonemap", "Gamma", "Color Filter", "Saturation", "Contrast", "White Temperature", "White Tint", "Lift", "Gamma (grade)", "Gain" }))
		{
			if (BeginSettingsCard("card_grade", LUX_ICON_PAINT_BRUSH, "Color Grading", m_CardColorGrading, searching))
			{
				PostProcessSettings& post = m_Scene->GetPostProcessSettings();

				if (!searching)
					ImGui::TextDisabled("Exposure");
				ImGuiEx::BeginPropertyGrid(2, ImGui::GetFontSize() * 14.0f, ImGui::GetFontSize() * 28.0f);
				static const char* s_ExposureModes[] = { "Manual", "Manual EV100", "Camera (physical)", "Automatic" };
				if (match("Mode"))
					ImGuiEx::PropertyDropdown("Mode", s_ExposureModes, 4, post.ExposureControl);
				if (match("Aperture (f-stop)"))
					ImGuiEx::Property("Aperture (f-stop)", post.Aperture, 0.1f, 0.5f, 64.0f);
				if (match("Shutter Speed (s)"))
					ImGuiEx::Property("Shutter Speed (s)", post.ShutterSpeed, 0.0001f, 0.0001f, 10.0f);
				if (match("ISO"))
					ImGuiEx::Property("ISO", post.ISO, 1.0f, 1.0f, 25600.0f);
				if (match("EV100"))
					ImGuiEx::Property("EV100", post.ExposureEV100, 0.05f, -10.0f, 20.0f);
				if (match("Exposure Compensation"))
					ImGuiEx::Property("Exposure Compensation", post.ExposureCompensation, 0.05f, -10.0f, 10.0f);
				ImGuiEx::EndPropertyGrid();

				if (!searching)
				{
					ImGui::Spacing();
					ImGui::TextDisabled("Auto Exposure");
				}
				ImGuiEx::BeginPropertyGrid(2, ImGui::GetFontSize() * 14.0f, ImGui::GetFontSize() * 28.0f);
				if (match("Min EV100"))
					ImGuiEx::Property("Min EV100", post.AutoMinEV100, 0.05f, -16.0f, 20.0f);
				if (match("Max EV100"))
					ImGuiEx::Property("Max EV100", post.AutoMaxEV100, 0.05f, -16.0f, 20.0f);
				if (match("Adapt Up (EV/s)"))
					ImGuiEx::Property("Adapt Up (EV/s)", post.AutoAdaptationSpeedUp, 0.05f, 0.0f, 20.0f);
				if (match("Adapt Down (EV/s)"))
					ImGuiEx::Property("Adapt Down (EV/s)", post.AutoAdaptationSpeedDown, 0.05f, 0.0f, 20.0f);
				ImGuiEx::EndPropertyGrid();

				if (!searching)
				{
					ImGui::Spacing();
					ImGui::TextDisabled("Tonemapping");
				}
				ImGuiEx::BeginPropertyGrid(2, ImGui::GetFontSize() * 14.0f, ImGui::GetFontSize() * 28.0f);
				static const char* s_TonemapOperators[] = { "ACES", "AgX", "None" };
				if (match("Tonemap"))
					ImGuiEx::PropertyDropdown("Tonemap", s_TonemapOperators, 3, post.Tonemap);
				if (match("Gamma"))
					ImGuiEx::Property("Gamma", post.Gamma, 0.01f, 1.0f, 4.0f);
				ImGuiEx::EndPropertyGrid();

				if (!searching)
				{
					ImGui::Spacing();
					ImGui::TextDisabled("Color Grading");
				}
				ImGuiEx::BeginPropertyGrid(2, ImGui::GetFontSize() * 14.0f, ImGui::GetFontSize() * 28.0f);
				if (match("Color Filter"))
					ImGuiEx::PropertyColor("Color Filter", post.ColorFilter);
				if (match("Saturation"))
					ImGuiEx::Property("Saturation", post.Saturation, 0.01f, 0.0f, 2.0f);
				if (match("Contrast"))
					ImGuiEx::Property("Contrast", post.Contrast, 0.01f, 0.0f, 2.0f);
				if (match("White Temperature"))
					ImGuiEx::Property("White Temperature", post.WhiteTemperature, 0.01f, -1.0f, 1.0f);
				if (match("White Tint"))
					ImGuiEx::Property("White Tint", post.WhiteTint, 0.01f, -1.0f, 1.0f);
				if (match("Lift"))
					ImGuiEx::Property("Lift", post.Lift, 0.01f, -1.0f, 1.0f);
				if (match("Gamma (grade)"))
					ImGuiEx::Property("Gamma (grade)", post.GradeGamma, 0.01f, 0.0f, 4.0f);
				if (match("Gain"))
					ImGuiEx::Property("Gain", post.Gain, 0.01f, 0.0f, 4.0f);
				ImGuiEx::EndPropertyGrid();
			}
			EndSettingsCard();
		}

		for (uint32_t i = 0; i < static_cast<uint32_t>(QualityCategory::COUNT); i++)
		{
			if (editedCategories[i])
				m_Context->MarkCategoryCustom(static_cast<QualityCategory>(i));
		}

		if (screenSpaceResourcesChanged)
			m_Context->RefreshScreenSpaceEffectResources();

		if (projectSettingsChanged)
			SyncProjectSettingsFromContext();

		ImGui::EndChild();
		ImGui::End();
	}

	void SceneRendererPanel::SaveState(Yaml::Writer& out) const
	{
		out << Yaml::Key << "DebugViewsOpen" << Yaml::Value << m_CardDebugViews;
		out << Yaml::Key << "QualityOpen" << Yaml::Value << m_CardQuality;
		out << Yaml::Key << "ScreenSpaceOpen" << Yaml::Value << m_CardScreenSpace;
		out << Yaml::Key << "ShadowsOpen" << Yaml::Value << m_CardShadows;
		out << Yaml::Key << "PostFXOpen" << Yaml::Value << m_CardPostFX;
		out << Yaml::Key << "ColorGradingOpen" << Yaml::Value << m_CardColorGrading;
		out << Yaml::Key << "WaterOpen" << Yaml::Value << m_CardWater;
		out << Yaml::Key << "HeightFogOpen" << Yaml::Value << m_CardHeightFog;
		out << Yaml::Key << "VolumetricFogOpen" << Yaml::Value << m_CardVolumetricFog;
		out << Yaml::Key << "QualityCategoriesOpen" << Yaml::Value << m_QualityCategoriesOpen;
	}

	void SceneRendererPanel::LoadState(const Yaml::Node& state)
	{
		m_CardDebugViews = state["DebugViewsOpen"].as<bool>(m_CardDebugViews);
		m_CardQuality = state["QualityOpen"].as<bool>(m_CardQuality);
		m_CardScreenSpace = state["ScreenSpaceOpen"].as<bool>(m_CardScreenSpace);
		m_CardShadows = state["ShadowsOpen"].as<bool>(m_CardShadows);
		m_CardPostFX = state["PostFXOpen"].as<bool>(m_CardPostFX);
		m_CardColorGrading = state["ColorGradingOpen"].as<bool>(m_CardColorGrading);
		m_CardWater = state["WaterOpen"].as<bool>(m_CardWater);
		m_CardHeightFog = state["HeightFogOpen"].as<bool>(m_CardHeightFog);
		m_CardVolumetricFog = state["VolumetricFogOpen"].as<bool>(m_CardVolumetricFog);
		m_QualityCategoriesOpen = state["QualityCategoriesOpen"].as<bool>(m_QualityCategoriesOpen);
	}


}

// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Editor/EditorPanel.h"
#include "Lux/Renderer/SceneRenderer.h"

#include <array>
#include <functional>
#include <string>
#include <vector>

namespace Lux {

	class SceneRendererPanel : public EditorPanel
	{
	public:
		SceneRendererPanel() = default;
		virtual ~SceneRendererPanel() = default;

		void EndLightingComparison();
		void SetContext(const Ref<SceneRenderer>& context);
		// The scene owns the post-processing settings (exposure model, grading, tonemap)
		// now that the per-volume system is gone, so the panel needs it to edit them.
		virtual void SetSceneContext(const Ref<Scene>& context) override { if (m_Scene != context) EndLightingComparison(); m_Scene = context; }
		void SetDebugViewCallbacks(std::function<void()> onResetDebugViews, std::function<void()> onDebugViewsChanged);
		void SetDebugViewsRuntimeSuspended(bool suspended);
		virtual void OnImGuiRender(bool& isOpen) override;
		virtual void SaveState(Yaml::Writer& out) const override;
		virtual void LoadState(const Yaml::Node& state) override;
		void OnEvent(Event& event) override;
		void OnClose() override
		{
			m_IsFocused = false;
		}
		void OnProjectChanged(const Ref<Project>& project) override;
#ifndef LUX_DIST
		static bool RunPanelSelfTests(Ref<SceneRenderer> renderer, std::vector<std::string>& failures);
#endif

	private:
		void ApplyProjectSettingsToContext();
		void SyncProjectSettingsFromContext();
		bool SaveProjectRendererSettings();

		struct LightingPreview
		{
			bool Active = false, RTGI = false, Lightmaps = false, RealtimeGI = false;
		} m_LightingPreview;

		Ref<SceneRenderer> m_Context;
		Ref<Scene> m_Scene;
		std::function<void()> m_OnResetDebugViews;
		std::function<void()> m_OnDebugViewsChanged;
		bool m_ProjectRendererSettingsDirty = false;
		bool m_DebugViewsRuntimeSuspended = false;
		bool m_IsFocused = false;
		int m_BakeQuality = 1; // shortcut: not saved, the editor starts on Medium
		std::string m_SaveError;
		std::array<float, 6> m_LastRTTimings{};

		// Revamped panel state: a live settings-search box and per-card collapse state.
		char m_SearchBuffer[128] = {};
		bool m_CardDebugViews = true;
		bool m_CardQuality = true;
		bool m_CardScreenSpace = true;
		bool m_CardShadows = false;
		bool m_CardPathTracing = false;
		bool m_CardPostFX = false;
		bool m_CardColorGrading = false;
		bool m_CardWater = false;
		bool m_CardHeightFog = false;
		bool m_CardVolumetricFog = false;
		bool m_QualityCategoriesOpen = false;
	};

}

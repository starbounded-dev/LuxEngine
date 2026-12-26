// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Editor/EditorPanel.h"
#include "Lux/ImGui/ImGuiLayer.h"
#include "Lux/Project/UserPreferences.h"
#include "Lux/Renderer/SceneRenderer.h"

#include <functional>
#include <vector>

namespace Lux {

	class ContentBrowserPanel;

	struct SettingsPage
	{
		using PageRenderFunction = std::function<void()>;

		const char* Name = "";
		PageRenderFunction RenderFunction;
	};

	class ApplicationSettingsPanel : public EditorPanel
	{
	public:
		struct EditorPreferencesBindings
		{
			bool* VSync = nullptr;
			// Frames per second to pace the main loop to when VSync is off. 0 == unlimited.
			int* TargetFrameRate = nullptr;
			// Swapchain image count. Sets the frame-rate ceiling under MAILBOX.
			int* SwapChainBufferCount = nullptr;
			// IMMEDIATE instead of MAILBOX when VSync is off.
			bool* PreferImmediatePresentMode = nullptr;
			bool* UseGizmoSnap = nullptr;
			float* TranslationSnapValue = nullptr;
			float* RotationSnapValue = nullptr;
			float* ScaleSnapValue = nullptr;
			bool* ShowBoundingBoxes = nullptr;
			bool* ShowEntityIcons = nullptr;
			bool* ShowViewportPerformanceHUD = nullptr;
			bool* ShowPhysicsColliders = nullptr;
			// The editor floor grid's colours, line widths, cell size and fade distance.
			SceneRenderer::GridSettings* Grid = nullptr;
			// ImGui gamepad navigation of the editor UI (suspended during Play), and which controller
			// drives it (empty GUID = Auto).
			bool* GamepadNavigation = nullptr;
			ImGuiGamepadInfo* GamepadNavigationDevice = nullptr;
			// Editor layout mode (Simple vs Advanced). Read through the pointer; switching modes does
			// more than flip a bool (re-docks panels), so the change is routed through the callback
			// rather than written directly.
			bool* SimpleLayout = nullptr;
			// Frosted-glass backdrops behind popups and the translucent viewport overlays.
			bool* GlassOverlays = nullptr;
			std::function<void(bool)> OnLayoutModeChanged;
			std::function<void()> OnPreferencesChanged;
		};

	public:
		ApplicationSettingsPanel(const Ref<ContentBrowserPanel>& contentBrowserPanel, EditorPreferencesBindings bindings, const Ref<UserPreferences>& userPreferences);
		virtual ~ApplicationSettingsPanel() = default;

		virtual void OnImGuiRender(bool& isOpen) override;
		void OnEvent(Event& event) override;
		void OnClose() override
		{
			m_IsFocused = false;
		}
		void SaveState(Yaml::Writer& out) const override;
		void LoadState(const Yaml::Node& state) override;
#ifndef LUX_DIST
		static bool RunSelfTests(std::vector<std::string>& failures);
#endif

	private:
		void DrawPageList();
		void DrawEditorPage();
		void DrawViewportPage();
		bool DrawGamepadDeviceList();
		void DrawContentBrowserPage();
		void DrawDiscordPage();
		void DrawShortcutsPage();

		void SaveAutoOpenMostRecentProjectSetting(bool enabled) const;
		bool LoadAutoOpenMostRecentProjectSetting() const;
		void SaveUserPreferences() const;
		void ClearRecentProjects();

	private:
		Ref<ContentBrowserPanel> m_ContentBrowserPanel;
		Ref<UserPreferences> m_UserPreferences;
		EditorPreferencesBindings m_Bindings;

		uint32_t m_CurrentPage = 0;
		float m_PageFraction = 0.25f;
		bool m_IsFocused = false;
		std::vector<SettingsPage> m_Pages;

		// Edited in the Discord page; only committed to settings when it actually changes.
		std::string m_DiscordApplicationID;
	};

}

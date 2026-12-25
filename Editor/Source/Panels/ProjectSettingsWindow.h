// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Core/Log.h"
#include "Lux/Audio/AudioEventInstance.h"
#include "Lux/Audio/AudioLegacyCleanup.h"
#include "Lux/Editor/EditorPanel.h"
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace Lux {

	namespace RuntimeExport { class RuntimeBuildJob; }

	class ProjectSettingsWindow : public EditorPanel
	{
	public:
		// The build job is EditorLayer's, shared with the export window so only one build runs.
		explicit ProjectSettingsWindow(RuntimeExport::RuntimeBuildJob& runtimeBuildJob);
		virtual ~ProjectSettingsWindow() = default;

		virtual void OnImGuiRender(bool& isOpen) override;
		virtual void OnProjectChanged(const Ref<Project>& project) override;
		virtual void OnClose() override;
		void OnEvent(Event& event) override;
		void SaveState(Yaml::Writer& out) const override;
		void LoadState(const Yaml::Node& state) override;
#ifndef LUX_DIST
		static bool RunPanelSelfTests(std::vector<std::string>& failures);
#endif
		// Applies a Lux::QualityPreset to the editor's renderer and writes the resolved values into the project.
		void SetQualityTierCallback(std::function<void(uint32_t)> callback) { m_SetQualityTier = std::move(callback); }
		void SetSceneContext(const Ref<Scene>& context) override { m_SceneContext = context; }
		// Startup-only: requires main thread, before any editor ImGui/render frame.
		static bool RunAcousticSettingsSelfTests(std::vector<std::string>& failures);

	private:
		void SyncBuffersFromProject();
		void SaveProject();

		void RenderGeneralSettings();
		void RenderRuntimeExportSettings();
		void RenderRendererSettings();
		void RenderAudioSettings();
		void RenderLegacyAudioData();
		void RemoveLegacyAudioData();
		void PreviewDialogue(const Sound& sound, AssetHandle clip, std::string id);
		void StopDialoguePreview();
		void RenderScriptingSettings();
		void RenderPhysicsSettings();
		void RenderLogSettings();
		void RenderTwoDSettings();
		void RenderInputSettings();

	private:
		RuntimeExport::RuntimeBuildJob& m_RuntimeBuildJob;
		Ref<Project> m_Project;
		Ref<Scene> m_SceneContext;
		std::function<void(uint32_t)> m_SetQualityTier;
		std::optional<AudioLegacyCleanup::ScanResult> m_LegacyScan;
		std::vector<std::string> m_LegacyErrors; // from the last Remove
		Ref<AudioEventInstance> m_DialoguePreview;
		std::string m_DialoguePreviewID;          // "<line key>/<language>" of the line playing
		AssetHandle m_DefaultScene = 0;
		AssetHandle m_RuntimeIcon = 0;
		bool m_Dirty = false;
		uint32_t m_CurrentPage = 0;
		int m_ListeningAction = -1; // Input page: the action waiting for a press
		bool m_OpenPage = true;
		bool m_IsFocused = false;

		char m_NameBuffer[256]{};
		char m_RuntimeGameNameBuffer[256]{};
		char m_RuntimeVersionBuffer[32]{};
		char m_DefaultNamespaceBuffer[256]{};
		char m_ScriptModulePathBuffer[512]{};
	};

}

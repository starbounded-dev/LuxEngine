// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Editor/CloudEditorUI.h"
#include "Lux/Editor/EditorPanel.h"
#include "Lux/Renderer/SceneRenderer.h"

namespace Lux {

	// The volumetric clouds: placed clouds, sky layers, render settings and shader data. F6 toggles it.
	class CloudDebugPanel : public EditorPanel
	{
	public:
		// `view` draws the picture being looked at (the Game View's renderer during Play); `renderer` holds the settings.
		void SetContext(const Ref<SceneRenderer>& renderer) { m_Renderer = renderer; }
		void SetViewRenderer(const Ref<SceneRenderer>& view) { m_View = view; }
		// Set during Play: keeps the clouds as they are now in the scene being edited. Empty otherwise.
		void SetKeepHandler(std::function<void()> keep) { m_Keep = std::move(keep); if (!m_Keep) m_Kept = false; }
		void OnImGuiRender(bool& isOpen) override;
		void SetSceneContext(const Ref<Scene>& scene) override { m_Scene = scene; }

	private:
		Ref<SceneRenderer> m_Renderer;
		Ref<SceneRenderer> m_View;
		Ref<Scene> m_Scene;
		CloudEditorState m_State;
		std::function<void()> m_Keep;
		bool m_Kept = false;
	};

}

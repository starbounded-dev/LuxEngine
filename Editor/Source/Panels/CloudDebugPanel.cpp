// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "CloudDebugPanel.h"

#include "Lux/ImGui/PanelControls.h"

#include <imgui/imgui.h>

namespace Lux {

	void CloudDebugPanel::OnImGuiRender(bool& isOpen)
	{
		if (!isOpen)
			return;

		ImGuiEx::SetNextPanelSize(430.0f, 640.0f);
		CloudEditorUI::PushPanelStyle();
		if (ImGui::Begin("Clouds", &isOpen))
		{
			if (!m_Renderer)
				ImGuiEx::PanelEmptyState("##clouds_renderer", "No viewport renderer", "Open a scene to edit its clouds.");
			else
				DrawCloudEditor(m_Scene.Raw(), *m_Renderer, m_View ? *m_View : *m_Renderer, m_State);
		}
		ImGui::End();
		CloudEditorUI::PopPanelStyle();
	}

}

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

		CloudEditorUI::PushPanelStyle();
		// Always floating: docked, there is no picture behind it to see through to. Placed once a session, not
		// "first use ever": the workspace has already given the window a docking entry with no size.
		const ImGuiViewport* main = ImGui::GetMainViewport();
		const ImVec2 size(std::min(430.0f, main->WorkSize.x * 0.6f), std::min(640.0f, main->WorkSize.y * 0.7f));
		ImGui::SetNextWindowSize(size, ImGuiCond_Once);
		ImGui::SetNextWindowPos(ImVec2(main->WorkPos.x + main->WorkSize.x - size.x - 30.0f, main->WorkPos.y + 130.0f), ImGuiCond_Once);
		if (ImGui::Begin("Clouds", &isOpen, ImGuiWindowFlags_NoDocking))
		{
			if (!m_Renderer)
				ImGuiEx::PanelEmptyState("##clouds_renderer", "No viewport renderer", "Open a scene to edit its clouds.");
			else
			{
				if (m_Keep)
				{
					if (CloudEditorUI::PrimaryButton("Save to Scene", ImVec2(-FLT_MIN, 0.0f)))
					{
						m_Keep();
						m_Kept = true;
					}
					ImGui::TextDisabled(m_Kept ? "Saved for when Play stops. Press again after more edits." : "Without this, changes are dropped when Play stops.");
				}
				DrawCloudEditor(m_Scene.Raw(), *m_Renderer, m_View ? *m_View : *m_Renderer, m_State);
			}
		}
		ImGui::End();
		CloudEditorUI::PopPanelStyle();
	}

}

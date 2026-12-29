// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "CloudDebugPanel.h"

#include "Lux/ImGui/PanelControls.h"
#include "Lux/Renderer/Renderer.h"

#include <imgui/imgui.h>

namespace Lux {

	void CloudDebugPanel::OnImGuiRender(bool& isOpen)
	{
		if (!isOpen)
			return;

		ImGuiEx::SetNextPanelSize(380.0f, 560.0f);
		if (!ImGui::Begin("Clouds", &isOpen))
		{
			ImGui::End();
			return;
		}

		if (!m_Renderer)
		{
			ImGuiEx::PanelEmptyState("##clouds_renderer", "No viewport renderer", "Open a scene to edit its clouds.");
		}
		else if (ImGui::BeginTabBar("##cloud_tabs"))
		{
			DrawCloudEditorTabs(m_Scene.Raw(), *m_Renderer, m_View ? *m_View : *m_Renderer, m_State);
			if (ImGui::BeginTabItem("Shaders"))
			{
				if (ImGui::Button("Reload Cloud Shaders"))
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
				ImGui::EndTabItem();
			}
			ImGui::EndTabBar();
		}

		ImGui::End();
	}

}

// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "TimelineProfilerPanel.h"

#include "../Tools/TracyViewer.h"

#include "Lux/Core/Application.h"
#include "Lux/ImGui/PanelControls.h"

#include <imgui/imgui.h>

namespace Lux {

#if LUX_ENABLE_PROFILING
	namespace {

		// The same setting as Application Settings > Tracy Profiler: both profilers record the same frames.
		void DetailedFramesCombo()
		{
			static const char* s_Options[] = { "10 detailed/s", "30 detailed/s", "60 detailed/s", "120 detailed/s", "Every frame" };
			static constexpr int s_Rates[] = { 10, 30, 60, 120, 0 };

			const int rate = static_cast<int>(ProfilerCapture::DetailedFramesPerSecond.load());
			int selected = 2;
			for (int i = 0; i < static_cast<int>(std::size(s_Rates)); i++)
			{
				if (s_Rates[i] == rate)
					selected = i;
			}

			ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10.0f);
			if (ImGui::Combo("##detailed_frames", &selected, s_Options, static_cast<int>(std::size(s_Options))))
			{
				ProfilerCapture::DetailedFramesPerSecond = static_cast<uint32_t>(s_Rates[selected]);
				auto& settings = Application::Get().GetSettings();
				settings.SetInt("Profiler.DetailedFramesPerSecond", s_Rates[selected]);
				settings.Serialize();
			}
		}

	}
#endif

	void TimelineProfilerPanel::OnImGuiRender(bool& isOpen)
	{
		ImGuiEx::SetNextPanelSize(900.0f, 500.0f);
		const bool visible = ImGui::Begin(GetWindowName(), &isOpen);
		ProfilerRecorder::SetRecording(visible && isOpen && !m_View.IsPaused());
		if (visible)
		{
#if LUX_ENABLE_PROFILING
			m_View.Draw([this]()
			{
				DetailedFramesCombo();
				ImGui::SameLine();
				OpenTracyButton();
			});
#else
			ImGui::TextDisabled("This build was made without profiling (--no-tracy).");
#endif
		}
		ImGui::End();
	}

#if LUX_ENABLE_PROFILING
	void TimelineProfilerPanel::OpenTracyButton()
	{
		const bool installing = m_TracyInstall.valid();
		if (installing && m_TracyInstall.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
		{
			m_TracyError = m_TracyInstall.get();
			if (m_TracyError.empty())
				m_TracyError = TracyViewer::Launch(TracyViewer::Find());
		}

		ImGui::BeginDisabled(m_TracyInstall.valid());
		const bool clicked = ImGui::Button(m_TracyInstall.valid() ? "Installing Tracy..." : "Open Tracy");
		ImGui::EndDisabled();
		if (clicked)
		{
			m_TracyError.clear();
			if (const auto executable = TracyViewer::Find(); !executable.empty())
				m_TracyError = TracyViewer::Launch(executable);
			else
				ImGui::OpenPopup("Install Tracy");
		}

		if (ImGui::BeginPopupModal("Install Tracy", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
		{
			const std::string version = TracyViewer::Version();
			ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
			if (TracyViewer::CanInstall())
			{
				ImGui::Text("Tracy %s is not installed. Download it from github.com/wolfpld/tracy (about 12 MB)?", version.c_str());
				const std::string folder = TracyViewer::InstallDirectory().string();
				ImGui::TextDisabled("It goes to %s", folder.c_str());
			}
			else
				ImGui::Text("Tracy %s was not found. It has no download for this system; build it with: python scripts/DevTools.py", version.c_str());
			ImGui::PopTextWrapPos();

			if (TracyViewer::CanInstall())
			{
				if (ImGui::Button("Download and open"))
				{
					m_TracyInstall = std::async(std::launch::async, &TracyViewer::Install);
					ImGui::CloseCurrentPopup();
				}
				ImGui::SameLine();
			}
			if (ImGui::Button(TracyViewer::CanInstall() ? "Cancel" : "Close"))
				ImGui::CloseCurrentPopup();
			ImGui::EndPopup();
		}

		if (!m_TracyError.empty())
		{
			ImGui::SameLine();
			ImGui::TextColored(ImVec4(0.9f, 0.4f, 0.4f, 1.0f), "%s", m_TracyError.c_str());
		}
	}
#endif

	void TimelineProfilerPanel::OnClose()
	{
		ProfilerRecorder::SetRecording(false);
	}

}

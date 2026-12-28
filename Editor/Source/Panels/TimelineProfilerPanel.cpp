// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "TimelineProfilerPanel.h"

#include "../Tools/TracyViewer.h"

#include "Lux/Core/Application.h"
#include "Lux/Editor/FontAwesome.h"
#include "Lux/ImGui/PanelControls.h"

#include "Lux/Utilities/FileSystem.h"

#include <imgui/imgui.h>

namespace Lux {

#if LUX_ENABLE_PROFILING
	namespace {

		enum Action { kRecord = 1, kOpen, kSave, kClear, kTracy };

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

	const char* TimelineProfilerPanel::GetWindowName() const
	{
		return LUX_ICON_AREA_CHART "  Timeline Profiler";
	}

	void TimelineProfilerPanel::OnImGuiRender(bool& isOpen)
	{
		ImGuiEx::SetNextPanelSize(900.0f, 500.0f);
		const bool visible = ImGui::Begin(GetWindowName(), &isOpen);
#if LUX_ENABLE_PROFILING
		// Also while hidden: a recording goes on behind another tab.
		m_Session.Update();
		if (visible)
		{
			Toolbar();
			TracyInstall();

			const std::string& error = m_Error.empty() ? m_Session.Error() : m_Error;
			if (!error.empty())
				ImGuiEx::PanelMessage("Profiler", error.c_str(), true);

			const auto state = m_Session.GetState();
			if (m_Session.HasFrames())
				m_View.Draw(m_Session);
			else if (state == TracySession::State::Connecting || state == TracySession::State::Recording)
				ImGuiEx::PanelEmptyState("##profiler_waiting", "Waiting for frames", "Connecting to the editor's Tracy client.");
			else if (state == TracySession::State::Opening)
				ImGuiEx::PanelEmptyState("##profiler_opening", "Opening capture", m_Session.Source().c_str());
			else
			{
				const ImGuiEx::PanelAction actions[] = {
					{ .ID = kRecord, .Label = "Record", .Icon = LUX_ICON_CIRCLE, .Primary = true },
					{ .ID = kOpen, .Label = "Open capture", .Icon = LUX_ICON_FOLDER_OPEN },
				};
				const int action = ImGuiEx::PanelEmptyState("##profiler_empty", "No capture",
					"Record what the editor and a running scene do, or open a .tracy file.", actions);
				if (action == kRecord)
					m_Session.Record();
				else if (action == kOpen)
				{
					if (const auto path = FileSystem::OpenFileDialog({ { "Tracy capture", "tracy" } }); !path.empty())
						m_Session.Open(path);
				}
			}
		}
#else
		if (visible)
			ImGuiEx::PanelEmptyState("##profiler_disabled", "No profiling", "This build was made without profiling (--no-tracy).");
#endif
		ImGui::End();
	}

#if LUX_ENABLE_PROFILING
	void TimelineProfilerPanel::Toolbar()
	{
		const auto state = m_Session.GetState();
		const bool recording = state == TracySession::State::Connecting || state == TracySession::State::Recording;
		const bool busy = state == TracySession::State::Stopping || state == TracySession::State::Opening;
		const ImGuiEx::PanelAction actions[] = {
			{ .ID = kRecord, .Label = recording ? "Stop" : "Record", .Icon = recording ? LUX_ICON_STOP : LUX_ICON_CIRCLE,
				.Enabled = !busy, .Selected = recording, .Primary = true },
			{ .ID = kOpen, .Label = "Open", .Icon = LUX_ICON_FOLDER_OPEN, .Enabled = !busy && !recording },
			{ .ID = kSave, .Label = "Save", .Icon = LUX_ICON_FLOPPY_O, .Enabled = state == TracySession::State::Stopped },
			{ .ID = kClear, .Label = "Clear", .Icon = LUX_ICON_TRASH, .Enabled = !busy && state != TracySession::State::Empty },
			{ .ID = kTracy, .Label = m_TracyInstall.valid() ? "Installing Tracy..." : "Open Tracy", .Icon = LUX_ICON_EXTERNAL_LINK,
				.Enabled = !m_TracyInstall.valid() },
		};
		const int action = ImGuiEx::PanelActionBar("##profiler_actions", actions, true);
		if (action > 0)
			m_Error.clear();
		switch (action)
		{
			case kRecord:
				if (recording)
					m_Session.Stop();
				else
					m_Session.Record();
				break;
			case kOpen:
				if (const auto path = FileSystem::OpenFileDialog({ { "Tracy capture", "tracy" } }); !path.empty())
					m_Session.Open(path);
				break;
			case kSave:
				if (const auto path = FileSystem::SaveFileDialog({ { "Tracy capture", "tracy" } }); !path.empty())
					m_Error = m_Session.Save(path);
				break;
			case kClear:
				m_Session.Clear();
				break;
			case kTracy:
				OpenTracy();
				break;
			default:
				break;
		}
		ImGui::SameLine();
		DetailedFramesCombo();
	}

	void TimelineProfilerPanel::OpenTracy()
	{
		if (const auto executable = TracyViewer::Find(); !executable.empty())
		{
			// Tracy serves one viewer at a time: hand it over, keeping what was recorded here.
			m_Session.Stop();
			m_Error = TracyViewer::Launch(executable);
		}
		else
			ImGui::OpenPopup("Install Tracy");
	}

	void TimelineProfilerPanel::TracyInstall()
	{
		if (m_TracyInstall.valid() && m_TracyInstall.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
		{
			m_Error = m_TracyInstall.get();
			if (m_Error.empty())
				OpenTracy();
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
	}
#endif

	void TimelineProfilerPanel::OnClose()
	{
		m_Session.Stop();
	}

}

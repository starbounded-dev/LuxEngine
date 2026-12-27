// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "TimelineProfilerPanel.h"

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
			m_View.Draw(DetailedFramesCombo);
#else
			ImGui::TextDisabled("This build was made without profiling (--no-tracy).");
#endif
		}
		ImGui::End();
	}

	void TimelineProfilerPanel::OnClose()
	{
		ProfilerRecorder::SetRecording(false);
	}

}

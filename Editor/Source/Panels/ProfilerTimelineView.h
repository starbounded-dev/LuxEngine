// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Debug/ProfilerAnalysis.h"

#include <functional>
#include <optional>
#include <string>

namespace Lux {

	// Draws what ProfilerRecorder holds, the way the Tracy client does: a strip of frame times, a
	// zoomable timeline of one frame, a flame graph and a statistics table. Needs only Dear ImGui.
	class ProfilerTimelineView
	{
	public:
		// Draws into the current window. `toolbarExtra` is appended to the toolbar row.
		void Draw(const std::function<void()>& toolbarExtra = {});
		bool IsPaused() const { return m_Paused; }

	private:
		enum class Range { SelectedFrame, RecentFrames, AllFrames };

		void Toolbar(const std::function<void()>& toolbarExtra);
		void FrameStrip(const ProfilerRecorder::History& history);
		void Timeline(const ProfilerRecorder::History& history);
		void FlameGraph(const ProfilerRecorder::History& history);
		void Statistics(const ProfilerRecorder::History& history);
		void UpdateShownFrame(const ProfilerRecorder::History& history);
		void RangeCombo();
		void UpdateSummary(const ProfilerRecorder::History& history);

		bool m_Paused = false;
		std::optional<uint64_t> m_SelectedFrame; // Frame::Index; empty follows the newest
		ProfilerRecorder::Frame m_Shown;          // a copy, so trimming cannot pull it away
		double m_NextRefresh = 0.0;

		// Timeline view, in nanoseconds from the shown frame's start.
		double m_ViewStart = 0.0;
		double m_ViewSpan = 0.0; // 0 fits the frame

		Range m_Range = Range::RecentFrames;
		ProfilerAnalysis::Summary m_Summary;
		uint64_t m_SummaryKey = 0;
		double m_NextSummary = 0.0;
		std::string m_Filter;
	};

}

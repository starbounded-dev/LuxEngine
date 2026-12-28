// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "../Tools/TracySession.h"

#include <optional>
#include <string>

namespace Lux {

	// Draws the capture a TracySession holds, the way the Tracy client does: a strip of frame times, a
	// zoomable timeline of one frame, a flame graph and a statistics table.
	class ProfilerTimelineView
	{
	public:
		// Draws into the current window. The session must have frames.
		void Draw(const TracySession& session);

	private:
		enum class Range { SelectedFrame, RecentFrames, AllFrames };

		void Header(const TracySession& session);
		void FrameStrip(const TracySession& session);
		void Timeline(const TracySession& session);
		void FlameGraph(const TracySession& session);
		void Statistics(const TracySession& session);
		void UpdateShownFrame(const TracySession& session);
		void RangeCombo();
		void UpdateSummary(const TracySession& session);

		std::optional<size_t> m_SelectedFrame; // empty follows the newest
		ProfilerData::Frame m_Shown;
		uint32_t m_Generation = 0; // the capture m_Shown came from
		float m_StripStart = 0.0f; // first frame drawn in the strip, when not following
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

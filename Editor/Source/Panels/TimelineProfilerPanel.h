// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Editor/EditorPanel.h"
#include "ProfilerTimelineView.h"

namespace Lux {

	// The engine's zones drawn inside the editor, so reading them needs no separate Tracy program.
	// Records only while this window is visible and not paused.
	class TimelineProfilerPanel : public EditorPanel
	{
	public:
		const char* GetWindowName() const override { return "Timeline Profiler"; }
		void OnImGuiRender(bool& isOpen) override;
		void OnClose() override;

	private:
		ProfilerTimelineView m_View;
	};

}

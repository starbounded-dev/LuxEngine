// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Editor/EditorPanel.h"
#include "ProfilerTimelineView.h"
#include "../Tools/TracySession.h"

#include <future>
#include <string>
#include <vector>

namespace Lux {

	// The engine's zones drawn inside the editor, so reading them needs no separate Tracy program.
	// Records on demand, and saves and opens the same captures as Tracy.
	class TimelineProfilerPanel : public EditorPanel
	{
	public:
		const char* GetWindowName() const override;
		void OnImGuiRender(bool& isOpen) override;
		void OnClose() override;

	private:
		void Toolbar();
		// Starts the real Tracy program, or offers to install it.
		void OpenTracy();
		// Follows the install and draws the offer.
		void TracyInstall();

		TracySession m_Session;
		ProfilerTimelineView m_View;
		std::future<std::string> m_TracyInstall; // an error, or empty when it worked
		std::string m_Error;
	};

}

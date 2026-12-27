// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Editor/EditorPanel.h"
#include "Lux/Renderer/SceneRenderer.h"
#include "Lux/ImGui/DiagnosticPlot.h"

#include <utility>
#include <vector>

namespace Lux {

	// Consolidated in-editor performance view. Pure visualization over data the engine already
	// collects: Application's per-frame CPU timers + named profiler zones, and SceneRenderer's
	// per-pass CPU/GPU profiles. No engine instrumentation lives here — see Application.h
	// (PerformanceTimers / GetProfilerPreviousFrameData) and SceneRenderer::Statistics.
	class ProfilerPanel : public EditorPanel
	{
	public:
		ProfilerPanel() = default;
		virtual ~ProfilerPanel() = default;

		void SetContext(const Ref<SceneRenderer>& context);
		const char* GetWindowName() const override;

		virtual void OnImGuiRender(bool& isOpen) override;
#ifndef LUX_DIST
		static bool RunDiagnosticSelfTests(std::vector<std::string>& failures);
#endif

	private:
		void UI_CPUBreakdown(float cpuFrameMs);
		void UI_GPUBreakdown();
		void UI_SceneAndMemory();
		void UI_TracySimulation();

	private:
		Ref<SceneRenderer> m_Context;

		ImGuiEx::TimingPlotState m_TimingPlot;
		std::vector<std::pair<const char*, float>> m_SortedCPUZones;
		std::vector<const SceneRenderer::PassProfile*> m_SortedGPUPasses;

		// Simulated Tracy capture state only: it never connects to or sends data to a
		// Tracy client. The real connection status comes from TracyIsConnected().
		bool m_SimulatingTracyCapture = false;
		int m_SimulatedCaptureCount = 0;
		uint64_t m_SimulatedCaptureFrame = 0;
	};

}

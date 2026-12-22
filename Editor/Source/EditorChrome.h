// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include <imgui/imgui.h>

#include <cstdint>
#include <string>

// The parts of the editor window that are not panels. They take plain values, so they draw without an
// EditorLayer, a scene or a GPU.
namespace Lux::EditorChrome
{
	// Unscaled heights; multiply by the style's _MainScale.
	inline constexpr float StatusBarHeight = 22.0f;
	inline constexpr float ToolButtonSize = 20.0f;
	inline constexpr float ToolStripPadding = 2.0f;

	// Width of the tools, without window padding.
	float ToolStripWidth();
	// Select, move, rotate, scale and snapping, on one row of the current window. gizmoType is an
	// ImGuizmo::OPERATION, or -1 to select. Returns true when snapping was toggled.
	bool ToolStrip(int& gizmoType, bool& snap, const std::string& snapHelp);

	struct Status
	{
		const char* Mode = nullptr; // "Playing", "Simulating", or null while editing
		std::string Selection;		// empty when nothing is selected
		uint32_t Errors = 0;
		uint32_t Warnings = 0;
		float FramesPerSecond = 0.0f;
		float GPUTime = 0.0f; // ms
		uint64_t VideoMemoryUsed = 0;
		uint64_t VideoMemoryBudget = 0; // 0 when unknown
		std::string Details;			// tooltip of the performance readout
	};
	enum class StatusAction
	{
		None,
		OpenLog,
		TogglePerformance
	};
	// Fills the given rectangle of the current window.
	StatusAction StatusBar(ImVec2 position, ImVec2 size, const Status& status);
}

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
	inline constexpr float ToolButtonSize = 28.0f;
	inline constexpr float ToolStripPadding = 4.0f;

	// The rounded card the Scene View's overlays sit on. Push before Begin and pop after End.
	void PushOverlayStyle();
	void PopOverlayStyle();

	// Drawn as strokes rather than font glyphs, so they keep one line weight at every screen scale.
	enum class Icon
	{
		Select,
		Move,
		Rotate,
		Scale,
		Snap,
		Settings
	};
	// A square ToolButtonSize button, filled with the accent while active.
	bool IconButton(const char* id, Icon icon, bool active, const char* tooltip);
	// A ToolButtonSize tall button with a short word on it.
	bool TextButton(const char* label, bool active, const char* tooltip);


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
		uint64_t Memory = 0;			 // system memory the editor holds, in bytes
		float CPU = 0.0f;				 // percent of all cores the editor uses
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

// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include <imgui/imgui.h>

#include <cstdint>
#include <span>
#include <string>

// The parts of the editor window that are not panels. They take plain values, so they draw without an
// EditorLayer, a scene or a GPU.
namespace Lux::EditorChrome
{
	// Unscaled heights; multiply by the style's _MainScale.
	inline constexpr float StatusBarHeight = 22.0f;
	inline constexpr float ToolButtonSize = 26.0f;
	inline constexpr float ShelfButtonSize = 36.0f;
	inline constexpr float ShelfRounding = 8.0f; // the shelf, its settings and the axis widget
	inline constexpr float ToolbarHeight = 34.0f;
	inline constexpr float RailWidth = 42.0f;

	// Drawn as strokes rather than font glyphs, so they keep one line weight at every screen scale.
	enum class Icon
	{
		Select,
		Move,
		Rotate,
		Scale,
		Snap,
		Settings,
		Maximize,
		Sculpt,
		Paint,
		Grass,
		River,
		Mist,
		Tiles,
		Collider,
		Weather
	};
	// A square button, filled with the accent while active.
	bool IconButton(const char* id, Icon icon, bool active, const char* tooltip, float size = ToolButtonSize);
	// A ToolButtonSize tall button with a short word on it.
	bool TextButton(const char* label, bool active, const char* tooltip);
	// A TextButton with a caret, for a button that opens a menu, and the width it takes.
	bool Dropdown(const char* label, const char* tooltip);
	float DropdownWidth(const char* label);
	// A window outline with one edge filled while the panels on that side are shown.
	bool SideButton(const char* id, ImGuiDir side, bool shown, const char* tooltip);

	struct RailItem
	{
		const char* ID = "";
		const char* Icon = ""; // a LUX_ICON glyph
		const char* Tooltip = "";
		bool Active = false;
		bool Divider = false; // a line above the item
	};
	// The column of icons down the left edge. Returns the clicked item, counting `top` then `bottom`, or -1.
	// Items of `top` that would run into `bottom` are left out.
	int Rail(ImVec2 position, ImVec2 size, std::span<const RailItem> top, std::span<const RailItem> bottom);

	struct ShelfItem
	{
		const char* ID = "";
		Icon Shape = Icon::Select;
		std::string Tooltip;
		bool Active = false;
		bool Enabled = true;
		bool Divider = false; // a gap above the item
	};
	// The editing tools, one column of square buttons in the current window, wrapping into more columns
	// past maxHeight so none is left out. Returns the clicked item or -1.
	int ToolShelf(std::span<const ShelfItem> items, float maxHeight);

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

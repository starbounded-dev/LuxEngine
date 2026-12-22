// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include <span>
#include <string_view>

namespace Lux::ImGuiEx
{
	// IDs belong to the caller and remain stable when actions move into the overflow menu.
	// The controls own no document, selection, callbacks or persistent state.
	struct PanelAction
	{
		int ID;
		const char* Label;
		const char* Icon = nullptr;
		const char* Shortcut = nullptr;
		bool Enabled = true;
		bool Selected = false;
		bool Primary = false;
		bool MenuOnly = false;
		bool IconOnly = false; // for icons people already know; the label moves to the tooltip
	};

	// First size of a floating panel, kept well inside a small screen.
	void SetNextPanelSize(float width, float height);
	// Main thread, inside a window. Returns an activated action ID, or -1.
	// Primary actions retain space first, then compact to icons before moving into More.
	// It fills the row, or with `fit` takes only the width its actions need so the row can go on.
	int PanelActionBar(const char* id, std::span<const PanelAction> actions, bool fit = false);
	int PanelEmptyState(const char* id, const char* title, const char* description,
						std::span<const PanelAction> actions = {});
	void PanelMessage(const char* title, const char* description, bool error = false);
	// Literal, bounded list text with a stable caller ID and complete wrapped hover text.
	bool PanelListItem(const char* id, std::string_view label, bool selected = false,
					   std::string_view tooltip = {});

	struct PanelSplit
	{
		float First = 0.0f;
		float Second = 0.0f;
		float Handle = 0.0f;
		bool SideBySide = false;
	};

	// Fractions are caller-owned view state. A narrow layout leaves the full width to an
	// alternate view chosen by the caller, without changing the user's preferred fraction.
	PanelSplit PanelSplitWidths(float available, float fraction, float firstMinimum, float secondMinimum);
	void PanelSplitHandle(const char* id, const PanelSplit& split, float& fraction);
} // namespace Lux::ImGuiEx

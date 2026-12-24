// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include <string>

namespace Lux {

	// The loading card's layout in unscaled pixels, shared by the native window below and the ImGui
	// version StartupSplash draws where there is none.
	namespace StartupCard {

		inline constexpr int Width = 640;
		inline constexpr int Height = 360;
		inline constexpr int Margin = 32;
		inline constexpr int DotGridLeft = 336; // the dot grid covers the right of the card, down to the status line
		inline constexpr int DotPitch = 12;
		inline constexpr int DotSize = 1;
		inline constexpr int MarkX = 408;
		inline constexpr int MarkY = 96;
		inline constexpr int MarkSize = 144; // 48 px cells
		inline constexpr int MarkClearSpace = 12; // keeps the dots off the mark
		inline constexpr int WordmarkSize = 48;
		inline constexpr int WordmarkY = 188;
		inline constexpr int TextSize = 14;
		inline constexpr int VersionY = 256;
		inline constexpr int StatusY = 314;
		inline constexpr int BarHeight = 3; // along the bottom edge

	}

	// The loading window an application shows before it has a renderer: a borderless window of its own,
	// painted by a thread of its own, so it appears at once and keeps moving while the main and render
	// threads load. On Windows it stays until the application is ready. On Linux (X11 or XWayland) it
	// only stays until StartupSplash has drawn the same card with ImGui. Without a display Open does
	// nothing. Main thread only.
	namespace StartupWindow {

		// Run it from the folder that holds Resources/ (the fonts).
		void Open();
		bool IsOpen();
		// The step that is running, at `progress` (0..1; it never moves back). Nothing when not open.
		void SetStatus(float progress, std::string status);
		// Safe to repeat. Show the main window first, so the application stays in front.
		void Close();

	}

}

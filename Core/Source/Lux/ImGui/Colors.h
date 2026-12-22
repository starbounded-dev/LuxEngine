// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once
#include <imgui/imgui.h>

namespace Colors
{
	// The Lux brand sheet's tokens. Brand surfaces (the Lux mark, the startup splash, the welcome
	// banner) use them directly; editor UI uses Theme, which is built on them.
	namespace Brand
	{
		constexpr auto ground = IM_COL32(12, 13, 15, 255);          // `void` #0C0D0F
		constexpr auto line = IM_COL32(43, 47, 53, 255);            // `line` #2B2F35, hairlines
		constexpr auto ink = IM_COL32(237, 234, 227, 255);          // `ink` #EDEAE3
		constexpr auto inkMuted = IM_COL32(156, 158, 162, 255);     // `ink-muted` #9C9EA2
		constexpr auto lux = IM_COL32(255, 178, 36, 255);           // `lux` #FFB224, the mark's light cell
	}

	// To experiment with editor theme live you can change these constexpr into static
	// members of a static "Theme" class and add a quick ImGui window to adjust the colour values
	namespace Theme
	{
		// Lux Studio: neutral near-black surfaces, hairlines instead of shadows, and one amber accent
		// (the brand's light cell). The accent marks selection, focus and the primary action only.
		constexpr auto accent = Brand::lux;                         // #FFB224
		constexpr auto highlight = IM_COL32(255, 200, 97, 255);     // hovered accent fill
		constexpr auto signal = IM_COL32(82, 214, 200, 255);        // #52D6C8: running, live, succeeded

		// Surfaces, darkest first.
		constexpr auto titlebar = Brand::ground;                    // title bar, tab strips; also ink on an accent fill
		constexpr auto backgroundDark = Brand::ground;              // wells: plots, canvases, code
		constexpr auto propertyField = Brand::ground;
		constexpr auto background = IM_COL32(21, 23, 26, 255);      // #15171A panel surface
		constexpr auto backgroundFooter = IM_COL32(21, 23, 26, 255);    // action strip at the bottom of a popup
		constexpr auto backgroundPopup = IM_COL32(27, 30, 34, 255);
		constexpr auto groupHeader = IM_COL32(28, 31, 35, 255);
		constexpr auto button = IM_COL32(34, 38, 43, 255);          // #22262B
		constexpr auto backgroundHover = IM_COL32(43, 47, 53, 255);     // hovered row/button
		constexpr auto borderSubtle = Brand::line;                  // #2B2F35 hairline between surfaces
		constexpr auto muted = IM_COL32(74, 79, 87, 255);           // #4A4F57 stronger line; too dark for text
		constexpr auto backdropDim = IM_COL32(12, 13, 15, 158);         // dims the editor behind a modal surface

		constexpr auto barOverBudget = IM_COL32(150, 52, 46, 255);  // filled bar behind light text

		constexpr auto text = IM_COL32(214, 211, 204, 255);
		constexpr auto textBrighter = Brand::ink;                   // #EDEAE3
		constexpr auto textCaption = Brand::inkMuted;               // #9C9EA2 labels and secondary text
		constexpr auto textDarker = IM_COL32(125, 128, 135, 255);   // #7D8087 disabled and hint text
		constexpr auto textWarning = IM_COL32(240, 163, 90, 255);
		constexpr auto textError = IM_COL32(255, 122, 107, 255);    // #FF7A6B

		constexpr auto selection = accent;
		constexpr auto selectionMuted = IM_COL32(255, 178, 36, 46);
		constexpr auto accentTabActive = IM_COL32(255, 178, 36, 90);        // pressed
		constexpr auto accentSeparatorHovered = IM_COL32(255, 178, 36, 150);

		// Axes and timing series.
		constexpr auto axisX = IM_COL32(255, 122, 107, 255);
		constexpr auto axisY = IM_COL32(143, 209, 111, 255);
		constexpr auto axisZ = IM_COL32(127, 176, 255, 255);
		constexpr auto chartCPU = IM_COL32(201, 138, 16, 255);
		constexpr auto chartGPU = IM_COL32(31, 163, 148, 255);

		// Asset-status semantic colours.
		constexpr auto validPrefab = IM_COL32(124, 156, 232, 255);
		constexpr auto invalidPrefab = IM_COL32(222, 64, 64, 255);
		constexpr auto missingMesh = IM_COL32(226, 112, 86, 255);
		constexpr auto meshNotSet = IM_COL32(232, 146, 60, 255);
	}
}

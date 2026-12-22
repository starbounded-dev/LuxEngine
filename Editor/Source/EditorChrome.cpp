// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "EditorChrome.h"

#include "Lux/Editor/FontAwesome.h"
#include "Lux/ImGui/Colors.h"
#include "Lux/ImGui/ImGuiEx.h"
#include "Lux/ImGui/ImGuiFonts.h"

#include <imgui/imgui_internal.h>
#include <ImGuizmo.h>

#include <algorithm>
#include <format>

namespace Lux::EditorChrome
{
	namespace
	{
		constexpr int k_ToolCount = 5;
		constexpr float k_ToolSpacing = 2.0f;
		constexpr float k_SnapGap = 8.0f;

		bool ToolButton(const char* id, const char* icon, bool active, const char* tooltip)
		{
			const float scale = ImGui::GetStyle()._MainScale;
			const bool pressed = ImGui::InvisibleButton(id, {ToolButtonSize * scale, ToolButtonSize * scale});
			const bool hovered = ImGui::IsItemHovered() || ImGui::IsItemFocused();
			const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			if (active || hovered)
				drawList->AddRectFilled(min, max, active ? Colors::Theme::selectionMuted : IM_COL32(255, 255, 255, 16),
										3.0f * scale);
			const ImVec2 size = ImGui::CalcTextSize(icon);
			drawList->AddText({ImFloor((min.x + max.x - size.x) * 0.5f), ImFloor((min.y + max.y - size.y) * 0.5f)},
							  active	? Colors::Theme::accent
							  : hovered ? Colors::Theme::textBrighter
										: Colors::Theme::text,
							  icon);
			ImGui::SetItemTooltip("%s", tooltip);
			return pressed;
		}
	} // namespace

	float ToolStripWidth()
	{
		return (ToolButtonSize * k_ToolCount + k_ToolSpacing * (k_ToolCount - 2) + k_SnapGap) *
			   ImGui::GetStyle()._MainScale;
	}

	bool ToolStrip(int& gizmoType, bool& snap, const std::string& snapHelp)
	{
		const float scale = ImGui::GetStyle()._MainScale;
		struct Tool
		{
			const char *ID, *Icon, *Tooltip;
			int Type;
		};
		const Tool tools[] = {{"##tool_select", LUX_ICON_MOUSE_POINTER, "Select (Q)", -1},
							  {"##tool_move", LUX_ICON_ARROWS, "Move (W)", ImGuizmo::TRANSLATE},
							  {"##tool_rotate", LUX_ICON_REPEAT, "Rotate (E)", ImGuizmo::ROTATE},
							  {"##tool_scale", LUX_ICON_EXPAND, "Scale (R)", ImGuizmo::SCALE}};
		for (const Tool& tool : tools)
		{
			if (ToolButton(tool.ID, tool.Icon, gizmoType == tool.Type, tool.Tooltip))
				gizmoType = tool.Type;
			ImGui::SameLine(0.0f, (tool.Type == ImGuizmo::SCALE ? k_SnapGap : k_ToolSpacing) * scale);
		}
		const bool toggled = ToolButton("##tool_snap", LUX_ICON_MAGNET, snap, snapHelp.c_str());
		if (toggled)
			snap = !snap;
		return toggled;
	}

	StatusAction StatusBar(ImVec2 position, ImVec2 size, const Status& status)
	{
		StatusAction action = StatusAction::None;
		const float scale = ImGui::GetStyle()._MainScale;
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		const ImVec2 end{position.x + size.x, position.y + size.y};
		drawList->AddRectFilled(position, end, Colors::Theme::titlebar);
		drawList->AddLine(position, {end.x, position.y}, Colors::Theme::borderSubtle);

		ImGuiEx::Fonts::PushFont("Small");
		const float gap = 8.0f * scale;
		float right = end.x;

		// A segment is a button as tall as the bar, laid out from the right. Returns where its text starts.
		const auto segment = [&](const char* id, float textWidth, StatusAction result, const char* tooltip)
		{
			right -= textWidth + gap * 2.0f;
			ImGui::SetCursorScreenPos({right, position.y + 1.0f});
			if (ImGui::InvisibleButton(id, {textWidth + gap * 2.0f, size.y - 1.0f}))
				action = result;
			if (ImGui::IsItemHovered() || ImGui::IsItemFocused())
				drawList->AddRectFilled(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), IM_COL32(255, 255, 255, 12));
			ImGui::SetItemTooltip("%s", tooltip);
			return right + gap;
		};
		const auto textY = [&] { return ImFloor(position.y + (size.y - ImGui::GetFontSize()) * 0.5f); };

		{
			ImGuiEx::Fonts::PushFont("Mono");
			// Fixed-width numbers, so the segment does not move as they change.
			const float frameTime = status.FramesPerSecond > 0.0f ? 1000.0f / status.FramesPerSecond : 0.0f;
			std::string text = std::format("{:4.0f} fps {:6.2f} ms", status.FramesPerSecond, frameTime);
			if (size.x >= ImGui::GetFontSize() * 60.0f)
			{
				constexpr double gigabyte = 1024.0 * 1024.0 * 1024.0;
				text += std::format("   GPU {:6.2f} ms   VRAM {:4.1f}", status.GPUTime, status.VideoMemoryUsed / gigabyte);
				if (status.VideoMemoryBudget > 0)
					text += std::format(" / {:.1f}", status.VideoMemoryBudget / gigabyte);
				text += " GB";
			}
			const float x = segment("##status_performance", ImGui::CalcTextSize(text.c_str()).x,
									StatusAction::TogglePerformance, status.Details.c_str());
			drawList->AddText({x, textY()}, Colors::Theme::textDarker, text.c_str());
			ImGuiEx::Fonts::PopFont();
		}
		{
			const std::string errors = std::to_string(status.Errors), warnings = std::to_string(status.Warnings);
			const float inner = 4.0f * scale;
			// Only the default font carries the icons.
			ImFont* iconFont = ImGuiEx::Fonts::Get("Default");
			const auto iconSize = [&](const char* icon)
			{ return iconFont->CalcTextSizeA(ImGui::GetFontSize(), FLT_MAX, 0.0f, icon).x; };
			const float errorIcon = iconSize(LUX_ICON_TIMES_CIRCLE);
			const float warningIcon = iconSize(LUX_ICON_EXCLAMATION_TRIANGLE);
			const float errorText = ImGui::CalcTextSize(errors.c_str()).x;
			float x = segment("##status_log",
							  errorIcon + warningIcon + inner * 2.0f + gap + errorText +
								  ImGui::CalcTextSize(warnings.c_str()).x,
							  StatusAction::OpenLog, "Errors and warnings in the Log. Click to open it.");
			const auto count = [&](const char* icon, float iconWidth, const std::string& text, uint32_t value, ImU32 color)
			{
				drawList->AddText(iconFont, ImGui::GetFontSize(), {x, textY()}, value ? color : Colors::Theme::textDarker, icon);
				x += iconWidth + inner;
				drawList->AddText({x, textY()}, value ? Colors::Theme::text : Colors::Theme::textDarker, text.c_str());
			};
			count(LUX_ICON_TIMES_CIRCLE, errorIcon, errors, status.Errors, Colors::Theme::textError);
			x += errorText + gap;
			count(LUX_ICON_EXCLAMATION_TRIANGLE, warningIcon, warnings, status.Warnings, Colors::Theme::textWarning);
		}

		float x = position.x + gap;
		if (status.Mode)
		{
			drawList->AddText({x, textY()}, Colors::Theme::signal, status.Mode);
			x += ImGui::CalcTextSize(status.Mode).x + gap * 1.5f;
		}
		if (right > x)
			ImGui::RenderTextEllipsis(drawList, {x, textY()}, {right, end.y}, right, status.Selection.c_str(),
									  status.Selection.c_str() + status.Selection.size(), nullptr);
		ImGuiEx::Fonts::PopFont();
		return action;
	}
}

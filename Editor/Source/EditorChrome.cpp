// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "EditorChrome.h"

#include "Lux/Editor/FontAwesome.h"
#include "Lux/ImGui/Colors.h"
#include "Lux/ImGui/ImGuiEx.h"
#include "Lux/ImGui/ImGuiFonts.h"

#include <imgui/imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <format>

namespace Lux::EditorChrome
{
	namespace
	{
		// The fill behind a button; returns the color its content takes.
		ImU32 ButtonBack(bool active)
		{
			const bool hovered = ImGui::IsItemHovered() || ImGui::IsItemFocused();
			if (active || hovered)
				ImGui::GetWindowDrawList()->AddRectFilled(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
														  active ? Colors::Theme::accent : IM_COL32(255, 255, 255, 20),
														  4.0f * ImGui::GetStyle()._MainScale);
			return active ? Colors::Theme::titlebar : hovered ? Colors::Theme::textBrighter : Colors::Theme::text;
		}

		// Icons are laid out on a 28 px square centred on `c`; `u` is one of its pixels on screen.
		void DrawIcon(ImDrawList* draw, Icon icon, ImVec2 c, float u, ImU32 color)
		{
			const auto p = [&](float x, float y) { return ImVec2(c.x + x * u, c.y + y * u); };
			const float line = 1.6f * u;
			const auto head = [&](float tx, float ty, float dx, float dy)
			{ draw->AddTriangleFilled(p(tx, ty), p(tx - dx * 3.5f - dy * 3.0f, ty - dy * 3.5f + dx * 3.0f),
									  p(tx - dx * 3.5f + dy * 3.0f, ty - dy * 3.5f - dx * 3.0f), color); };
			switch (icon)
			{
			case Icon::Select:
			{
				const ImVec2 cursor[] = {p(-4.5f, -8.0f), p(6.5f, 2.5f), p(1.5f, 2.8f), p(4.2f, 8.0f),
										 p(1.4f, 9.2f),	  p(-1.2f, 3.8f), p(-4.5f, 7.0f)};
				draw->AddConcavePolyFilled(cursor, IM_ARRAYSIZE(cursor), color);
				break;
			}
			case Icon::Move:
				draw->AddLine(p(-6.0f, 0.0f), p(6.0f, 0.0f), color, line);
				draw->AddLine(p(0.0f, -6.0f), p(0.0f, 6.0f), color, line);
				head(9.0f, 0.0f, 1.0f, 0.0f);
				head(-9.0f, 0.0f, -1.0f, 0.0f);
				head(0.0f, 9.0f, 0.0f, 1.0f);
				head(0.0f, -9.0f, 0.0f, -1.0f);
				break;
			case Icon::Rotate:
				draw->PathArcTo(c, 7.0f * u, 0.0f, IM_PI * 1.65f, 24);
				draw->PathStroke(color, 0, line);
				head(8.6f, -0.4f, 0.35f, 0.94f);
				break;
			case Icon::Scale:
				draw->AddRect(p(-7.5f, 0.5f), p(-0.5f, 7.5f), color, 1.5f * u, 0, line);
				draw->AddLine(p(-1.0f, 1.0f), p(5.0f, -5.0f), color, line);
				draw->AddTriangleFilled(p(8.0f, -8.0f), p(8.0f, -1.5f), p(1.5f, -8.0f), color);
				break;
			case Icon::Snap: // a horseshoe magnet
				draw->PathLineTo(p(-5.0f, -7.0f));
				draw->PathArcTo(p(0.0f, 1.0f), 5.0f * u, IM_PI, 0.0f, 16);
				draw->PathLineTo(p(5.0f, -7.0f));
				draw->PathStroke(color, 0, 3.2f * u);
				for (const float x : {-5.0f, 5.0f})
					draw->AddRectFilled(p(x - 1.8f, -4.6f), p(x + 1.8f, -3.4f), Colors::Theme::background);
				break;
			case Icon::Settings: // three sliders
				for (int i = 0; i < 3; i++)
				{
					const float y = -6.0f + 6.0f * i, knob = i == 1 ? -3.0f : 3.0f;
					draw->AddLine(p(-7.5f, y), p(7.5f, y), color, line);
					draw->AddCircleFilled(p(knob, y), 2.6f * u, color);
				}
				break;
			case Icon::Maximize: // the four corners of a frame
				for (const float x : {-1.0f, 1.0f})
					for (const float y : {-1.0f, 1.0f})
					{
						const ImVec2 corner[] = {p(x * 6.5f, y * 2.5f), p(x * 6.5f, y * 6.5f), p(x * 2.5f, y * 6.5f)};
						draw->AddPolyline(corner, 3, color, 0, line);
					}
				break;
			case Icon::Sculpt: // two hills
			{
				const ImVec2 hills[] = {p(-9.0f, 6.5f), p(-3.0f, -5.5f), p(1.5f, 2.0f), p(4.0f, -1.5f), p(9.0f, 6.5f)};
				draw->AddPolyline(hills, 5, color, ImDrawFlags_Closed, line);
				break;
			}
			case Icon::Paint: // a brush: handle, then the tip
				draw->AddLine(p(8.0f, -8.0f), p(0.0f, 0.0f), color, line);
				draw->PathLineTo(p(-1.5f, -1.5f));
				draw->PathLineTo(p(1.5f, 1.5f));
				draw->PathBezierCubicCurveTo(p(0.0f, 7.0f), p(-4.0f, 8.5f), p(-8.5f, 8.0f));
				draw->PathBezierCubicCurveTo(p(-6.0f, 5.0f), p(-7.0f, 0.0f), p(-1.5f, -1.5f));
				draw->PathStroke(color, ImDrawFlags_Closed, line);
				break;
			case Icon::Grass: // three blades
				for (const float x : {-7.0f, 0.0f, 7.0f})
					draw->AddBezierQuadratic(p(x * 0.3f, 8.0f), p(x * 0.3f, -1.0f), p(x, x == 0.0f ? -8.0f : -4.0f), color, line);
				break;
			case Icon::River:
				for (const float x : {-4.0f, 4.0f})
					draw->AddBezierCubic(p(x, -8.5f), p(x + 6.0f, -3.0f), p(x - 6.0f, 3.0f), p(x, 8.5f), color, line);
				break;
			case Icon::Mist:
				draw->AddLine(p(-7.0f, -5.0f), p(5.0f, -5.0f), color, line);
				draw->AddLine(p(-4.0f, 0.0f), p(8.0f, 0.0f), color, line);
				draw->AddLine(p(-8.0f, 5.0f), p(3.0f, 5.0f), color, line);
				break;
			case Icon::Tiles:
				for (const float x : {-8.0f, 1.0f})
					for (const float y : {-8.0f, 1.0f})
						draw->AddRect(p(x, y), p(x + 7.0f, y + 7.0f), color, 1.5f * u, 0, line);
				break;
			case Icon::Collider: // a shape with its corner handles
				draw->AddRect(p(-6.0f, -6.0f), p(6.0f, 6.0f), color, 0.0f, 0, line);
				for (const float x : {-6.0f, 6.0f})
					for (const float y : {-6.0f, 6.0f})
						draw->AddRectFilled(p(x - 2.2f, y - 2.2f), p(x + 2.2f, y + 2.2f), color, 1.0f * u);
				break;
			case Icon::Weather: // a sun
				draw->AddCircle(c, 3.8f * u, color, 0, line);
				for (int i = 0; i < 8; i++)
				{
					const float a = IM_PI * 0.25f * i, x = std::cos(a), y = std::sin(a);
					draw->AddLine(p(x * 6.3f, y * 6.3f), p(x * 8.8f, y * 8.8f), color, line);
				}
				break;
			}
		}
	} // namespace

	bool IconButton(const char* id, Icon icon, bool active, const char* tooltip, float size)
	{
		const float scale = ImGui::GetStyle()._MainScale;
		const bool pressed = ImGui::InvisibleButton(id, {size * scale, size * scale});
		const ImU32 color = ButtonBack(active);
		const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
		DrawIcon(ImGui::GetWindowDrawList(), icon, {(min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f}, scale * size / ToolButtonSize, color);
		ImGui::SetItemTooltip("%s", tooltip);
		return pressed;
	}

	bool TextButton(const char* label, bool active, const char* tooltip)
	{
		const float scale = ImGui::GetStyle()._MainScale;
		const ImVec2 size = ImGui::CalcTextSize(label, nullptr, true);
		const bool pressed = ImGui::InvisibleButton(label, {size.x + 16.0f * scale, ToolButtonSize * scale});
		const ImU32 color = ButtonBack(active);
		const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
		ImGui::GetWindowDrawList()->AddText({ImFloor((min.x + max.x - size.x) * 0.5f), ImFloor((min.y + max.y - size.y) * 0.5f)},
											color, label, ImGui::FindRenderedTextEnd(label));
		ImGui::SetItemTooltip("%s", tooltip);
		return pressed;
	}

	float DropdownWidth(const char* label)
	{
		return ImGui::CalcTextSize(label, nullptr, true).x + 32.0f * ImGui::GetStyle()._MainScale;
	}

	bool Dropdown(const char* label, const char* tooltip)
	{
		const float scale = ImGui::GetStyle()._MainScale;
		const bool pressed = ImGui::InvisibleButton(label, {DropdownWidth(label), ToolButtonSize * scale});
		const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
		ImDrawList* draw = ImGui::GetWindowDrawList();
		const bool hovered = ImGui::IsItemHovered() || ImGui::IsItemFocused();
		draw->AddRectFilled(min, max, IM_COL32(255, 255, 255, hovered ? 26 : 12), 5.0f * scale);
		const ImU32 color = hovered ? Colors::Theme::textBrighter : Colors::Theme::text;
		const float middle = (min.y + max.y) * 0.5f;
		draw->AddText({min.x + 9.0f * scale, ImFloor(middle - ImGui::GetFontSize() * 0.5f)}, color, label,
					  ImGui::FindRenderedTextEnd(label));
		const ImVec2 caret{max.x - 12.0f * scale, middle};
		draw->AddTriangleFilled({caret.x - 3.5f * scale, caret.y - 2.0f * scale}, {caret.x + 3.5f * scale, caret.y - 2.0f * scale},
								{caret.x, caret.y + 2.5f * scale}, color);
		ImGui::SetItemTooltip("%s", tooltip);
		return pressed;
	}

	bool SideButton(const char* id, ImGuiDir side, bool shown, const char* tooltip)
	{
		const float scale = ImGui::GetStyle()._MainScale;
		const bool pressed = ImGui::InvisibleButton(id, {ToolButtonSize * scale, ToolButtonSize * scale});
		const ImU32 color = ButtonBack(false);
		const ImVec2 c{ImFloor((ImGui::GetItemRectMin().x + ImGui::GetItemRectMax().x) * 0.5f),
					   ImFloor((ImGui::GetItemRectMin().y + ImGui::GetItemRectMax().y) * 0.5f)};
		const ImVec2 half{7.0f * scale, 6.0f * scale};
		ImVec2 min{c.x - half.x, c.y - half.y}, max{c.x + half.x, c.y + half.y};
		ImDrawList* draw = ImGui::GetWindowDrawList();
		draw->AddRect(min, max, color, 2.0f * scale, 0, 1.3f * scale);
		if (side == ImGuiDir_Left)
			max.x = min.x + 5.0f * scale;
		else if (side == ImGuiDir_Right)
			min.x = max.x - 5.0f * scale;
		else
			min.y = max.y - 5.0f * scale;
		if (shown)
			draw->AddRectFilled(min, max, color, 2.0f * scale);
		else if (side == ImGuiDir_Down)
			draw->AddLine(min, {max.x, min.y}, color, scale);
		else
			draw->AddLine({side == ImGuiDir_Left ? max.x : min.x, min.y}, {side == ImGuiDir_Left ? max.x : min.x, max.y}, color, scale);
		ImGui::SetItemTooltip("%s", tooltip);
		return pressed;
	}

	int Rail(ImVec2 position, ImVec2 size, std::span<const RailItem> top, std::span<const RailItem> bottom)
	{
		const float scale = ImGui::GetStyle()._MainScale;
		const float pitch = 38.0f * scale, gap = 9.0f * scale;
		ImDrawList* draw = ImGui::GetWindowDrawList();
		const ImVec2 end{position.x + size.x, position.y + size.y};
		draw->AddRectFilled(position, end, Colors::Theme::titlebar);
		ImFont* font = ImGuiEx::Fonts::Get("Default"); // only this one carries the icons
		const float iconSize = 18.0f * scale;
		int clicked = -1;
		const auto item = [&](const RailItem& entry, int index, float y)
		{
			ImGui::SetCursorScreenPos({position.x, y});
			if (ImGui::InvisibleButton(entry.ID, {size.x, pitch}))
				clicked = index;
			const bool hovered = ImGui::IsItemHovered() || ImGui::IsItemFocused();
			const ImVec2 glyph = font->CalcTextSizeA(iconSize, FLT_MAX, 0.0f, entry.Icon);
			draw->AddText(font, iconSize, {ImFloor(position.x + (size.x - glyph.x) * 0.5f), ImFloor(y + (pitch - glyph.y) * 0.5f)},
						  entry.Active || hovered ? Colors::Theme::textBrighter : Colors::Theme::textDarker, entry.Icon);
			ImGui::SetItemTooltip("%s", entry.Tooltip);
		};
		const float bottomStart = end.y - 4.0f * scale - pitch * static_cast<float>(bottom.size());
		for (size_t i = 0; i < bottom.size(); i++)
			if (const float y = bottomStart + pitch * static_cast<float>(i); y >= position.y)
				item(bottom[i], static_cast<int>(top.size() + i), y);
		float y = position.y + 4.0f * scale;
		for (size_t i = 0; i < top.size(); i++)
		{
			if (y + pitch + (top[i].Divider ? gap : 0.0f) > bottomStart)
				break;
			if (top[i].Divider)
			{
				draw->AddLine({position.x + 10.0f * scale, y + gap * 0.5f}, {end.x - 10.0f * scale, y + gap * 0.5f},
							  IM_COL32(255, 255, 255, 30));
				y += gap;
			}
			item(top[i], static_cast<int>(i), y);
			y += pitch;
		}
		return clicked;
	}

	int ToolShelf(std::span<const ShelfItem> items, float maxHeight)
	{
		const float scale = ImGui::GetStyle()._MainScale;
		const float button = ShelfButtonSize * scale, spacing = 4.0f * scale, gap = 8.0f * scale; // 12 px between groups
		const ImVec2 start = ImGui::GetCursorScreenPos();
		ImVec2 position = start;
		int clicked = -1;
		for (size_t i = 0; i < items.size(); i++)
		{
			const ShelfItem& item = items[i];
			if (item.Divider && position.y > start.y)
				position.y += gap;
			if (position.y > start.y && position.y + button > start.y + maxHeight)
				position = {position.x + button + spacing, start.y};
			ImGui::SetCursorScreenPos(position);
			ImGui::BeginDisabled(!item.Enabled);
			if (IconButton(item.ID, item.Shape, item.Active, item.Tooltip.c_str(), ShelfButtonSize))
				clicked = static_cast<int>(i);
			ImGui::EndDisabled();
			position.y += button + spacing;
		}
		return clicked;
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
			constexpr double gigabyte = 1024.0 * 1024.0 * 1024.0;
			// A narrow window keeps the frame rate alone, so the selection still has room.
			if (size.x >= ImGui::GetFontSize() * 76.0f)
				text += std::format("   CPU {:3.0f} %   RAM {:4.1f} GB", status.CPU, status.Memory / gigabyte);
			if (size.x >= ImGui::GetFontSize() * 60.0f)
			{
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

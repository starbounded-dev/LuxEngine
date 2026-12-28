// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "ProfilerTimelineView.h"

#include "Lux/Editor/FontAwesome.h"
#include "Lux/ImGui/Colors.h"

#include <imgui/imgui.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace Lux {

	using ProfilerData::Frame;
	using ProfilerData::Zone;
	using ProfilerData::ZoneSite;

	namespace {

		constexpr double kMilliseconds = 1.0 / 1'000'000.0;
		constexpr size_t kRecentFrames = 60;
		constexpr size_t kMaxSummaryFrames = 600;

		void Duration(char (&out)[32], double nanoseconds)
		{
			if (nanoseconds >= 1'000'000.0)
				std::snprintf(out, sizeof(out), "%.2f ms", nanoseconds * kMilliseconds);
			else if (nanoseconds >= 1'000.0)
				std::snprintf(out, sizeof(out), "%.1f us", nanoseconds / 1'000.0);
			else
				std::snprintf(out, sizeof(out), "%.0f ns", nanoseconds);
		}

		// A muted colour that stays the same for a zone wherever it shows.
		ImU32 BoxColor(const ZoneSite* site)
		{
			uint32_t hash = 2166136261u;
			for (const char* c = site->Name; *c; c++)
				hash = (hash ^ static_cast<uint8_t>(*c)) * 16777619u;
			return ImGui::GetColorU32(static_cast<ImVec4>(ImColor::HSV(static_cast<float>(hash % 360u) / 360.0f, 0.45f, 0.55f)));
		}

		// One zone box with its name clipped to it. Returns true while hovered.
		bool Box(ImDrawList* draw, const ImVec2& min, const ImVec2& max, const ZoneSite* site)
		{
			draw->AddRectFilled(min, max, BoxColor(site));
			const float width = max.x - min.x;
			if (width > 24.0f)
			{
				const ImVec4 clip(min.x, min.y, max.x - 2.0f, max.y);
				draw->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(min.x + 3.0f, min.y + 1.0f), IM_COL32_WHITE, site->Name, nullptr, 0.0f, &clip);
			}
			const bool hovered = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(min, max);
			if (hovered)
				draw->AddRect(min, max, IM_COL32_WHITE);
			return hovered;
		}

		void SiteTooltipLines(const ZoneSite* site)
		{
			ImGui::TextUnformatted(site->Name);
			if (site->Function[0] && std::strcmp(site->Function, site->Name) != 0)
				ImGui::TextDisabled("%s", site->Function);
			if (site->Line)
				ImGui::TextDisabled("%s:%u", site->File, site->Line);
		}

	}

	void ProfilerTimelineView::Draw(const TracySession& session)
	{
		if (m_Generation != session.Generation())
		{
			m_Generation = session.Generation();
			m_SelectedFrame.reset();
			m_Shown = {};
			m_Summary = {};
			m_SummaryKey = 0;
			m_NextRefresh = 0.0;
			m_ViewStart = m_ViewSpan = 0.0;
			m_StripStart = 0.0f;
		}
		// A capture that is over is looked at one frame at a time: start on the last one with zones.
		const auto& frames = session.Frames();
		if (!m_SelectedFrame && session.GetState() == TracySession::State::Stopped)
		{
			for (size_t i = frames.size(); i-- > 0;)
			{
				if (frames[i].Detailed)
				{
					m_SelectedFrame = i;
					m_StripStart = static_cast<float>(frames.size()); // the strip clamps it to its end
					break;
				}
			}
		}

		UpdateShownFrame(session);
		Header(session);
		FrameStrip(session);

		if (ImGui::BeginTabBar("##profiler_views"))
		{
			if (ImGui::BeginTabItem("Timeline"))
			{
				Timeline(session);
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Flame Graph"))
			{
				FlameGraph(session);
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Statistics"))
			{
				Statistics(session);
				ImGui::EndTabItem();
			}
			ImGui::EndTabBar();
		}
	}

	void ProfilerTimelineView::UpdateShownFrame(const TracySession& session)
	{
		if (m_SelectedFrame)
		{
			if (!m_Shown.End || m_Shown.Index != *m_SelectedFrame)
				m_Shown = session.Load(*m_SelectedFrame);
			return;
		}

		// Following: a few times a second, or the picture changes too fast to read.
		if (ImGui::GetTime() < m_NextRefresh)
			return;
		const auto& frames = session.Frames();
		for (size_t i = frames.size(); i-- > 0;)
		{
			if (!frames[i].Detailed)
				continue;
			m_Shown = session.Load(i);
			m_NextRefresh = ImGui::GetTime() + 0.25;
			break;
		}
	}

	void ProfilerTimelineView::Header(const TracySession& session)
	{
		// The same label and value chips as the Profiler panel.
		const auto chip = [](const char* label, const char* value)
		{
			ImGui::TableNextColumn();
			ImGui::TextDisabled("%s", label);
			ImGui::SameLine();
			ImGui::TextUnformatted(value);
		};

		if (ImGui::BeginTable("##profiler_header", 4, ImGuiTableFlags_SizingStretchProp))
		{
			char value[64];
			chip("Source", session.Source().c_str());
			std::snprintf(value, sizeof(value), "%zu", session.Frames().size());
			chip("Frames", value);
			const double frameMs = static_cast<double>(m_Shown.End - m_Shown.Begin) * kMilliseconds;
			if (m_Shown.End)
				std::snprintf(value, sizeof(value), "%llu  %.2f ms", static_cast<unsigned long long>(m_Shown.Index), frameMs);
			else
				std::snprintf(value, sizeof(value), "-");
			chip("Shown", value);
			std::snprintf(value, sizeof(value), "%.0f", frameMs > 0.0 ? 1000.0 / frameMs : 0.0);
			chip("FPS", value);
			ImGui::EndTable();
		}

		if (ImGui::Button(LUX_ICON_ARROWS_H "  Fit"))
			m_ViewStart = m_ViewSpan = 0.0;
		if (m_SelectedFrame && session.GetState() == TracySession::State::Recording)
		{
			ImGui::SameLine();
			if (ImGui::Button(LUX_ICON_FAST_FORWARD "  Follow newest"))
				m_SelectedFrame.reset();
		}
	}

	void ProfilerTimelineView::FrameStrip(const TracySession& session)
	{
		const float width = ImGui::GetContentRegionAvail().x;
		const float height = ImGui::GetTextLineHeight() * 3.0f;
		constexpr float barWidth = 3.0f;
		if (width < barWidth)
			return;

		const ImVec2 origin = ImGui::GetCursorScreenPos();
		ImGui::InvisibleButton("##frames", ImVec2(width, height));
		ImDrawList* draw = ImGui::GetWindowDrawList();
		draw->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + height), Colors::Theme::backgroundDark, 3.0f);

		// The newest frames while following; otherwise the wheel scrolls through the whole capture.
		const auto& frames = session.Frames();
		const size_t count = std::min(frames.size(), static_cast<size_t>(width / barWidth));
		const size_t last = frames.size() - count;
		if (!m_SelectedFrame)
			m_StripStart = static_cast<float>(last);
		if (ImGui::IsItemHovered())
		{
			ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
			m_StripStart -= ImGui::GetIO().MouseWheel * static_cast<float>(count) / 8.0f;
		}
		m_StripStart = std::clamp(m_StripStart, 0.0f, static_cast<float>(last));
		const auto first = static_cast<size_t>(m_StripStart);

		uint64_t longest = 1;
		for (size_t i = first; i < first + count; i++)
			longest = std::max(longest, frames[i].End - frames[i].Begin);

		for (size_t i = 0; i < count; i++)
		{
			const TracySession::FrameInfo& frame = frames[first + i];
			const float bar = std::max(1.0f, height * static_cast<float>(frame.End - frame.Begin) / static_cast<float>(longest));
			const float x = origin.x + static_cast<float>(i) * barWidth;
			const bool selected = m_Shown.End && first + i == m_Shown.Index;
			const ImU32 color = selected ? Colors::Theme::textBrighter : frame.Detailed ? Colors::Theme::selectionMuted : Colors::Theme::textDarker;
			draw->AddRectFilled(ImVec2(x, origin.y + height - bar), ImVec2(x + barWidth - 1.0f, origin.y + height), color);
		}

		char scale[32];
		Duration(scale, static_cast<double>(longest));
		draw->AddText(ImVec2(origin.x + 4.0f, origin.y + 2.0f), ImGui::GetColorU32(ImGuiCol_TextDisabled), scale);

		if (!ImGui::IsItemHovered() && !ImGui::IsItemActive())
			return;
		const float offset = ImGui::GetIO().MousePos.x - origin.x;
		if (offset < 0.0f || static_cast<size_t>(offset / barWidth) >= count)
			return;

		const size_t clicked = first + static_cast<size_t>(offset / barWidth);
		// At hundreds of frames a second most frames are timing only, so land on a recorded neighbour,
		// unless this one is a spike that the neighbour would hide.
		size_t target = clicked;
		const uint64_t length = frames[clicked].End - frames[clicked].Begin;
		for (size_t distance = 0; distance <= 10; distance++)
		{
			const auto usable = [&](size_t i)
			{
				return i < frames.size() && frames[i].Detailed && (frames[i].End - frames[i].Begin) * 3 / 2 >= length;
			};
			if (usable(clicked - distance))
				target = clicked - distance;
			else if (usable(clicked + distance))
				target = clicked + distance;
			else
				continue;
			break;
		}
		const TracySession::FrameInfo& frame = frames[target];
		ImGui::SetTooltip("Frame %zu: %.2f ms%s", target,
			static_cast<double>(frame.End - frame.Begin) * kMilliseconds, frame.Detailed ? "" : " (timing only)");
		if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
		{
			m_SelectedFrame = target;
			m_Shown = session.Load(target);
		}
	}

	void ProfilerTimelineView::Timeline(const TracySession& session)
	{
		if (!m_Shown.End)
			return;

		if (!ImGui::BeginChild("##timeline", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoMove))
		{
			ImGui::EndChild();
			return;
		}
		if (m_Shown.Zones.empty() && m_Shown.GpuZones.empty())
			ImGui::TextDisabled("This frame was timed but not recorded in detail. Set Detailed Frames to Every frame to see all of them.");

		const float width = std::max(1.0f, ImGui::GetContentRegionAvail().x);
		const double frameSpan = static_cast<double>(m_Shown.End - m_Shown.Begin);
		double span = m_ViewSpan > 0.0 ? m_ViewSpan : frameSpan;
		double start = m_ViewSpan > 0.0 ? m_ViewStart : 0.0;

		ImGuiIO& io = ImGui::GetIO();
		const float left = ImGui::GetCursorScreenPos().x;
		if (ImGui::IsWindowHovered())
		{
			if (io.MouseWheel != 0.0f && !io.KeyShift)
			{
				const double at = std::clamp((io.MousePos.x - left) / width, 0.0f, 1.0f);
				const double zoomed = std::clamp(span * std::pow(0.8, io.MouseWheel), 200.0, frameSpan * 4.0);
				start += at * (span - zoomed);
				span = zoomed;
				m_ViewStart = start;
				m_ViewSpan = span;
			}
			else if (io.MouseWheel != 0.0f)
				ImGui::SetScrollY(ImGui::GetScrollY() - io.MouseWheel * ImGui::GetTextLineHeightWithSpacing() * 3.0f);
			if (ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f) || ImGui::IsMouseDragging(ImGuiMouseButton_Right, 2.0f))
			{
				start -= io.MouseDelta.x * span / width;
				m_ViewStart = start;
				m_ViewSpan = span;
			}
			if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
			{
				m_ViewStart = m_ViewSpan = 0.0;
				start = 0.0;
				span = frameSpan;
			}
		}

		ImDrawList* draw = ImGui::GetWindowDrawList();
		const float row = ImGui::GetTextLineHeight() + 3.0f;
		const ImU32 muted = ImGui::GetColorU32(ImGuiCol_TextDisabled);
		auto toX = [&](double time) { return left + static_cast<float>((time - start) / span * width); };

		// Ruler: a tick at a round step, about every 100 pixels.
		{
			const double raw = span * 100.0 / width;
			const double magnitude = std::pow(10.0, std::floor(std::log10(std::max(1.0, raw))));
			const double step = magnitude * (raw / magnitude > 5.0 ? 10.0 : raw / magnitude > 2.0 ? 5.0 : raw / magnitude > 1.0 ? 2.0 : 1.0);
			const float y = ImGui::GetCursorScreenPos().y;
			for (double tick = std::floor(start / step) * step; tick <= start + span; tick += step)
			{
				const float x = toX(tick);
				if (x < left)
					continue;
				char label[32];
				std::snprintf(label, sizeof(label), "%.*f ms", step >= 1'000'000.0 ? 0 : step >= 100'000.0 ? 1 : step >= 10'000.0 ? 2 : 3, tick * kMilliseconds);
				draw->AddLine(ImVec2(x, y), ImVec2(x, y + row), muted);
				draw->AddText(ImVec2(x + 3.0f, y), muted, label);
			}
			ImGui::Dummy(ImVec2(width, row));
		}

		const Zone* hovered = nullptr;
		auto lane = [&](const char* name, const Zone* begin, const Zone* end, uint64_t base)
		{
			uint16_t depth = 0;
			for (const Zone* zone = begin; zone != end; ++zone)
				depth = std::max<uint16_t>(depth, zone->Depth);

			ImGui::TextUnformatted(name);
			const ImVec2 top = ImGui::GetCursorScreenPos();
			const float height = row * static_cast<float>(depth + 1);
			ImGui::Dummy(ImVec2(width, height));
			if (!ImGui::IsItemVisible())
				return;

			for (const Zone* zone = begin; zone != end; ++zone)
			{
				const float x0 = toX(static_cast<double>(static_cast<int64_t>(zone->Begin - base)));
				const float x1 = toX(static_cast<double>(static_cast<int64_t>(zone->End - base)));
				if (x1 < left || x0 > left + width)
					continue;
				const float y = top.y + row * static_cast<float>(zone->Depth);
				const ImVec2 min(std::max(x0, left), y);
				const ImVec2 max(std::min(std::max(x1, x0 + 1.0f), left + width), y + row - 1.0f);
				if (Box(draw, min, max, zone->Site))
					hovered = zone;
			}
		};

		auto lanes = [&](const std::vector<Zone>& zones, const std::vector<std::string>& names, const char* prefix, uint64_t base)
		{
			for (size_t first = 0; first < zones.size();)
			{
				// CPU zones come sorted by lane; GPU ones arrive a submission at a time.
				size_t last = first;
				while (last < zones.size() && zones[last].Lane == zones[first].Lane)
					last++;
				const std::string name = prefix + (zones[first].Lane < names.size() ? names[zones[first].Lane] : "Thread " + std::to_string(zones[first].Lane));
				lane(name.c_str(), zones.data() + first, zones.data() + last, base);
				first = last;
			}
		};

		lanes(m_Shown.Zones, session.Threads(), "", m_Shown.Begin);
		// The GPU clock is its own, so its passes are placed at the start of the frame.
		lanes(m_Shown.GpuZones, session.GpuLanes(), "GPU: ", 0);

		if (hovered && ImGui::BeginTooltip())
		{
			char duration[32];
			Duration(duration, static_cast<double>(hovered->End - hovered->Begin));
			SiteTooltipLines(hovered->Site);
			ImGui::Text("%s  (%.1f%% of the frame)", duration, 100.0 * static_cast<double>(hovered->End - hovered->Begin) / frameSpan);
			ImGui::EndTooltip();
		}
		ImGui::EndChild();
	}

	void ProfilerTimelineView::RangeCombo()
	{
		static const char* s_Ranges[] = { "Selected frame", "Last 60 recorded frames", "Last 600 recorded frames" };
		int range = static_cast<int>(m_Range);
		ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14.0f);
		if (ImGui::Combo("##range", &range, s_Ranges, 3))
			m_Range = static_cast<Range>(range);
	}

	void ProfilerTimelineView::UpdateSummary(const TracySession& session)
	{
		const bool live = session.GetState() == TracySession::State::Recording;
		const uint64_t subject = m_Range == Range::SelectedFrame ? m_Shown.Index : session.Frames().size();
		const uint64_t key = (subject << 2 | static_cast<uint64_t>(m_Range)) + 1;
		if (key == m_SummaryKey || (live && !m_SelectedFrame && ImGui::GetTime() < m_NextSummary))
			return;
		m_SummaryKey = key;
		// Going through many frames takes milliseconds, which would show in what is being measured.
		m_NextSummary = ImGui::GetTime() + (m_Range == Range::AllFrames ? 2.0 : 0.5);

		std::vector<Frame> loaded;
		if (m_Range != Range::SelectedFrame)
		{
			const size_t limit = m_Range == Range::RecentFrames ? kRecentFrames : kMaxSummaryFrames;
			loaded.reserve(limit);
			for (size_t i = session.Frames().size(); i-- > 0 && loaded.size() < limit;)
			{
				if (session.Frames()[i].Detailed)
					loaded.push_back(session.Load(i));
			}
		}
		std::vector<const Frame*> frames;
		if (m_Range == Range::SelectedFrame)
			frames.push_back(&m_Shown);
		for (const Frame& frame : loaded)
			frames.push_back(&frame);
		m_Summary = ProfilerAnalysis::Summarize(frames);
	}

	void ProfilerTimelineView::FlameGraph(const TracySession& session)
	{
		RangeCombo();
		UpdateSummary(session);
		if (!ImGui::BeginChild("##flame"))
		{
			ImGui::EndChild();
			return;
		}

		ImDrawList* draw = ImGui::GetWindowDrawList();
		const float width = std::max(1.0f, ImGui::GetContentRegionAvail().x);
		const float row = ImGui::GetTextLineHeight() + 3.0f;
		const double frames = static_cast<double>(std::max<uint64_t>(1, m_Summary.Frames));
		const auto& nodes = m_Summary.Flame;

		uint32_t hovered = 0;
		uint64_t hoveredLaneTotal = 0;
		for (uint32_t laneIndex : nodes[0].Children)
		{
			const ProfilerAnalysis::FlameNode& lane = nodes[laneIndex];
			if (!lane.Total)
				continue;
			ImGui::TextUnformatted(lane.Lane < session.Threads().size() ? session.Threads()[lane.Lane].c_str() : "Thread");

			const ImVec2 origin = ImGui::GetCursorScreenPos();
			uint32_t deepest = 0;
			// Widest first, each child under its parent.
			auto place = [&](auto&& self, uint32_t parent, float x, uint32_t depth) -> void
			{
				std::vector<uint32_t> children = nodes[parent].Children;
				std::sort(children.begin(), children.end(), [&](uint32_t a, uint32_t b) { return nodes[a].Total > nodes[b].Total; });
				for (uint32_t child : children)
				{
					const float w = width * static_cast<float>(static_cast<double>(nodes[child].Total) / static_cast<double>(lane.Total));
					if (w < 1.0f)
						break;
					deepest = std::max(deepest, depth + 1);
					const float y = origin.y + row * static_cast<float>(depth);
					if (Box(draw, ImVec2(x, y), ImVec2(x + std::max(1.0f, w - 1.0f), y + row - 1.0f), nodes[child].Site))
					{
						hovered = child;
						hoveredLaneTotal = lane.Total;
					}
					self(self, child, x, depth + 1);
					x += w;
				}
			};
			place(place, laneIndex, origin.x, 0);
			ImGui::Dummy(ImVec2(width, row * static_cast<float>(deepest)));
		}

		if (hovered && ImGui::BeginTooltip())
		{
			const ProfilerAnalysis::FlameNode& node = nodes[hovered];
			char perFrame[32];
			Duration(perFrame, static_cast<double>(node.Total) / frames);
			SiteTooltipLines(node.Site);
			ImGui::Text("%s per frame  (%.1f%% of this thread)", perFrame, 100.0 * static_cast<double>(node.Total) / static_cast<double>(hoveredLaneTotal));
			ImGui::Text("%.1f calls per frame", static_cast<double>(node.Calls) / frames);
			ImGui::EndTooltip();
		}
		ImGui::EndChild();
	}

	void ProfilerTimelineView::Statistics(const TracySession& session)
	{
		RangeCombo();
		ImGui::SameLine();
		char filter[128];
		std::snprintf(filter, sizeof(filter), "%s", m_Filter.c_str());
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::InputTextWithHint("##filter", "Filter zones", filter, sizeof(filter)))
			m_Filter = filter;
		UpdateSummary(session);

		constexpr ImGuiTableFlags flags = ImGuiTableFlags_Sortable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable;
		if (!ImGui::BeginTable("##statistics", 6, flags))
			return;
		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableSetupColumn("Zone", ImGuiTableColumnFlags_WidthStretch, 3.0f);
		ImGui::TableSetupColumn("Self / frame", ImGuiTableColumnFlags_DefaultSort | ImGuiTableColumnFlags_PreferSortDescending);
		ImGui::TableSetupColumn("Total / frame", ImGuiTableColumnFlags_PreferSortDescending);
		ImGui::TableSetupColumn("Calls / frame", ImGuiTableColumnFlags_PreferSortDescending);
		ImGui::TableSetupColumn("Mean", ImGuiTableColumnFlags_PreferSortDescending);
		ImGui::TableSetupColumn("Longest", ImGuiTableColumnFlags_PreferSortDescending);
		ImGui::TableHeadersRow();

		std::vector<const ProfilerAnalysis::ZoneStats*> rows;
		for (const ProfilerAnalysis::ZoneStats& stats : m_Summary.Stats)
		{
			const std::string_view name = stats.Site->Name;
			const auto same = [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); };
			if (m_Filter.empty() || std::search(name.begin(), name.end(), m_Filter.begin(), m_Filter.end(), same) != name.end())
				rows.push_back(&stats);
		}

		int column = 1;
		bool ascending = false;
		if (const ImGuiTableSortSpecs* sort = ImGui::TableGetSortSpecs(); sort && sort->SpecsCount > 0)
		{
			column = sort->Specs[0].ColumnIndex;
			ascending = sort->Specs[0].SortDirection == ImGuiSortDirection_Ascending;
		}
		const auto value = [column](const ProfilerAnalysis::ZoneStats& stats)
		{
			switch (column)
			{
				case 2: return static_cast<double>(stats.Total);
				case 3: return static_cast<double>(stats.Calls);
				case 4: return static_cast<double>(stats.Total) / static_cast<double>(stats.Calls);
				case 5: return static_cast<double>(stats.Longest);
				default: return static_cast<double>(stats.Self);
			}
		};
		std::sort(rows.begin(), rows.end(), [&](const auto* a, const auto* b)
		{
			if (column == 0)
			{
				const int order = std::strcmp(a->Site->Name, b->Site->Name);
				return ascending ? order < 0 : order > 0;
			}
			return ascending ? value(*a) < value(*b) : value(*a) > value(*b);
		});

		const double frames = static_cast<double>(std::max<uint64_t>(1, m_Summary.Frames));
		ImGuiListClipper clipper;
		clipper.Begin(static_cast<int>(rows.size()));
		while (clipper.Step())
		{
			for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; i++)
			{
				const ProfilerAnalysis::ZoneStats& stats = *rows[i];
				char text[32];
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(stats.Site->Name);
				if (ImGui::IsItemHovered() && ImGui::BeginTooltip())
				{
					SiteTooltipLines(stats.Site);
					ImGui::EndTooltip();
				}
				for (const double nanoseconds : { static_cast<double>(stats.Self) / frames, static_cast<double>(stats.Total) / frames })
				{
					Duration(text, nanoseconds);
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(text);
				}
				ImGui::TableNextColumn();
				ImGui::Text("%.1f", static_cast<double>(stats.Calls) / frames);
				for (const double nanoseconds : { static_cast<double>(stats.Total) / static_cast<double>(stats.Calls), static_cast<double>(stats.Longest) })
				{
					Duration(text, nanoseconds);
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(text);
				}
			}
		}
		ImGui::EndTable();
	}

}

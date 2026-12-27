// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "ProfilerAnalysis.h"

#include <algorithm>
#include <unordered_map>

namespace Lux::ProfilerAnalysis {

	namespace {

		uint32_t Child(std::vector<FlameNode>& nodes, uint32_t parent, const ProfilerRecorder::ZoneSite* site, uint16_t lane)
		{
			for (uint32_t index : nodes[parent].Children)
			{
				if (nodes[index].Site == site && nodes[index].Lane == lane)
					return index;
			}
			const auto index = static_cast<uint32_t>(nodes.size());
			nodes.push_back({ site, lane });
			nodes[parent].Children.push_back(index);
			return index;
		}

	}

	Summary Summarize(std::span<const ProfilerRecorder::Frame* const> frames)
	{
		struct Open
		{
			const ProfilerRecorder::Zone* Zone;
			uint32_t Node;
			size_t Stats;
		};

		Summary summary;
		std::unordered_map<const ProfilerRecorder::ZoneSite*, size_t> statsIndex;
		std::vector<Open> stack;

		for (const ProfilerRecorder::Frame* frame : frames)
		{
			if (!frame->Detailed)
				continue;
			summary.Frames++;
			stack.clear();

			for (const ProfilerRecorder::Zone& zone : frame->Zones)
			{
				// Zones arrive by lane then start time, so the enclosing ones are on the stack.
				while (!stack.empty())
				{
					const ProfilerRecorder::Zone& top = *stack.back().Zone;
					if (top.Lane == zone.Lane && top.Depth < zone.Depth && zone.End <= top.End)
						break;
					stack.pop_back();
				}

				const uint64_t duration = zone.End - zone.Begin;
				const auto [found, added] = statsIndex.try_emplace(zone.Site, summary.Stats.size());
				if (added)
					summary.Stats.push_back({ zone.Site });
				ZoneStats& stats = summary.Stats[found->second];
				stats.Calls++;
				stats.Total += duration;
				stats.Self += duration;
				stats.Longest = std::max(stats.Longest, duration);
				if (!stack.empty())
				{
					ZoneStats& parent = summary.Stats[stack.back().Stats];
					parent.Self -= std::min(parent.Self, duration);
				}

				uint32_t parentNode;
				if (stack.empty())
				{
					parentNode = Child(summary.Flame, 0, nullptr, zone.Lane);
					summary.Flame[parentNode].Total += duration;
					summary.Flame[0].Total += duration;
				}
				else
					parentNode = stack.back().Node;

				const uint32_t node = Child(summary.Flame, parentNode, zone.Site, zone.Lane);
				summary.Flame[node].Calls++;
				summary.Flame[node].Total += duration;
				stack.push_back({ &zone, node, found->second });
			}
		}
		return summary;
	}

}

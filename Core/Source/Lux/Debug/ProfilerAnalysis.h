// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "ProfilerRecorder.h"

#include <span>

// Summaries of recorded zones, for the flame graph and the statistics table.
namespace Lux::ProfilerAnalysis {

	struct ZoneStats
	{
		const ProfilerRecorder::ZoneSite* Site = nullptr;
		uint64_t Calls = 0;
		uint64_t Total = 0; // nanoseconds
		uint64_t Self = 0;  // Total minus the zones inside
		uint64_t Longest = 0;
	};

	// Zones merged by call path. Node 0 is the root; its children are one node per lane, whose Site
	// is null and whose Lane says which.
	struct FlameNode
	{
		const ProfilerRecorder::ZoneSite* Site = nullptr;
		uint16_t Lane = 0;
		uint64_t Calls = 0;
		uint64_t Total = 0;
		std::vector<uint32_t> Children;
	};

	struct Summary
	{
		std::vector<ZoneStats> Stats; // unsorted
		std::vector<FlameNode> Flame = { FlameNode{} };
		uint64_t Frames = 0; // detailed frames included
	};

	Summary Summarize(std::span<const ProfilerRecorder::Frame* const> frames);

}

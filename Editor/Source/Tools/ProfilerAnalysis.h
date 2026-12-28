// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include <cstdint>
#include <span>
#include <vector>

// The zones of a capture, as the timeline profiler draws them.
namespace Lux::ProfilerData {

	// Where a zone comes from. The strings live as long as the capture does.
	struct ZoneSite
	{
		const char* Name;
		const char* Function;
		const char* File;
		uint32_t Line;
	};

	struct Zone
	{
		const ZoneSite* Site = nullptr;
		uint64_t Begin = 0; // nanoseconds on the capture's clock
		uint64_t End = 0;
		uint16_t Depth = 0;
		uint16_t Lane = 0; // thread, or GPU context
	};

	struct Frame
	{
		uint64_t Index = 0;
		uint64_t Begin = 0;
		uint64_t End = 0;
		bool Detailed = false;      // zones were recorded
		std::vector<Zone> Zones;    // grouped by lane, parents before their children
		std::vector<Zone> GpuZones; // times relative to the frame's first GPU zone
	};

}

// Summaries of recorded zones, for the flame graph and the statistics table.
namespace Lux::ProfilerAnalysis {

	struct ZoneStats
	{
		const ProfilerData::ZoneSite* Site = nullptr;
		uint64_t Calls = 0;
		uint64_t Total = 0; // nanoseconds
		uint64_t Self = 0;  // Total minus the zones inside
		uint64_t Longest = 0;
	};

	// Zones merged by call path. Node 0 is the root; its children are one node per lane, whose Site
	// is null and whose Lane says which.
	struct FlameNode
	{
		const ProfilerData::ZoneSite* Site = nullptr;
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

	Summary Summarize(std::span<const ProfilerData::Frame* const> frames);

}

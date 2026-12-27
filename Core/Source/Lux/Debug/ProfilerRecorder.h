// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <vector>

// The in-editor profiler's own copy of the zones Tracy would get, kept in this process so the editor
// can draw them without a second program. Recording is off unless a view asks for it; a zone then
// costs one atomic load. History is bounded, so it never grows however long it runs.
namespace Lux::ProfilerRecorder {

	// Where a zone comes from. Instances live as long as the program: statics, or interned.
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
		uint64_t Begin = 0; // nanoseconds, Now()
		uint64_t End = 0;
		uint16_t Depth = 0;
		uint16_t Lane = 0; // thread, or GPU lane
	};

	struct Frame
	{
		uint64_t Index = 0;
		uint64_t Begin = 0;
		uint64_t End = 0;
		bool Detailed = false;      // zones were recorded
		std::vector<Zone> Zones;    // sorted by lane, then start, then depth
		std::vector<Zone> GpuZones; // times relative to the GPU's first timestamp of that submission
	};

	struct History
	{
		std::deque<Frame> Frames; // oldest first, finished frames only
		std::vector<std::string> Threads;
		std::vector<std::string> GpuLanes;
		uint64_t DroppedZones = 0;
		uint64_t ZoneCount = 0; // zones held in Frames
	};

	inline constexpr size_t MaxFrames = 3600;
	inline constexpr size_t MaxDetailedFrames = 600;
	inline constexpr uint64_t MaxZones = 2'000'000;

	inline std::atomic<bool> Recording = false;
	inline bool IsRecording() { return Recording.load(std::memory_order_relaxed); }

	inline uint64_t Now()
	{
		return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
			std::chrono::steady_clock::now().time_since_epoch()).count());
	}

	// Any thread.
	void SetThreadName(std::string_view name);
	const ZoneSite* InternSite(std::string_view name);
	uint16_t EnterZone();
	void LeaveZone(const ZoneSite* site, uint64_t begin, uint16_t depth);
	void SubmitGpuZones(std::string_view lane, std::vector<Zone> zones);

	// Main thread only, like the history it fills.
	void SetRecording(bool recording);
	// Ends the running frame and starts one that records zones if `detailed`.
	void BeginFrame(bool detailed);
	const History& GetHistory();
	void Clear();

	class Scope
	{
	public:
		Scope(const ZoneSite* site, bool active)
		{
			if (!IsRecording() || !active || !site)
				return;
			m_Site = site;
			m_Depth = EnterZone();
			m_Begin = Now();
		}
		~Scope()
		{
			if (m_Site)
				LeaveZone(m_Site, m_Begin, m_Depth);
		}
		Scope(const Scope&) = delete;
		Scope& operator=(const Scope&) = delete;

	private:
		const ZoneSite* m_Site = nullptr;
		uint64_t m_Begin = 0;
		uint16_t m_Depth = 0;
	};

}

// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

// Off in Dist, and off entirely when the projects were generated with "--no-tracy"
// (which omits TRACY_ENABLE, reducing the vendored Tracy library to a stub).
#define LUX_ENABLE_PROFILING (!LUX_DIST && TRACY_ENABLE)

#if LUX_ENABLE_PROFILING
#include <optional>
#include <tracy/Tracy.hpp>
#include <tracy/TracyC.h>

#include <atomic>
#include <chrono>
#include <cstdint>

// How much a connected profiler records. Every frame is always marked, so the frame-time graph is
// complete, but zones are only recorded for a limited number of frames per second: at several hundred
// FPS, recording all of them floods the profiler and fills its memory within minutes.
namespace Lux::ProfilerCapture {

	inline constexpr uint32_t DefaultDetailedFramesPerSecond = 60;
	inline constexpr int32_t CallstackDepth = 10;

	// 0 records every frame.
	inline std::atomic<uint32_t> DetailedFramesPerSecond = DefaultDetailedFramesPerSecond;
	// Walking the call stack of every zone costs far more than the zone itself, so it is opt-in.
	inline std::atomic<bool> CallstacksEnabled = false;
	// Whether zones opened now are recorded.
	inline std::atomic<bool> DetailedFrame = true;

	inline bool RecordDetail() { return DetailedFrame.load(std::memory_order_relaxed); }
	inline int32_t ZoneDepth() { return CallstacksEnabled.load(std::memory_order_relaxed) ? CallstackDepth : 0; }

	// Picks whether the frame starting now is recorded in detail. Main thread only, while the render
	// thread is idle, so both threads record the same frames.
	inline void BeginFrame()
	{
		static std::chrono::steady_clock::time_point s_NextDetailedFrame;

		const uint32_t rate = DetailedFramesPerSecond.load(std::memory_order_relaxed);
		if (rate == 0)
		{
			DetailedFrame.store(true, std::memory_order_relaxed);
			return;
		}

		const auto now = std::chrono::steady_clock::now();
		const bool due = now >= s_NextDetailedFrame;
		if (due)
		{
			const auto interval = std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::seconds(1)) / rate;
			s_NextDetailedFrame += interval;
			if (s_NextDetailedFrame <= now)
				s_NextDetailedFrame = now + interval;
		}
		DetailedFrame.store(due, std::memory_order_relaxed);
	}

}
#endif

#if LUX_ENABLE_PROFILING
	// Adjacent phases share local data. Switch only at the same nesting depth, after any
	// child zones have closed. Static locations and depth zero avoid per-phase stack walks.
	#define LUX_PROFILE_PHASES() std::optional<tracy::ScopedZone> luxProfilePhase
	#define LUX_PROFILE_PHASE(label) \
		do { \
			static constexpr tracy::SourceLocationData location{ label, TracyFunction, TracyFile, TracyLine, 0 }; \
			luxProfilePhase.emplace(&location, 0, LUX_PROFILE_ZONE_ACTIVE); \
		} while (false)
	#define LUX_PROFILE_PHASE_END() luxProfilePhase.reset()
	#define LUX_PROFILE_SCOPE_NOSTACK(label) ZoneNamedNS(___tracy_scoped_zone, label, 0, LUX_PROFILE_ZONE_ACTIVE)
	#define LUX_PROFILE_PLOT(label, value) do { if (LUX_PROFILE_ZONE_ACTIVE) { TracyPlot(label, value); } } while (false)
	#define LUX_PROFILE_MARK_FRAME					FrameMark;
	#define LUX_PROFILE_BEGIN_FRAME					::Lux::ProfilerCapture::BeginFrame()
	#define LUX_PROFILE_ZONE_DEPTH					::Lux::ProfilerCapture::ZoneDepth()
	#define LUX_PROFILE_ZONE_ACTIVE					::Lux::ProfilerCapture::RecordDetail()
	#define LUX_PROFILE_FUNCTION(...)				ZoneNamedNS(___tracy_scoped_zone, __VA_ARGS__, LUX_PROFILE_ZONE_DEPTH, LUX_PROFILE_ZONE_ACTIVE)
	#define LUX_PROFILE_FUNC(...)					LUX_PROFILE_FUNCTION(__VA_ARGS__)
	#define LUX_PROFILE_FUNCTION_COLOR(name, ...)	ZoneNamedNCS(___tracy_scoped_zone, name, __VA_ARGS__, LUX_PROFILE_ZONE_DEPTH, LUX_PROFILE_ZONE_ACTIVE) // Color is in hexadecimal
	#define LUX_PROFILE_SCOPE(...)					LUX_PROFILE_FUNCTION(__VA_ARGS__)
	#define LUX_PROFILE_SCOPE_COLOR(name, ...)		LUX_PROFILE_FUNCTION_COLOR(name, __VA_ARGS__)
	#define LUX_PROFILE_SCOPE_DYNAMIC(NAME)			LUX_PROFILE_FUNCTION_AUTO; ZoneName(NAME, strlen(NAME))
	#define LUX_PROFILE_THREAD(...)					tracy::SetThreadName(__VA_ARGS__)
	// Auto-named zone: Tracy captures the enclosing function name/file/line from the
	// source location, so no name string is needed. Used for broad function-level coverage.
	#define LUX_PROFILE_FUNCTION_AUTO				ZoneNamedS(___tracy_scoped_zone, LUX_PROFILE_ZONE_DEPTH, LUX_PROFILE_ZONE_ACTIVE)
#else
#define LUX_PROFILE_PHASES()
#define LUX_PROFILE_PHASE(label)
#define LUX_PROFILE_PHASE_END()
#define LUX_PROFILE_SCOPE_NOSTACK(label)
#define LUX_PROFILE_PLOT(label, value)
#define LUX_PROFILE_MARK_FRAME
#define LUX_PROFILE_BEGIN_FRAME
#define LUX_PROFILE_FUNCTION(...)
#define LUX_PROFILE_FUNC(...)
#define LUX_PROFILE_FUNCTION_COLOR(name, ...)
#define LUX_PROFILE_SCOPE(...)
#define LUX_PROFILE_SCOPE_COLOR(name, ...)
#define LUX_PROFILE_SCOPE_DYNAMIC(NAME)
#define LUX_PROFILE_THREAD(...)
#define LUX_PROFILE_FUNCTION_AUTO
#endif


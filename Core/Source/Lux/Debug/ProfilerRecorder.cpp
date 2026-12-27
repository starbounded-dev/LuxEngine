// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "ProfilerRecorder.h"

#include <algorithm>
#include <array>
#include <memory>
#include <mutex>
#include <tuple>
#include <unordered_map>

namespace Lux::ProfilerRecorder {

	namespace {

		void SortZones(std::vector<Zone>& zones)
		{
			std::sort(zones.begin(), zones.end(), [](const Zone& a, const Zone& b)
			{
				return std::tie(a.Lane, a.Begin, a.Depth) < std::tie(b.Lane, b.Begin, b.Depth);
			});
		}

		// One writer (the owning thread), one reader (the main thread at a frame boundary).
		struct ThreadBuffer
		{
			static constexpr uint32_t Capacity = 1u << 15;

			// Allocated by the first zone, so threads that never record cost next to nothing.
			std::unique_ptr<std::array<Zone, Capacity>> Zones;
			std::atomic<uint32_t> Written = 0;
			std::atomic<uint32_t> Read = 0;
			std::atomic<uint64_t> Dropped = 0;
			std::atomic<bool> Alive = true;
			std::string Name; // guarded by State::Mutex
			uint16_t Lane = 0;
		};

		struct SiteEntry
		{
			std::string Name;
			ZoneSite Site{};
		};

		struct State
		{
			std::mutex Mutex; // Buffers, Lanes, Sites, PendingGpu
			std::vector<std::shared_ptr<ThreadBuffer>> Buffers;
			std::vector<std::string> Lanes;
			std::unordered_map<std::string_view, std::unique_ptr<SiteEntry>> Sites;
			std::vector<std::pair<std::string, std::vector<Zone>>> PendingGpu;

			History Recorded; // main thread only
			Frame Current;
			bool FrameOpen = false;
			uint64_t NextFrame = 0;
		};

		// Never destroyed: threads may still be running zones while statics are torn down.
		State& GetState()
		{
			static State* state = new State();
			return *state;
		}

		struct ThreadHandle
		{
			std::shared_ptr<ThreadBuffer> Buffer;
			uint16_t Depth = 0;

			ThreadBuffer& Get()
			{
				if (!Buffer)
				{
					State& state = GetState();
					Buffer = std::make_shared<ThreadBuffer>();
					const std::lock_guard lock(state.Mutex);
					Buffer->Lane = static_cast<uint16_t>(state.Lanes.size());
					Buffer->Name = "Thread " + std::to_string(state.Lanes.size());
					state.Lanes.push_back(Buffer->Name);
					state.Buffers.push_back(Buffer);
				}
				return *Buffer;
			}

			~ThreadHandle()
			{
				if (Buffer)
					Buffer->Alive.store(false, std::memory_order_release);
			}
		};

		thread_local ThreadHandle t_Thread;

		void Drain(State& state, std::vector<Zone>& out)
		{
			const std::lock_guard lock(state.Mutex);
			for (const auto& buffer : state.Buffers)
			{
				const uint32_t written = buffer->Written.load(std::memory_order_acquire);
				uint32_t read = buffer->Read.load(std::memory_order_relaxed);
				for (; read != written; read++)
					out.push_back((*buffer->Zones)[read % ThreadBuffer::Capacity]);
				buffer->Read.store(read, std::memory_order_release);
				state.Recorded.DroppedZones += buffer->Dropped.exchange(0, std::memory_order_relaxed);
			}
			std::erase_if(state.Buffers, [](const auto& buffer)
			{
				return !buffer->Alive.load(std::memory_order_acquire) && buffer->Written.load() == buffer->Read.load();
			});
		}

		void Trim(History& history)
		{
			while (history.Frames.size() > MaxFrames)
			{
				history.ZoneCount -= history.Frames.front().Zones.size();
				history.Frames.pop_front();
			}

			// Older detailed frames keep their timing and give up their zones.
			size_t detailed = 0;
			uint64_t kept = 0;
			for (auto it = history.Frames.rbegin(); it != history.Frames.rend(); ++it)
			{
				if (!it->Detailed)
					continue;
				detailed++;
				kept += it->Zones.size();
				if (detailed > MaxDetailedFrames || kept > MaxZones)
				{
					history.ZoneCount -= it->Zones.size();
					it->Zones = {};
					it->GpuZones = {};
					it->Detailed = false;
				}
			}
		}

	}

	void SetThreadName(std::string_view name)
	{
		ThreadBuffer& buffer = t_Thread.Get();
		State& state = GetState();
		const std::lock_guard lock(state.Mutex);
		buffer.Name = name;
		state.Lanes[buffer.Lane] = name;
	}

	const ZoneSite* InternSite(std::string_view name)
	{
		State& state = GetState();
		const std::lock_guard lock(state.Mutex);
		if (const auto found = state.Sites.find(name); found != state.Sites.end())
			return &found->second->Site;

		auto entry = std::make_unique<SiteEntry>();
		entry->Name = name;
		entry->Site = { entry->Name.c_str(), "", "", 0 };
		const ZoneSite* site = &entry->Site;
		const std::string_view key = entry->Name;
		state.Sites.emplace(key, std::move(entry));
		return site;
	}

	uint16_t EnterZone()
	{
		return t_Thread.Depth++;
	}

	void LeaveZone(const ZoneSite* site, uint64_t begin, uint16_t depth)
	{
		const uint64_t end = Now();
		t_Thread.Depth = depth;

		ThreadBuffer& buffer = t_Thread.Get();
		if (!buffer.Zones)
			buffer.Zones = std::make_unique<std::array<Zone, ThreadBuffer::Capacity>>();

		const uint32_t written = buffer.Written.load(std::memory_order_relaxed);
		if (written - buffer.Read.load(std::memory_order_acquire) >= ThreadBuffer::Capacity)
		{
			buffer.Dropped.fetch_add(1, std::memory_order_relaxed);
			return;
		}
		(*buffer.Zones)[written % ThreadBuffer::Capacity] = { site, begin, end, depth, buffer.Lane };
		buffer.Written.store(written + 1, std::memory_order_release);
	}

	void SubmitGpuZones(std::string_view lane, std::vector<Zone> zones)
	{
		State& state = GetState();
		const std::lock_guard lock(state.Mutex);
		// Nothing drains these while no frame is running.
		if (state.PendingGpu.size() < 64)
			state.PendingGpu.emplace_back(std::string(lane), std::move(zones));
	}

	void SetRecording(bool recording)
	{
		if (IsRecording() == recording)
			return;

		State& state = GetState();
		state.FrameOpen = false;
		state.Current = {};

		// Whatever is still queued belongs to an earlier recording.
		std::vector<Zone> stale;
		Drain(state, stale);
		{
			const std::lock_guard lock(state.Mutex);
			state.PendingGpu.clear();
		}
		Recording.store(recording, std::memory_order_relaxed);
	}

	void BeginFrame(bool detailed)
	{
		if (!IsRecording())
			return;

		State& state = GetState();
		History& history = state.Recorded;
		const uint64_t now = Now();

		if (!state.FrameOpen)
		{
			// Zones that ended before the first frame have no frame to show in.
			std::vector<Zone> early;
			Drain(state, early);
		}
		else
		{
			Frame& frame = state.Current;
			frame.End = now;
			Drain(state, frame.Zones);

			std::vector<std::pair<std::string, std::vector<Zone>>> gpu;
			{
				const std::lock_guard lock(state.Mutex);
				gpu.swap(state.PendingGpu);
				history.Threads = state.Lanes;
			}
			for (auto& [lane, zones] : gpu)
			{
				auto found = std::find(history.GpuLanes.begin(), history.GpuLanes.end(), lane);
				if (found == history.GpuLanes.end())
					found = history.GpuLanes.insert(history.GpuLanes.end(), lane);
				const auto index = static_cast<uint16_t>(found - history.GpuLanes.begin());
				for (Zone zone : zones)
				{
					zone.Lane = index;
					frame.GpuZones.push_back(zone);
				}
			}

			// A background job can start in a recorded frame and finish in one that is not; it belongs
			// with the recorded one.
			if (!frame.Detailed && !frame.Zones.empty())
			{
				const auto recorded = std::find_if(history.Frames.rbegin(), history.Frames.rend(), [](const Frame& f) { return f.Detailed; });
				if (recorded != history.Frames.rend())
				{
					recorded->Zones.insert(recorded->Zones.end(), frame.Zones.begin(), frame.Zones.end());
					SortZones(recorded->Zones);
					history.ZoneCount += frame.Zones.size();
				}
				frame.Zones.clear();
			}
			SortZones(frame.Zones);
			history.ZoneCount += frame.Zones.size();
			history.Frames.push_back(std::move(frame));
			Trim(history);
		}

		state.Current = {};
		state.Current.Index = state.NextFrame++;
		state.Current.Begin = now;
		state.Current.Detailed = detailed;
		state.FrameOpen = true;
	}

	const History& GetHistory()
	{
		return GetState().Recorded;
	}

	void Clear()
	{
		State& state = GetState();
		History& history = state.Recorded;
		history.Frames.clear();
		history.ZoneCount = 0;
		history.DroppedZones = 0;
	}

}

// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

// No precompiled header: Tracy's server headers stay in this file, and it builds on its own.
// They reach windows.h, whose min and max macros would break std::min and std::max.
#ifndef NOMINMAX
	#define NOMINMAX
#endif
#include "TracySession.h"

#include "TracyFileRead.hpp"
#include "TracyFileWrite.hpp"
#include "TracyWorker.hpp"

#include <algorithm>
#include <chrono>
#include <future>
#include <limits>
#include <map>
#include <mutex>

#ifdef _WIN32
	#include <process.h>
#else
	#include <unistd.h>
#endif

namespace Lux {

	using ProfilerData::Zone;
	using ProfilerData::ZoneSite;

	namespace {

		// The client listens on 8086 and moves up when another profiled program already has it.
		constexpr uint16_t kFirstPort = 8086;
		constexpr uint16_t kPorts = 4;
		constexpr auto kConnectTimeout = std::chrono::seconds(2);
		constexpr int64_t kMemoryLimit = 1024ll * 1024 * 1024;
		constexpr uint16_t kMaxDepth = 64;
		constexpr int64_t kOpen = std::numeric_limits<int64_t>::max();

		uint64_t ProcessId()
		{
#ifdef _WIN32
			return static_cast<uint64_t>(_getpid());
#else
			return static_cast<uint64_t>(getpid());
#endif
		}

		int64_t EndOf(const tracy::ZoneEvent& zone) { return zone.IsEndValid() ? zone.End() : kOpen; }
		int64_t EndOf(const tracy::GpuEvent& zone) { return zone.CpuEnd() >= 0 ? zone.CpuEnd() : kOpen; }
		int64_t BeginOf(const tracy::ZoneEvent& zone) { return zone.Start(); }
		int64_t BeginOf(const tracy::GpuEvent& zone) { return zone.CpuStart(); }

		// Calls `visit` with every event that starts in [begin, end), parents first, skipping the
		// subtrees that cannot reach it. `depth` counts only the visited parents. Stops when `visit`
		// returns false.
		template<typename Event, typename Children, typename Visit>
		bool WalkList(const tracy::Vector<tracy::short_ptr<Event>>& list, int64_t begin, int64_t end, uint16_t depth, const Children& children, const Visit& visit);

		template<typename Event, typename Children, typename Visit>
		bool WalkOne(const Event& event, int64_t begin, int64_t end, uint16_t depth, const Children& children, const Visit& visit)
		{
			const bool inside = BeginOf(event) >= begin;
			if (inside && !visit(event, depth))
				return false;
			const auto* list = children(event);
			if (!list || list->empty() || depth >= kMaxDepth)
				return true;
			return WalkList(*list, begin, end, static_cast<uint16_t>(depth + (inside ? 1 : 0)), children, visit);
		}

		// Tracy keeps a list either as pointers or, once loaded from a file, as the events themselves.
		template<typename Event, typename Children, typename Visit>
		bool WalkList(const tracy::Vector<tracy::short_ptr<Event>>& list, int64_t begin, int64_t end, uint16_t depth, const Children& children, const Visit& visit)
		{
			// Siblings do not overlap, so they are sorted by end as well as by start.
			const auto walk = [&](const auto& events, const auto& deref)
			{
				auto it = std::partition_point(events.begin(), events.end(), [&](const auto& e) { return EndOf(deref(e)) <= begin; });
				for (; it != events.end(); ++it)
				{
					const Event& event = deref(*it);
					if (BeginOf(event) < 0 || BeginOf(event) >= end)
						break;
					if (!WalkOne(event, begin, end, depth, children, visit))
						return false;
				}
				return true;
			};
			if (list.is_magic())
				return walk(*reinterpret_cast<const tracy::Vector<Event>*>(&list), [](const Event& e) -> const Event& { return e; });
			return walk(list, [](const tracy::short_ptr<Event>& e) -> const Event& { return *e; });
		}

		auto CpuChildren(const tracy::Worker& worker)
		{
			return [&worker](const tracy::ZoneEvent& zone) { return zone.HasChildren() ? &worker.GetZoneChildren(zone.Child()) : nullptr; };
		}

		auto GpuChildren(const tracy::Worker& worker)
		{
			return [&worker](const tracy::GpuEvent& zone) { return zone.Child() >= 0 ? &worker.GetGpuChildren(zone.Child()) : nullptr; };
		}

	}

	struct TracySession::Impl
	{
		std::unique_ptr<tracy::Worker> Worker;
		std::future<std::unique_ptr<tracy::Worker>> Opening;

		uint16_t Port = 0;
		std::chrono::steady_clock::time_point ConnectStarted;

		std::vector<const tracy::ThreadData*> Threads; // in lane order, the main thread first
		const tracy::ThreadData* MainThread = nullptr;

		// Zone sites, shared by every zone of one source location and name.
		std::map<std::pair<int16_t, const char*>, std::unique_ptr<ZoneSite>> Sites;

		const ZoneSite* Site(int16_t location, const char* name)
		{
			auto& site = Sites[{ location, name }];
			if (!site)
			{
				const tracy::SourceLocation& source = Worker->GetSourceLocation(location);
				site = std::make_unique<ZoneSite>(ZoneSite{ name, Worker->GetString(source.function), Worker->GetString(source.file), source.line });
			}
			return site.get();
		}

		// A frame has zones of its own when the main thread did more than wait for the render thread.
		bool Detailed(int64_t begin, int64_t end) const
		{
			int found = 0;
			const auto count = [&found](const auto&, uint16_t) { return ++found < 2; };
			if (MainThread)
				WalkList(MainThread->timeline, begin, end, 0, CpuChildren(*Worker), count);
			else
			{
				for (const tracy::ThreadData* thread : Threads)
				{
					if (!WalkList(thread->timeline, begin, end, 0, CpuChildren(*Worker), count))
						break;
				}
			}
			return found >= 2;
		}
	};

	TracySession::TracySession() : m_Impl(std::make_unique<Impl>()) {}
	TracySession::~TracySession() = default;

	void TracySession::Reset()
	{
		m_Impl = std::make_unique<Impl>();
		m_Frames.clear();
		m_Threads.clear();
		m_GpuLanes.clear();
		m_Error.clear();
		m_Source.clear();
		m_State = State::Empty;
		m_Generation++;
	}

	void TracySession::Connect()
	{
		m_Impl->Worker = std::make_unique<tracy::Worker>("127.0.0.1", m_Impl->Port, kMemoryLimit);
		m_Impl->ConnectStarted = std::chrono::steady_clock::now();
		m_State = State::Connecting;
	}

	void TracySession::Record()
	{
		if (m_State == State::Opening)
			return;
		Reset();
		m_Source = "Live capture";
		m_Impl->Port = kFirstPort;
		Connect();
	}

	void TracySession::Stop()
	{
		if (m_State == State::Connecting)
			Clear();
		else if (m_State == State::Recording)
		{
			m_Impl->Worker->Disconnect();
			m_State = State::Stopping;
		}
	}

	void TracySession::Clear()
	{
		if (m_State != State::Opening)
			Reset();
	}

	std::string TracySession::Save(std::filesystem::path path)
	{
		if (m_State != State::Stopped || !m_Impl->Worker)
			return "Stop recording before saving.";
		if (path.extension() != ".tracy")
			path += ".tracy";

		std::unique_ptr<tracy::FileWrite> file(tracy::FileWrite::Open(path.string().c_str(), tracy::FileCompression::Zstd, 3));
		if (!file)
			return "Could not write " + path.string();
		const std::lock_guard lock(m_Impl->Worker->GetDataLock());
		m_Impl->Worker->Write(*file, false);
		file->Finish();
		return {};
	}

	void TracySession::Open(const std::filesystem::path& path)
	{
		if (m_State == State::Opening)
			return;
		Reset();
		m_Source = path.filename().string();
		m_State = State::Opening;
		m_Impl->Opening = std::async(std::launch::async, [name = path.string()]() -> std::unique_ptr<tracy::Worker>
		{
			std::unique_ptr<tracy::FileRead> file(tracy::FileRead::Open(name.c_str()));
			if (!file)
				return nullptr;
			return std::make_unique<tracy::Worker>(*file, tracy::EventType::All, false);
		});
	}

	void TracySession::Update()
	{
		switch (m_State)
		{
			case State::Opening:
			{
				if (m_Impl->Opening.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
					return;
				const std::string source = m_Source;
				try
				{
					m_Impl->Worker = m_Impl->Opening.get();
				}
				catch (const tracy::UnsupportedVersion&)
				{
					m_Error = source + " was saved by a newer Tracy.";
				}
				catch (const tracy::LegacyVersion&)
				{
					m_Error = source + " was saved by a Tracy too old to read.";
				}
				catch (const std::exception&)
				{
					m_Error = source + " is not a readable Tracy capture.";
				}
				if (!m_Impl->Worker)
				{
					if (m_Error.empty())
						m_Error = "Could not open " + source;
					m_State = State::Empty;
					return;
				}
				m_State = State::Stopped;
				ReadFrames(true);
				return;
			}
			case State::Connecting:
			{
				tracy::Worker& worker = *m_Impl->Worker;
				if (worker.HasData() && worker.GetPid() == ProcessId())
				{
					m_State = State::Recording;
					return;
				}
				// Another program answered, or nothing did: try the next port.
				if (!worker.HasData() && std::chrono::steady_clock::now() - m_Impl->ConnectStarted < kConnectTimeout)
					return;
				if (++m_Impl->Port < kFirstPort + kPorts)
				{
					Connect();
					return;
				}
				Reset();
				m_Error = "The editor's Tracy client did not answer. Close any Tracy window connected to it, then record again.";
				return;
			}
			case State::Recording:
				ReadFrames(false);
				if (!m_Impl->Worker->IsConnected())
				{
					m_Error = "Recording ended: the capture reached its 1 GB limit or the connection dropped.";
					m_State = State::Stopping;
				}
				return;
			case State::Stopping:
				if (m_Impl->Worker->IsConnected())
					return;
				m_State = State::Stopped;
				ReadFrames(true);
				return;
			default:
				return;
		}
	}

	void TracySession::ReadFrames(bool finished)
	{
		tracy::Worker& worker = *m_Impl->Worker;
		const std::lock_guard lock(worker.GetDataLock());

		// Lanes only ever get added at the end, so a frame already shown keeps its numbers.
		for (const tracy::ThreadData* thread : worker.GetThreadData())
		{
			if (std::find(m_Impl->Threads.begin(), m_Impl->Threads.end(), thread) == m_Impl->Threads.end())
				m_Impl->Threads.push_back(thread);
		}
		m_Threads.resize(m_Impl->Threads.size());
		for (size_t i = 0; i < m_Threads.size(); i++)
		{
			// A name can arrive after the thread's first zones.
			m_Threads[i] = worker.GetThreadName(m_Impl->Threads[i]->id);
			// Tracy calls the process's first thread "Main thread" whatever it named itself.
			if (!m_Impl->MainThread && (m_Threads[i] == "Main Thread" || m_Threads[i] == "Main thread"))
			{
				m_Impl->MainThread = m_Impl->Threads[i];
				m_Frames.clear(); // judged again now that it is known which thread to ask
			}
		}
		const auto& contexts = worker.GetGpuData();
		for (size_t i = m_GpuLanes.size(); i < contexts.size(); i++)
		{
			const auto& name = contexts[i]->name;
			m_GpuLanes.emplace_back(name.Active() ? worker.GetString(name) : "GPU " + std::to_string(i));
		}

		const tracy::FrameData* frames = worker.GetFramesBase();
		if (!frames)
			return;
		const size_t count = worker.GetFrameCount(*frames);
		// The first two frames span the connection, not real frames. While recording, the newest two are still
		// being filled: a frame's render work runs during the next one.
		const size_t complete = finished ? count : count > 2 ? count - 2 : 0;
		for (size_t i = m_Frames.size() + 2; i < complete; i++)
		{
			const int64_t begin = worker.GetFrameBegin(*frames, i);
			const int64_t end = std::max(begin, worker.GetFrameEnd(*frames, i));
			m_Frames.push_back({ static_cast<uint64_t>(begin), static_cast<uint64_t>(end), m_Impl->Detailed(begin, end) });
		}
	}

	ProfilerData::Frame TracySession::Load(size_t index) const
	{
		ProfilerData::Frame frame;
		if (index >= m_Frames.size() || !m_Impl->Worker)
			return frame;
		frame.Index = index;
		frame.Begin = m_Frames[index].Begin;
		frame.End = m_Frames[index].End;
		frame.Detailed = m_Frames[index].Detailed;
		// What a timed-only frame holds after a recorded one is that one's render work.
		if (!frame.Detailed && index > 0 && m_Frames[index - 1].Detailed)
			return frame;

		tracy::Worker& worker = *m_Impl->Worker;
		const std::lock_guard lock(worker.GetDataLock());

		const auto begin = static_cast<int64_t>(frame.Begin);
		// The render thread runs a frame behind, in a stretch the main thread only timed: those zones
		// belong to the frame that was recorded.
		const bool takesNext = m_Frames[index].Detailed && index + 1 < m_Frames.size() && !m_Frames[index + 1].Detailed;
		const int64_t end = static_cast<int64_t>(takesNext ? m_Frames[index + 1].End : frame.End);

		for (size_t lane = 0; lane < m_Impl->Threads.size(); lane++)
		{
			WalkList(m_Impl->Threads[lane]->timeline, begin, end, 0, CpuChildren(worker), [&](const tracy::ZoneEvent& event, uint16_t depth)
			{
				const int64_t zoneEnd = event.IsEndValid() ? event.End() : end;
				frame.Zones.push_back({ m_Impl->Site(event.SrcLoc(), worker.GetZoneName(event)), static_cast<uint64_t>(event.Start()),
					static_cast<uint64_t>(std::max(zoneEnd, event.Start())), depth, static_cast<uint16_t>(lane) });
				return true;
			});
		}

		const auto& contexts = worker.GetGpuData();
		int64_t gpuOrigin = kOpen;
		for (size_t lane = 0; lane < contexts.size(); lane++)
		{
			for (const auto& thread : contexts[lane]->threadData)
			{
				WalkList(thread.second.timeline, begin, end, 0, GpuChildren(worker), [&](const tracy::GpuEvent& event, uint16_t depth)
				{
					if (event.GpuStart() < 0 || event.GpuEnd() < event.GpuStart())
						return true;
					gpuOrigin = std::min(gpuOrigin, event.GpuStart());
					frame.GpuZones.push_back({ m_Impl->Site(event.SrcLoc(), worker.GetZoneName(event)), static_cast<uint64_t>(event.GpuStart()),
						static_cast<uint64_t>(event.GpuEnd()), depth, static_cast<uint16_t>(lane) });
					return true;
				});
			}
		}
		for (Zone& zone : frame.GpuZones)
		{
			zone.Begin -= static_cast<uint64_t>(gpuOrigin);
			zone.End -= static_cast<uint64_t>(gpuOrigin);
		}
		return frame;
	}

}

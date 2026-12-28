// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "ProfilerAnalysis.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace Lux {

	// The receiving half of Tracy, inside the editor: it connects to this process's own Tracy client
	// the way the Tracy program does, so the zones the engine already sends are kept here, and it
	// saves and opens the same .tracy files. Main thread only.
	//
	// Tracy serves one viewer at a time, so recording has to stop before the Tracy program can connect.
	class TracySession
	{
	public:
		enum class State { Empty, Connecting, Recording, Stopping, Stopped, Opening };

		struct FrameInfo
		{
			uint64_t Begin = 0; // nanoseconds
			uint64_t End = 0;
			bool Detailed = false; // zones were recorded
		};

		TracySession();
		~TracySession();

		// Drops the current capture and records a new one.
		void Record();
		// Ends the connection and keeps what was received.
		void Stop();
		void Clear();
		// Returns what went wrong, or nothing. Only while Stopped.
		std::string Save(std::filesystem::path path);
		// Reads a .tracy file in the background.
		void Open(const std::filesystem::path& path);

		// Call once per UI frame: advances the state and picks up the frames that are complete.
		void Update();

		State GetState() const { return m_State; }
		bool HasFrames() const { return !m_Frames.empty(); }
		// Why the last record or open failed, or empty.
		const std::string& Error() const { return m_Error; }
		// Where the capture came from: "Live capture" or the file's name.
		const std::string& Source() const { return m_Source; }

		const std::vector<FrameInfo>& Frames() const { return m_Frames; }
		// The zones of one frame, read from the capture.
		ProfilerData::Frame Load(size_t frame) const;
		const std::vector<std::string>& Threads() const { return m_Threads; }
		const std::vector<std::string>& GpuLanes() const { return m_GpuLanes; }
		// Changes whenever the frames are those of another capture.
		uint32_t Generation() const { return m_Generation; }

	private:
		struct Impl;

		void Reset();
		void Connect();
		void ReadFrames(bool finished);

		std::unique_ptr<Impl> m_Impl;
		State m_State = State::Empty;
		std::vector<FrameInfo> m_Frames;
		std::vector<std::string> m_Threads;
		std::vector<std::string> m_GpuLanes;
		std::string m_Error;
		std::string m_Source;
		uint32_t m_Generation = 0;
	};

}

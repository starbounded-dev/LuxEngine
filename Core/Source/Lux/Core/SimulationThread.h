// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Thread.h"

#include <condition_variable>
#include <functional>
#include <mutex>

namespace Lux {

	// Runs the game update on its own thread while the calling (main) thread submits the previous update's
	// FrameRenderPacket to the renderer. Fork and join: outside Fork the thread is idle, so events, editor
	// panels, scene changes and packet building stay serial on the main thread.
	//
	// While forked the simulation thread owns the scene ECS. The main thread may only submit packets.
	// Anything the update shares with submission (materials, asset loads) calls WaitForSubmission() first.
	class SimulationThread
	{
	public:
		SimulationThread() = default;
		~SimulationThread();

		// update() runs on the simulation thread, submit() here; both have finished on return.
		void Fork(std::function<void()> update, const std::function<void()>& submit);

		// True on a simulation thread.
		static bool IsCurrent();
		// True between the start and the end of a Fork, on any thread.
		static bool IsForked();
		// On the simulation thread: blocks until submit() has returned, so the rest of the update runs alone.
		// Does nothing elsewhere.
		static void WaitForSubmission();
		// True on the simulation thread once submit() has returned: the main thread only waits from then on, so this
		// thread may record render commands itself (Renderer::Submit).
		static bool OwnsSubmission();
		// Held around the loaded-asset map while forked; an empty lock otherwise.
		static std::unique_lock<std::recursive_mutex> LockAssets();

	private:
		void ThreadFunc();
		void Terminate();

		Thread m_Thread{ "Simulation Thread" };
		std::mutex m_Mutex;
		std::condition_variable m_CV;
		std::function<void()> m_Work;
		bool m_Submitted = true;
		bool m_Running = false;
	};

}

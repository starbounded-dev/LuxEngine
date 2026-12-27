// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "Lux/Debug/Profiler.h"
#include "SimulationThread.h"

#include <atomic>

namespace Lux {

	namespace
	{
		thread_local SimulationThread* t_Current = nullptr;
		std::atomic<bool> s_Forked = false;
		std::recursive_mutex s_AssetMutex;
	}

	SimulationThread::~SimulationThread()
	{
		Terminate();
	}

	bool SimulationThread::IsCurrent() { return t_Current != nullptr; }
	bool SimulationThread::IsForked() { return s_Forked.load(std::memory_order_acquire); }

	void SimulationThread::WaitForSubmission()
	{
		if (SimulationThread* self = t_Current)
		{
			LUX_PROFILE_SCOPE_NOSTACK("SimulationThread::WaitForSubmission");
			std::unique_lock lock(self->m_Mutex);
			self->m_CV.wait(lock, [self]() { return self->m_Submitted; });
		}
	}

	bool SimulationThread::OwnsSubmission()
	{
		if (SimulationThread* self = t_Current)
		{
			std::scoped_lock lock(self->m_Mutex);
			return self->m_Submitted;
		}
		return false;
	}

	std::unique_lock<std::recursive_mutex> SimulationThread::LockAssets()
	{
		return IsForked() ? std::unique_lock(s_AssetMutex) : std::unique_lock<std::recursive_mutex>();
	}

	void SimulationThread::Fork(std::function<void()> update, const std::function<void()>& submit)
	{
		LUX_PROFILE_SCOPE_NOSTACK("SimulationThread::Fork");
		if (!m_Running)
		{
			m_Running = true;
			m_Thread.Dispatch([this]() { ThreadFunc(); });
		}

		s_Forked.store(true, std::memory_order_release);
		{
			std::scoped_lock lock(m_Mutex);
			m_Work = std::move(update);
			m_Submitted = false;
		}
		m_CV.notify_all();

		submit();

		{
			std::unique_lock lock(m_Mutex);
			LUX_PROFILE_SCOPE_NOSTACK("SimulationThread::WaitForUpdate");
			m_Submitted = true;
			m_CV.notify_all();
			m_CV.wait(lock, [this]() { return !m_Work; });
		}
		s_Forked.store(false, std::memory_order_release);
	}

	void SimulationThread::Terminate()
	{
		if (!m_Running)
			return;

		{
			std::scoped_lock lock(m_Mutex);
			m_Running = false;
		}
		m_CV.notify_all();
		m_Thread.Join();
	}

	void SimulationThread::ThreadFunc()
	{
		t_Current = this;
		std::unique_lock lock(m_Mutex);
		for (;;)
		{
			{
				LUX_PROFILE_SCOPE_NOSTACK("SimulationThread::WaitForWork");
				m_CV.wait(lock, [this]() { return m_Work || !m_Running; });
			}
			if (!m_Running)
				return;

			lock.unlock();
			{
				LUX_PROFILE_SCOPE_NOSTACK("SimulationThread::Update");
				m_Work(); // not replaced while it runs: Fork waits for it to be cleared
			}
			lock.lock();
			m_Work = nullptr;
			m_CV.notify_all();
		}
	}

}

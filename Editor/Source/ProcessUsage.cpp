// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "ProcessUsage.h"

#include <algorithm>
#include <chrono>
#include <thread>

#ifdef LUX_PLATFORM_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <Psapi.h>
#else
#include <unistd.h>

#include <ctime>
#include <fstream>
#endif

namespace Lux
{
	namespace
	{
		double CPUSeconds()
		{
#ifdef LUX_PLATFORM_WINDOWS
			FILETIME created, exited, kernel, user;
			if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user))
				return 0.0;
			const auto seconds = [](const FILETIME& time)
			{ return static_cast<double>((static_cast<uint64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime) * 1e-7; };
			return seconds(kernel) + seconds(user);
#else
			timespec time{};
			clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &time);
			return static_cast<double>(time.tv_sec) + static_cast<double>(time.tv_nsec) * 1e-9;
#endif
		}

		uint64_t ResidentBytes()
		{
#ifdef LUX_PLATFORM_WINDOWS
			PROCESS_MEMORY_COUNTERS counters{};
			return K32GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)) ? counters.WorkingSetSize : 0;
#else
			std::ifstream statm("/proc/self/statm");
			uint64_t total = 0, resident = 0;
			statm >> total >> resident;
			return resident * static_cast<uint64_t>(sysconf(_SC_PAGESIZE));
#endif
		}
	} // namespace

	ProcessUsage GetProcessUsage()
	{
		using Clock = std::chrono::steady_clock;
		static ProcessUsage usage{ResidentBytes(), 0.0f};
		static Clock::time_point last = Clock::now();
		static double lastCPU = CPUSeconds();

		const Clock::time_point now = Clock::now();
		const double elapsed = std::chrono::duration<double>(now - last).count();
		if (elapsed >= 1.0)
		{
			const double cpu = CPUSeconds();
			const double cores = std::max(1u, std::thread::hardware_concurrency());
			usage = {ResidentBytes(), static_cast<float>(std::clamp((cpu - lastCPU) / (elapsed * cores) * 100.0, 0.0, 100.0))};
			last = now;
			lastCPU = cpu;
		}
		return usage;
	}
}

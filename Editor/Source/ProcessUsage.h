// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include <cstdint>

namespace Lux
{
	struct ProcessUsage
	{
		uint64_t Memory = 0; // bytes of physical memory this process holds
		float CPU = 0.0f;	 // percent of all cores this process used
	};

	// This process's usage, measured at most once a second. Zero where it cannot be read. Main thread only.
	ProcessUsage GetProcessUsage();
}

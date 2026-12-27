// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include <filesystem>
#include <string>

// The real Tracy profiler window, which is a separate program: finding it, installing the version
// that matches the engine's Tracy client, and opening it on this process.
namespace Lux::TracyViewer {

	std::string Version();
	// The profiler's executable, or empty when it is not installed.
	std::filesystem::path Find();
	// Tracy publishes Windows binaries only.
	bool CanInstall();
	std::filesystem::path InstallDirectory();
	// Downloads Tracy's official release, checks it against a pinned SHA-256 and unpacks it. Blocks,
	// so call it from a worker thread. Returns an error, or nothing when it worked.
	std::string Install();
	// Starts the profiler connected to this machine and leaves it running. Returns an error, or nothing.
	std::string Launch(const std::filesystem::path& executable);

}

// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Scene/Scene.h"

#include <filesystem>

// Autosave writes a recovery copy under the project's Cache folder. The user's scene file is only
// ever written by an explicit save.
namespace Lux::SceneRecovery {

	// Where the copy of `scenePath` lives; an empty path is the not-yet-saved scene.
	std::filesystem::path PathFor(const std::filesystem::path& cacheDirectory, const std::filesystem::path& assetDirectory,
		const std::filesystem::path& scenePath);

	bool Write(const Ref<Scene>& scene, const std::filesystem::path& recoveryPath);

	// True when a copy exists that the scene file has not caught up with.
	bool IsNewer(const std::filesystem::path& recoveryPath, const std::filesystem::path& sceneFile);

	// Null when the copy cannot be read.
	Ref<Scene> Load(const std::filesystem::path& recoveryPath);

	void Remove(const std::filesystem::path& recoveryPath);

#ifndef LUX_DIST
	bool RunSelfTests(const std::filesystem::path& directory, std::vector<std::string>& failures);
#endif

}

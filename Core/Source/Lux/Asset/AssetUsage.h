// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

// Who uses an asset, and keeping those references right after a rename or move. Project files save a
// reference as an Assets-relative path (AssetReference.h) or, in older files, as the handle number;
// only paths need rewriting.

#include "Lux/Asset/Asset.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Lux::AssetUsage
{
	struct Target
	{
		AssetHandle Handle = 0;
		std::string Path; // Assets-relative, generic separators
	};

	// Old and new Assets-relative generic path.
	using Move = std::pair<std::string, std::string>;

	// True when a project document holds the target as a whole value, by path or by handle.
	bool Uses(std::string_view document, const Target& target);
	// Replaces every whole-value occurrence of an old path. True when something changed.
	bool RewritePaths(std::string& document, const std::vector<Move>& moves);

	// Files of the project (scenes, prefabs, materials, the .luxproj, ...) that use any target,
	// without the targets' own files. C# sources that name one by path are listed too, and for a
	// texture the model files (FBX, DAE, MTL, glTF) that name its filename.
	// shortcut: reads every text asset on the calling thread, index it if a large project makes the
	// delete dialog stall.
	std::vector<std::filesystem::path> FindReferencingFiles(const std::filesystem::path& projectDirectory,
		const std::filesystem::path& assetDirectory, const std::vector<Target>& targets);

	// Rewrites the saved paths on disk; C# and model files are never touched. Returns the files written.
	size_t RewriteReferencingFiles(const std::filesystem::path& projectDirectory,
		const std::filesystem::path& assetDirectory, const std::vector<Move>& moves);
}

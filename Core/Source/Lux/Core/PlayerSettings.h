// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

// What the player of an exported game chose in its options menu (C# Lux.GameSettings). Only choices are kept, so
// anything the player never touched keeps following the game's export and project settings. Main thread only.
// Volumes are not here: AudioAccessibility already saves them.
namespace Lux::PlayerSettings {

	// Mirrored by ScriptCore/Source/Lux/GameSettings.cs.
	enum Option : int32_t
	{
		Fullscreen = 0,
		Width,
		Height,
		VSync,
		FrameRateLimit, // 0 is unlimited
		FirstQuality,   // one per QualityCategory, in its order, with values Low (0) to Cinematic (4)
		Count = FirstQuality + 7
	};

	// The file of a game, in the user's persistent storage.
	std::filesystem::path FilePath(const std::string& gameName);
	// Starts over from that file (a missing or broken one means no choices). Never called by the editor, whose
	// choices therefore live in memory only.
	void Open(const std::filesystem::path& file);
	// Drops every choice and forgets the file.
	void Close();

	std::optional<uint32_t> Get(int32_t option);
	// False for an unknown option or a value outside its range.
	bool Set(int32_t option, uint32_t value);
	// Writes the choices. True without writing when no file is open (the editor).
	bool Save();
	// Changes whenever a choice does, so the player can apply it.
	uint32_t Revision();

}

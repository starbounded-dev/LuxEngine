// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace Lux {

	// One thing that drives an action. Its text form is used everywhere (project file, player file, scripts):
	// "Key:Space", "Mouse:Left", "Button:South", "Axis:LeftX", with a leading '-' for the negative direction.
	struct InputBinding
	{
		enum class Source : uint8_t { Key, Mouse, Button, Axis };

		Source Type = Source::Key;
		int32_t Code = 0;
		bool Negative = false;

		bool operator==(const InputBinding&) const = default;
	};

	// A named input of the game, edited in Project Settings > Input.
	struct InputAction
	{
		std::string Name;
		std::vector<InputBinding> Bindings;

		bool operator==(const InputAction&) const = default;
	};

	namespace InputBindings {

		std::string ToString(const InputBinding& binding);
		// False, leaving `binding` alone, for a text that names no input.
		bool FromString(std::string_view text, InputBinding& binding);
		// Every input a binding can name, in the order the editor lists them.
		const std::vector<InputBinding>& All();

	}

}

// The state of the active project's actions, and what the player rebound. Main thread only.
namespace Lux::InputActions {

	// Samples every action; called once per frame after events are polled.
	void Update();

	// -1..1: the sum of the action's bindings. 0 for an unknown action.
	float GetValue(std::string_view action);
	bool IsDown(std::string_view action);
	bool WasPressed(std::string_view action);
	bool WasReleased(std::string_view action);

	// The player's bindings if they rebound the action, else the project's.
	std::vector<InputBinding> GetBindings(std::string_view action);
	// False for an unknown action. An empty list unbinds it.
	bool SetBindings(std::string_view action, std::vector<InputBinding> bindings);
	void ResetBindings(std::string_view action);

	// For a "press a key" rebind screen: call every frame while listening. True once an input that was
	// not already held when listening started is pressed. Meanwhile, and until that input is let go, game UI
	// and editor shortcuts ignore input (IsCapturing).
	bool Capture(InputBinding& binding);
	bool IsCapturing();

	// The player's file of a game, in the user's persistent storage.
	std::filesystem::path FilePath(const std::string& gameName);
	// Starts over from that file (a missing or broken one means no rebinds). Never called by the editor,
	// whose rebinds therefore live in memory until Play stops.
	void Open(const std::filesystem::path& file);
	void Close();
	// Writes the rebinds. True without writing when no file is open (the editor).
	bool Save();

}

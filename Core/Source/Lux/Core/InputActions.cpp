// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "InputActions.h"

#include "Lux/Core/Input.h"
#include "Lux/Project/Project.h"
#include "Lux/Serialization/Yaml.h"
#include "Lux/Utilities/FileSystem.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <span>

namespace Lux::InputBindings {

	namespace
	{
		// Names match the C# KeyCode, MouseButton, GamepadButton and GamepadAxis enums.
		struct Named { const char* Name; int32_t Code; };

#define K(name) { #name, static_cast<int32_t>(KeyCode::name) }
		constexpr Named s_Keys[] = {
			K(Space), K(Enter), K(Escape), K(Tab), K(Backspace),
			K(A), K(B), K(C), K(D), K(E), K(F), K(G), K(H), K(I), K(J), K(K), K(L), K(M),
			K(N), K(O), K(P), K(Q), K(R), K(S), K(T), K(U), K(V), K(W), K(X), K(Y), K(Z),
			K(D0), K(D1), K(D2), K(D3), K(D4), K(D5), K(D6), K(D7), K(D8), K(D9),
			K(Up), K(Down), K(Left), K(Right),
			K(LeftShift), K(LeftControl), K(LeftAlt), K(RightShift), K(RightControl), K(RightAlt),
			K(F1), K(F2), K(F3), K(F4), K(F5), K(F6), K(F7), K(F8), K(F9), K(F10), K(F11), K(F12),
			K(Apostrophe), K(Comma), K(Minus), K(Period), K(Slash), K(Semicolon), K(Equal),
			K(LeftBracket), K(Backslash), K(RightBracket), K(GraveAccent), K(World1), K(World2),
			K(Insert), K(Delete), K(PageUp), K(PageDown), K(Home), K(End),
			K(CapsLock), K(ScrollLock), K(NumLock), K(PrintScreen), K(Pause), K(Menu),
			K(KP0), K(KP1), K(KP2), K(KP3), K(KP4), K(KP5), K(KP6), K(KP7), K(KP8), K(KP9),
			K(KPDecimal), K(KPDivide), K(KPMultiply), K(KPSubtract), K(KPAdd), K(KPEnter), K(KPEqual),
			K(LeftSuper), K(RightSuper)
		};
#undef K

		constexpr Named s_Mouse[] = { { "Left", 0 }, { "Right", 1 }, { "Middle", 2 }, { "Button3", 3 }, { "Button4", 4 } };

		constexpr Named s_Buttons[] = {
			{ "South", 0 }, { "East", 1 }, { "West", 2 }, { "North", 3 }, { "LeftBumper", 4 }, { "RightBumper", 5 },
			{ "Back", 6 }, { "Start", 7 }, { "Guide", 8 }, { "LeftStick", 9 }, { "RightStick", 10 },
			{ "DPadUp", 11 }, { "DPadRight", 12 }, { "DPadDown", 13 }, { "DPadLeft", 14 }
		};

		constexpr Named s_Axes[] = {
			{ "LeftX", 0 }, { "LeftY", 1 }, { "RightX", 2 }, { "RightY", 3 }, { "LeftTrigger", 4 }, { "RightTrigger", 5 }
		};

		struct Kind { const char* Prefix; InputBinding::Source Type; std::span<const Named> Names; };

		// In the order of InputBinding::Source.
		const Kind s_Kinds[] = {
			{ "Key:", InputBinding::Source::Key, s_Keys },
			{ "Mouse:", InputBinding::Source::Mouse, s_Mouse },
			{ "Button:", InputBinding::Source::Button, s_Buttons },
			{ "Axis:", InputBinding::Source::Axis, s_Axes }
		};
	}

	std::string ToString(const InputBinding& binding)
	{
		const Kind& kind = s_Kinds[static_cast<size_t>(binding.Type) % std::size(s_Kinds)];
		for (const Named& named : kind.Names)
		{
			if (named.Code == binding.Code)
				return std::string(binding.Negative ? "-" : "") + kind.Prefix + named.Name;
		}
		return {};
	}

	bool FromString(std::string_view text, InputBinding& binding)
	{
		const bool negative = text.starts_with('-');
		if (negative)
			text.remove_prefix(1);

		for (const Kind& kind : s_Kinds)
		{
			if (!text.starts_with(kind.Prefix))
				continue;

			const std::string_view name = text.substr(std::string_view(kind.Prefix).size());
			for (const Named& named : kind.Names)
			{
				if (name == named.Name)
				{
					binding = { kind.Type, named.Code, negative };
					return true;
				}
			}
			return false;
		}
		return false;
	}

	const std::vector<InputBinding>& All()
	{
		static const std::vector<InputBinding> s_All = []
		{
			std::vector<InputBinding> all;
			for (const Kind& kind : s_Kinds)
			{
				for (const Named& named : kind.Names)
					all.push_back({ kind.Type, named.Code, false });
			}
			return all;
		}();
		return s_All;
	}

}

namespace Lux::InputActions {

	namespace
	{
		constexpr float c_DownThreshold = 0.5f;

		struct State
		{
			float Value = 0.0f;
			bool Down = false;
			bool WasDown = false;
			uint64_t Frame = 0;
		};

		std::map<std::string, State, std::less<>> s_States;
		std::map<std::string, std::vector<InputBinding>, std::less<>> s_Rebinds;
		std::filesystem::path s_File;

		uint64_t s_Frame = 0;
		uint64_t s_CaptureFrame = 0;
		std::vector<InputBinding> s_HeldAtCapture;
		// The input Capture just returned: the rebind screen still owns it until it has been let go for a frame.
		std::optional<InputBinding> s_Captured;
		bool s_CapturedReleased = false;

		const InputAction* FindAction(std::string_view name)
		{
			const auto project = Project::GetActive();
			if (!project)
				return nullptr;

			for (const InputAction& action : project->GetConfig().InputActionList)
			{
				if (action.Name == name)
					return &action;
			}
			return nullptr;
		}

		// How far the input is pushed, before the binding's direction.
		float Read(const InputBinding& binding)
		{
			switch (binding.Type)
			{
				case InputBinding::Source::Key:    return Input::IsKeyDown(static_cast<KeyCode>(binding.Code)) ? 1.0f : 0.0f;
				case InputBinding::Source::Mouse:  return Input::IsMouseButtonDown(static_cast<MouseButton>(binding.Code)) ? 1.0f : 0.0f;
				case InputBinding::Source::Button: return Input::IsGamepadButtonDown(static_cast<GamepadButton>(binding.Code)) ? 1.0f : 0.0f;
				case InputBinding::Source::Axis:   return Input::GetGamepadAxis(static_cast<GamepadAxis>(binding.Code));
			}
			return 0.0f;
		}

		const std::vector<InputBinding>& BindingsOf(const InputAction& action)
		{
			const auto rebind = s_Rebinds.find(action.Name);
			return rebind != s_Rebinds.end() ? rebind->second : action.Bindings;
		}
	}

	void Update()
	{
		s_Frame++;

		if (s_Captured)
		{
			if (std::abs(Read(*s_Captured)) >= c_DownThreshold)
				s_CapturedReleased = false;
			else if (std::exchange(s_CapturedReleased, true))
				s_Captured.reset();
		}

		const auto project = Project::GetActive();
		if (!project)
		{
			s_States.clear();
			return;
		}

		for (const InputAction& action : project->GetConfig().InputActionList)
		{
			float value = 0.0f;
			for (const InputBinding& binding : BindingsOf(action))
				value += Read(binding) * (binding.Negative ? -1.0f : 1.0f);
			value = std::clamp(value, -1.0f, 1.0f);

			const bool down = std::abs(value) >= c_DownThreshold;
			const auto [entry, added] = s_States.try_emplace(action.Name);
			State& state = entry->second;
			// Two actions with one name: the first one counts, as for the bindings.
			if (!added && state.Frame == s_Frame)
				continue;
			state.Frame = s_Frame;
			// An action seen for the first time (or just rebound) does not count what is already held as a press.
			state.WasDown = added ? down : state.Down;
			state.Down = down;
			state.Value = value;
		}
	}

	float GetValue(std::string_view action)
	{
		const auto state = s_States.find(action);
		return state != s_States.end() ? state->second.Value : 0.0f;
	}

	bool IsDown(std::string_view action)
	{
		const auto state = s_States.find(action);
		return state != s_States.end() && state->second.Down;
	}

	bool WasPressed(std::string_view action)
	{
		const auto state = s_States.find(action);
		return state != s_States.end() && state->second.Down && !state->second.WasDown;
	}

	bool WasReleased(std::string_view action)
	{
		const auto state = s_States.find(action);
		return state != s_States.end() && !state->second.Down && state->second.WasDown;
	}

	std::vector<InputBinding> GetBindings(std::string_view action)
	{
		const InputAction* found = FindAction(action);
		return found ? BindingsOf(*found) : std::vector<InputBinding>{};
	}

	bool SetBindings(std::string_view action, std::vector<InputBinding> bindings)
	{
		if (!FindAction(action))
			return false;

		s_Rebinds.insert_or_assign(std::string(action), std::move(bindings));
		if (const auto state = s_States.find(action); state != s_States.end())
			s_States.erase(state);
		return true;
	}

	void ResetBindings(std::string_view action)
	{
		if (const auto rebind = s_Rebinds.find(action); rebind != s_Rebinds.end())
			s_Rebinds.erase(rebind);
		if (const auto state = s_States.find(action); state != s_States.end())
			s_States.erase(state);
	}

	bool Capture(InputBinding& binding)
	{
		// Not called on the previous frame: a new listen, so note what is held already.
		const bool start = s_CaptureFrame == 0 || s_Frame > s_CaptureFrame + 1;
		s_CaptureFrame = s_Frame;

		std::vector<InputBinding> held;
		for (InputBinding candidate : InputBindings::All())
		{
			const float value = Read(candidate);
			if (std::abs(value) < c_DownThreshold)
				continue;
			candidate.Negative = value < 0.0f;
			held.push_back(candidate);
		}

		if (start)
		{
			s_Captured.reset();
			s_HeldAtCapture = std::move(held);
			return false;
		}

		// An input held at the start counts again once it has been let go.
		std::erase_if(s_HeldAtCapture, [&held](const InputBinding& before) { return std::find(held.begin(), held.end(), before) == held.end(); });
		for (const InputBinding& candidate : held)
		{
			if (std::find(s_HeldAtCapture.begin(), s_HeldAtCapture.end(), candidate) == s_HeldAtCapture.end())
			{
				binding = candidate;
				s_CaptureFrame = 0;
				s_Captured = candidate;
				s_CapturedReleased = false;
				return true;
			}
		}
		return false;
	}

	bool IsCapturing()
	{
		return s_Captured || (s_CaptureFrame != 0 && s_Frame <= s_CaptureFrame + 1);
	}

	std::filesystem::path FilePath(const std::string& gameName)
	{
		return FileSystem::GetPersistentStoragePath() / "InputBindings" / (FileSystem::ToFileName(gameName) + ".yaml");
	}

	void Open(const std::filesystem::path& file)
	{
		Close();
		s_File = file;
		if (!FileSystem::Exists(file))
			return;

		try
		{
			for (const auto& entry : Yaml::LoadFile(file.string()))
			{
				std::vector<InputBinding> bindings;
				for (const auto& node : entry.second)
				{
					InputBinding binding;
					if (InputBindings::FromString(node.as<std::string>(), binding))
						bindings.push_back(binding);
					else
						LUX_CORE_WARN_TAG("Core", "Ignoring the unknown input '{}' in '{}'", node.as<std::string>(), file.string());
				}
				s_Rebinds.insert_or_assign(entry.first.as<std::string>(), std::move(bindings));
			}
		}
		catch (const std::exception& e)
		{
			LUX_CORE_WARN_TAG("Core", "Cannot read the input bindings '{}': {}", file.string(), e.what());
			s_Rebinds.clear();
		}
	}

	void Close()
	{
		s_Rebinds.clear();
		s_States.clear();
		s_File.clear();
		s_Captured.reset();
	}

	bool Save()
	{
		if (s_File.empty())
			return true;

		Yaml::Writer out;
		out << Yaml::BeginMap;
		for (const auto& [action, bindings] : s_Rebinds)
		{
			out << Yaml::Key << action << Yaml::Value << Yaml::BeginSeq;
			for (const InputBinding& binding : bindings)
				out << InputBindings::ToString(binding);
			out << Yaml::EndSeq;
		}
		out << Yaml::EndMap;

		std::error_code error;
		std::filesystem::create_directories(s_File.parent_path(), error);
		if (error || !FileSystem::WriteFileAtomically(s_File, out.c_str()))
		{
			LUX_CORE_ERROR_TAG("Core", "Cannot save the input bindings '{}'", s_File.string());
			return false;
		}
		return true;
	}

}

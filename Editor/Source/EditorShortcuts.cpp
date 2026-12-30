// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "EditorShortcuts.h"

#include <imgui/imgui.h>

#include <array>
#include <charconv>
#include <format>

namespace Lux::EditorShortcuts {

	namespace
	{
		constexpr size_t k_ActionCount = static_cast<size_t>(Action::Count);
		constexpr const char* k_SettingPrefix = "Editor.Shortcut.";
		constexpr const char* k_Unbound = "None";
		constexpr const char* k_Default = "Default";

		struct Entry
		{
			const char* Id;   // settings key: never rename
			const char* Name;
			Chord Default;
		};

		constexpr Entry k_Entries[] = {
			{ "NewScene",       "New Scene",              { Key::N, true } },
			{ "OpenProject",    "Open Project",           { Key::O, true } },
			{ "SaveScene",      "Save Scene",             { Key::S, true } },
			{ "SaveSceneAs",    "Save Scene As",          { Key::S, true, true } },
			{ "Undo",           "Undo",                   { Key::Z, true } },
			{ "Redo",           "Redo",                   { Key::Z, true, true } },
			{ "RedoAlternate",  "Redo (second shortcut)", { Key::Y, true } },
			{ "Duplicate",      "Duplicate Entity",       { Key::D, true } },
			{ "ReloadScripts",  "Reload C# Assembly",     { Key::R, true } },
			{ "ReloadShaders",  "Reload All Shaders",     { Key::R, true, true } },
			{ "GizmoNone",      "Tool: Select",           { Key::Q } },
			{ "GizmoTranslate", "Tool: Move",             { Key::W } },
			{ "GizmoRotate",    "Tool: Rotate",           { Key::E } },
			{ "GizmoScale",     "Tool: Scale",            { Key::R } },
			{ "BookmarkEntity", "Bookmark Selected",      { Key::B, true } },
			{ "CommandPalette", "Command Palette",        { Key::P, true, true } },
			{ "Manual",         "Manual",                 { Key::F1 } },
			{ "PauseGame",      "Pause / Resume",         { Key::F9 } },
			{ "StepFrame",      "Step One Frame",         { Key::F10 } },
			{ "ToolSculpt",     "Tool: Sculpt Terrain",   { Key::T } },
			{ "ToolPaintTerrain", "Tool: Paint Terrain",  { Key::Y } },
			{ "ToolGrass",      "Tool: Grass and Meshes", { Key::G } },
			{ "ToolRiver",      "Tool: River",            { Key::V } },
			{ "ToolMist",       "Tool: Mist",             { Key::M } },
			{ "ToolTiles",      "Tool: Tiles",            { Key::L } },
			{ "ToolCollider2D", "Tool: 2D Collider",      { Key::C } },
			{ "BrushSmaller",   "Brush: Smaller",         { Key::LeftBracket } },
			{ "BrushLarger",    "Brush: Larger",          { Key::RightBracket } },
			{ "SceneFocus",     "Scene Focus",            { Key::F11 } },
		};
		static_assert(std::size(k_Entries) == k_ActionCount, "One entry per action.");

		struct NamedKey
		{
			KeyCode Key;
			const char* Name;
		};

		// Letters, digits and F-keys are generated; everything else a chord may use is listed.
		constexpr NamedKey k_NamedKeys[] = {
			{ Key::Space, "Space" }, { Key::Apostrophe, "'" }, { Key::Comma, "," }, { Key::Minus, "-" },
			{ Key::Period, "." }, { Key::Slash, "/" }, { Key::Semicolon, ";" }, { Key::Equal, "=" },
			{ Key::LeftBracket, "[" }, { Key::Backslash, "\\" }, { Key::RightBracket, "]" }, { Key::GraveAccent, "`" },
			{ Key::Enter, "Enter" }, { Key::Tab, "Tab" }, { Key::Backspace, "Backspace" }, { Key::Insert, "Insert" },
			{ Key::Delete, "Delete" }, { Key::Right, "Right" }, { Key::Left, "Left" }, { Key::Down, "Down" },
			{ Key::Up, "Up" }, { Key::PageUp, "PageUp" }, { Key::PageDown, "PageDown" }, { Key::Home, "Home" },
			{ Key::End, "End" },
		};

		std::string KeyName(KeyCode key)
		{
			const int code = static_cast<int>(key);
			if ((code >= static_cast<int>(Key::A) && code <= static_cast<int>(Key::Z)) ||
				(code >= static_cast<int>(Key::D0) && code <= static_cast<int>(Key::D9)))
				return std::string(1, static_cast<char>(code));
			if (code >= static_cast<int>(Key::F1) && code <= static_cast<int>(Key::F12))
				return std::format("F{}", code - static_cast<int>(Key::F1) + 1);
			for (const NamedKey& named : k_NamedKeys)
				if (named.Key == key)
					return named.Name;
			return {};
		}

		KeyCode KeyFromName(std::string_view name)
		{
			if (name.size() == 1 && ((name[0] >= 'A' && name[0] <= 'Z') || (name[0] >= '0' && name[0] <= '9')))
				return static_cast<KeyCode>(name[0]);
			if (name.size() > 1 && name[0] == 'F')
			{
				int number = 0;
				const auto [end, error] = std::from_chars(name.data() + 1, name.data() + name.size(), number);
				if (error == std::errc{} && end == name.data() + name.size() && number >= 1 && number <= 12)
					return static_cast<KeyCode>(static_cast<int>(Key::F1) + number - 1);
			}
			for (const NamedKey& named : k_NamedKeys)
				if (name == named.Name)
					return named.Key;
			return static_cast<KeyCode>(0);
		}

		std::array<Chord, k_ActionCount> DefaultChords()
		{
			std::array<Chord, k_ActionCount> chords;
			for (size_t i = 0; i < k_ActionCount; i++)
				chords[i] = k_Entries[i].Default;
			return chords;
		}

		std::array<Chord, k_ActionCount> s_Chords = DefaultChords();
		Action s_Capturing = Action::Count;
		int s_CaptureFrame = 0;
		std::string s_CaptureNotice;
	}

	const char* Name(Action action)
	{
		return k_Entries[static_cast<size_t>(action)].Name;
	}

	const Chord& Get(Action action)
	{
		return s_Chords[static_cast<size_t>(action)];
	}

	bool IsDefault(Action action)
	{
		return Get(action) == k_Entries[static_cast<size_t>(action)].Default;
	}

	std::string ToString(const Chord& chord)
	{
		if (!chord.IsBound())
			return {};
		std::string text;
		if (chord.Ctrl)
			text += "Ctrl+";
		if (chord.Shift)
			text += "Shift+";
		if (chord.Alt)
			text += "Alt+";
		return text + KeyName(chord.Key);
	}

	std::string Label(Action action)
	{
		return ToString(Get(action));
	}

	Chord Parse(std::string_view text)
	{
		Chord chord;
		const auto take = [&text](std::string_view prefix)
		{
			if (!text.starts_with(prefix))
				return false;
			text.remove_prefix(prefix.size());
			return true;
		};
		chord.Ctrl = take("Ctrl+");
		chord.Shift = take("Shift+");
		chord.Alt = take("Alt+");
		chord.Key = KeyFromName(text);
		return chord.IsBound() ? chord : Chord{};
	}

	bool IsReserved(const Chord& chord)
	{
		const bool digit = chord.Key >= Key::D1 && chord.Key <= Key::D9;
		// Ctrl+1-9 workspaces, Ctrl+Shift+1-9 and 1-9 camera bookmarks.
		return digit && !chord.Alt && (chord.Ctrl || !chord.Shift);
	}

	Action Find(const Chord& chord)
	{
		if (chord.IsBound())
			for (size_t i = 0; i < k_ActionCount; i++)
				if (s_Chords[i] == chord)
					return static_cast<Action>(i);
		return Action::Count;
	}

	bool Set(Action action, Chord chord, Action& displaced)
	{
		displaced = Action::Count;
		if (IsReserved(chord))
			return false;
		const Action holder = Find(chord);
		if (holder != Action::Count && holder != action)
		{
			s_Chords[static_cast<size_t>(holder)] = {};
			displaced = holder;
		}
		s_Chords[static_cast<size_t>(action)] = chord;
		return true;
	}

	void Reset(Action action, Action& displaced)
	{
		Set(action, k_Entries[static_cast<size_t>(action)].Default, displaced);
		s_CaptureNotice = displaced == Action::Count
			? std::string{}
			: std::format("{} was removed from {}.", Label(action), Name(displaced));
	}

	void ResetAll()
	{
		s_Chords = DefaultChords();
	}

	void Load(const ApplicationSettings& settings)
	{
		ResetAll();
		for (size_t i = 0; i < k_ActionCount; i++)
		{
			const std::string text = settings.Get(std::string(k_SettingPrefix) + k_Entries[i].Id, k_Default);
			if (text == k_Default)
				continue;
			const Chord chord = Parse(text);
			if (text == k_Unbound)
				s_Chords[i] = {};
			else if (chord.IsBound())
			{
				Action displaced;
				Set(static_cast<Action>(i), chord, displaced);
			}
		}
	}

	void Save(ApplicationSettings& settings)
	{
		for (size_t i = 0; i < k_ActionCount; i++)
		{
			const Action action = static_cast<Action>(i);
			const std::string key = std::string(k_SettingPrefix) + k_Entries[i].Id;
			if (!IsDefault(action))
				settings.Set(key, Get(action).IsBound() ? Label(action) : std::string(k_Unbound));
			else if (settings.HasKey(key))
				settings.Set(key, k_Default);
		}
		settings.Serialize();
	}

	void BeginCapture(Action action)
	{
		s_Capturing = action;
		s_CaptureNotice.clear();
		KeepCapturing();
	}

	void EndCapture()
	{
		s_Capturing = Action::Count;
	}

	bool IsCapturing()
	{
		// One frame of slack: the key event arrives before the page draws the next frame.
		return s_Capturing != Action::Count && ImGui::GetFrameCount() - s_CaptureFrame <= 1;
	}

	Action CapturedAction()
	{
		return IsCapturing() ? s_Capturing : Action::Count;
	}

	void KeepCapturing()
	{
		s_CaptureFrame = ImGui::GetFrameCount();
	}

	void Capture(const Chord& chord)
	{
		if (s_Capturing == Action::Count || chord.Key >= Key::LeftShift)
			return;
		if (chord.Key == Key::Escape)
		{
			EndCapture();
			return;
		}
		if (KeyName(chord.Key).empty())
			return;

		Action displaced;
		if (!Set(s_Capturing, chord, displaced))
		{
			s_CaptureNotice = std::format("{} is reserved for workspaces and camera bookmarks.", ToString(chord));
			return;
		}
		s_CaptureNotice = displaced == Action::Count
			? std::string{}
			: std::format("{} was removed from {}.", ToString(chord), Name(displaced));
		EndCapture();
	}

	const std::string& CaptureNotice()
	{
		return s_CaptureNotice;
	}

#ifndef LUX_DIST
	bool RunSelfTests(std::vector<std::string>& failures)
	{
		const size_t before = failures.size();
		const auto saved = s_Chords;
		ResetAll();

		for (size_t i = 0; i < k_ActionCount; i++)
		{
			const Action action = static_cast<Action>(i);
			if (Parse(Label(action)) != Get(action))
				failures.push_back(std::format("Shortcuts: '{}' does not round-trip", Name(action)));
			if (Find(Get(action)) != action)
				failures.push_back(std::format("Shortcuts: '{}' shares its default with another action", Name(action)));
		}

		Action displaced;
		if (Set(Action::SaveScene, { Key::D1, true }, displaced))
			failures.push_back("Shortcuts: a workspace chord was assignable");
		if (!Set(Action::Duplicate, Get(Action::SaveScene), displaced) || displaced != Action::SaveScene ||
			Get(Action::SaveScene).IsBound())
			failures.push_back("Shortcuts: reusing a chord did not unbind its old action");
		Reset(Action::SaveScene, displaced);
		if (!IsDefault(Action::SaveScene) || displaced != Action::Duplicate)
			failures.push_back("Shortcuts: reset did not take the default back");

		// Through the settings file and back: every named key, an unbound action and a swapped pair.
		const std::filesystem::path file = std::filesystem::temp_directory_path() / "lux-shortcut-selftest.lsettings";
		std::error_code error;
		const auto roundTrip = [&](const char* what)
		{
			const auto written = s_Chords;
			{
				ApplicationSettings settings(file);
				Save(settings);
			}
			ResetAll();
			ApplicationSettings reread(file);
			reread.Set("Selftest.Marker", "");
			if (!reread.Deserialize())
				failures.push_back(std::format("Shortcuts: the settings file with {} did not load", what));
			Load(reread);
			if (s_Chords != written)
				failures.push_back(std::format("Shortcuts: {} did not survive the settings file", what));
			std::filesystem::remove(file, error);
		};
		for (const NamedKey& named : k_NamedKeys)
		{
			ResetAll();
			Set(Action::GizmoNone, { named.Key }, displaced);
			roundTrip(named.Name);
		}
		ResetAll();
		Set(Action::Manual, {}, displaced);
		const Chord undo = Get(Action::Undo);
		const Chord redo = Get(Action::Redo);
		Set(Action::Undo, redo, displaced);
		Set(Action::Redo, undo, displaced);
		roundTrip("an unbound action and a swapped pair");

		s_Chords = saved;
		return failures.size() == before;
	}
#endif

}

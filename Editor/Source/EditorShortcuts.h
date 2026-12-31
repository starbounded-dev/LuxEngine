// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Core/ApplicationSettings.h"
#include "Lux/Core/KeyCodes.h"

#include <string>
#include <string_view>

// The editor's rebindable shortcuts. One table feeds key handling, menu labels and the command palette.
// Panel-local shortcuts (Beam, Node Canvas, Sound, Content Browser) and the Ctrl+1-9 / 1-9 workspace and
// camera bookmarks are fixed and live where they are handled.
namespace Lux::EditorShortcuts {

	enum class Action
	{
		NewScene, OpenProject, SaveScene, SaveSceneAs,
		Undo, Redo, RedoAlternate, Duplicate, ReloadScripts, ReloadShaders,
		GizmoNone, GizmoTranslate, GizmoRotate, GizmoScale, BookmarkEntity,
		CommandPalette, Manual, PauseGame, StepFrame,
		ToolSculpt, ToolPaintTerrain, ToolGrass, ToolRiver, ToolMist, ToolTiles, ToolCollider2D, BrushSmaller, BrushLarger, SceneFocus,
		Count
	};

	struct Chord
	{
		KeyCode Key = static_cast<KeyCode>(0); // 0 == unbound
		bool Ctrl = false;
		bool Shift = false;
		bool Alt = false;

		bool IsBound() const { return static_cast<int>(Key) != 0; }
		bool operator==(const Chord&) const = default;
	};

	const char* Name(Action action);
	const Chord& Get(Action action);
	bool IsDefault(Action action);

	// "Ctrl+Shift+S"; empty when unbound.
	std::string ToString(const Chord& chord);
	std::string Label(Action action);
	// Unbound for "" or anything it cannot read.
	Chord Parse(std::string_view text);

	// Workspace and camera-bookmark digits: not assignable.
	bool IsReserved(const Chord& chord);
	// False when reserved. An action already using the chord is unbound and returned in `displaced`
	// (Action::Count when there was none).
	bool Set(Action action, Chord chord, Action& displaced); // by value: callers pass Get() of another action
	void Reset(Action action, Action& displaced);
	void ResetAll();

	// The action bound to this chord, or Action::Count.
	Action Find(const Chord& chord);

	void Load(const ApplicationSettings& settings);
	// Writes only what differs from the defaults and saves the settings file.
	void Save(ApplicationSettings& settings);

	// Rebinding: while capturing, the editor hands every key press to Capture() and nothing else sees it.
	void BeginCapture(Action action);
	void EndCapture();
	bool IsCapturing();
	Action CapturedAction();
	// Keeps the capture alive for this frame; a capture whose page stopped drawing expires.
	void KeepCapturing();
	// Escape cancels; modifiers alone and reserved chords are ignored.
	void Capture(const Chord& chord);
	// What the last capture did, for the settings page ("Removed from Save Scene"). Empty when nothing.
	const std::string& CaptureNotice();

#ifndef LUX_DIST
	bool RunSelfTests(std::vector<std::string>& failures);
#endif

}

// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

using System;
using System.Collections.Generic;

using Coral.Managed.Interop;

namespace Lux
{
	/// <summary>
	/// The game's named inputs, edited in Project Settings > Input, such as "Jump" or "MoveX". Game code asks for the
	/// action, not the key, so players can rebind it.
	/// A binding is a text: <c>Key:Space</c>, <c>Mouse:Left</c>, <c>Button:South</c> or <c>Axis:LeftX</c>, with the names
	/// of <see cref="KeyCode"/>, <see cref="MouseButton"/>, <see cref="GamepadButton"/> and <see cref="GamepadAxis"/>.
	/// A leading <c>-</c> makes it push the action the negative way, so "MoveX" can be <c>Key:D</c>, <c>-Key:A</c> and
	/// <c>Axis:LeftX</c>.
	/// </summary>
	public static unsafe class InputActions
	{
		/// <summary>The action's value, from -1 to 1. A key or button gives 0 or 1. 0 for an unknown action.</summary>
		public static float GetValue(string action)
		{
			using NativeString name = action;
			return InternalCalls.InputActions_GetValue(name);
		}

		/// <summary>Whether the action is at least half pushed, either way.</summary>
		public static bool IsDown(string action)
		{
			using NativeString name = action;
			return InternalCalls.InputActions_IsDown(name);
		}

		/// <summary>Whether the action went down this frame.</summary>
		public static bool WasPressed(string action)
		{
			using NativeString name = action;
			return InternalCalls.InputActions_WasPressed(name);
		}

		/// <summary>Whether the action was let go this frame.</summary>
		public static bool WasReleased(string action)
		{
			using NativeString name = action;
			return InternalCalls.InputActions_WasReleased(name);
		}

		/// <summary>The action's bindings: the player's if they rebound it, else the project's.</summary>
		public static IReadOnlyList<string> GetBindings(string action)
		{
			using NativeString name = action;
			string text = (string?)InternalCalls.InputActions_GetBindings(name) ?? string.Empty;
			return text.Split('\n', StringSplitOptions.RemoveEmptyEntries);
		}

		/// <summary>
		/// Rebinds the action for this player, replacing all its bindings; none unbinds it. <see cref="Save"/> keeps it.
		/// </summary>
		/// <exception cref="ArgumentException">The action or a binding does not exist.</exception>
		public static void Rebind(string action, params string[] bindings)
		{
			using NativeString name = action;
			using NativeString text = string.Join('\n', bindings);
			if (!InternalCalls.InputActions_SetBindings(name, text))
				throw new ArgumentException($"Cannot rebind '{action}' to '{string.Join(", ", bindings)}': unknown action or binding.");
		}

		/// <summary>Gives the action its project bindings back.</summary>
		public static void ResetBindings(string action)
		{
			using NativeString name = action;
			InternalCalls.InputActions_ResetBindings(name);
		}

		/// <summary>
		/// For a "press a key" screen: call every frame while waiting. Returns the input that was just pressed, or null.
		/// Inputs already held when the waiting starts are ignored until let go, and game UI navigation does nothing
		/// meanwhile. Escape is returned like any key, so treat <c>Key:Escape</c> as cancel.
		/// </summary>
		public static string? Capture()
		{
			string? binding = (string?)InternalCalls.InputActions_Capture();
			return string.IsNullOrEmpty(binding) ? null : binding;
		}

		/// <summary>
		/// Keeps the player's rebinds for the next launch, in their user folder. In the editor they last until Play stops.
		/// False when the file could not be written.
		/// </summary>
		public static bool Save() => InternalCalls.InputActions_Save();
	}
}

// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

using System;
using Coral.Managed.Interop;

namespace Lux
{
	/// <summary>The game's language and the text of its string tables (.lstrings). UI and world text that is a key
	/// is translated by itself; use this for text a script builds. Call only from the main thread.</summary>
	public static unsafe class Localization
	{
		/// <summary>The game's language code, such as <c>en</c> or <c>fr-CA</c>. It starts as the project's and
		/// also sets the dialogue language. It is not saved: set it again when the game starts.</summary>
		public static string Language
		{
			get
			{
				Audio.RequireMainThread();
				return InternalCalls.Localization_GetLanguage()!;
			}
			set => Dialogue.SetLanguage(value);
		}

		/// <summary>Every language the project's string tables have.</summary>
		public static string[] Languages
		{
			get
			{
				Audio.RequireMainThread();
				string languages = InternalCalls.Localization_GetLanguages()!;
				return languages.Split(',', StringSplitOptions.RemoveEmptyEntries);
			}
		}

		/// <summary>The text of a key in the current language.</summary>
		/// <param name="key">The key in a string table.</param>
		/// <returns>The translation, or the key itself when no table has it.</returns>
		public static string Get(string key)
		{
			using NativeString native = Audio.String(key);
			return InternalCalls.Localization_Get(native)!;
		}

		/// <summary>A translation with values put in its <c>{0}</c> placeholders.</summary>
		/// <param name="key">The key in a string table.</param>
		/// <param name="args">The values, in placeholder order.</param>
		public static string Get(string key, params object[] args) => string.Format(Get(key), args);
	}
}

// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

using System;
using Lux;

namespace PlayTest
{
	// String tables from C# (G3): the table write_project puts in the project, in the editor and in an exported game.
	public class LocalizationCheck : Entity
	{
		void OnCreate()
		{
			string start = Localization.Language;
			bool ok = start == "en" && Array.IndexOf(Localization.Languages, "fr") >= 0;
			ok &= Localization.Get("test.hello") == "Hello, world" && Localization.Get("test.coins", 3) == "3 coins";
			ok &= Localization.Get("no.such.key") == "no.such.key";

			Localization.Language = "fr-CA"; // no fr-CA column: the fr one
			ok &= Localization.Get("test.hello") == "Bonjour, \"le\" monde" && Localization.Get("test.coins", 3) == "3 pièces";
			ok &= Localization.Get("test.untranslated") == "English only";

			Localization.Language = start;
			Report.Result("Localization", ok, $"language {start}, languages {string.Join(",", Localization.Languages)}, hello '{Localization.Get("test.hello")}'");
		}
	}
}

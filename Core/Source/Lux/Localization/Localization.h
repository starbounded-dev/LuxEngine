// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Asset/Asset.h"

#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace Lux
{
	// The text of a game in several languages (.lstrings): CSV with a "key,en,fr" header, one row per key, so it
	// also opens in a spreadsheet. The first language column is the fallback for empty cells.
	class StringTable : public Asset
	{
	public:
		static constexpr size_t MaxLanguages = 64, MaxKeys = 100000;
		static constexpr uint64_t MaxBytes = 8 * 1024 * 1024;

		static AssetType GetStaticType() { return AssetType::StringTable; }
		AssetType GetAssetType() const override { return GetStaticType(); }

		std::vector<std::string> Languages{ "en" };
		std::map<std::string, std::vector<std::string>> Rows; // key -> one text per language

		// The text in `language` ("fr-CA" falls back to "fr"), else in the first language; null when there is none.
		const std::string* Find(const std::string& key, const std::string& language) const;

		std::string ToCSV() const;
		// Reads comma or semicolon separated values (semicolon is what a French Excel saves). Leaves the table as it
		// was and sets `error` when the text is not a string table.
		bool FromCSV(std::string_view text, std::string& error);
	};

	// The game's language and the text of every string table in the project. Main thread only.
	namespace Localization
	{
		// The project's language (Project Settings > Audio) until a script or the editor picks another.
		std::string GetLanguage();
		bool SetLanguage(const std::string& language); // false for something that is not a language code
		void ResetLanguage();                          // back to the project's
		std::vector<std::string> GetLanguages();       // every language of every string table

		const std::string* Find(const std::string& key);
		// What to draw: the translation when `text` is a key of a string table, else `text` itself.
		const std::string& Translate(const std::string& text);
	}
}

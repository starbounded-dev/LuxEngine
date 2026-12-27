// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "Lux/Debug/Profiler.h"
#include "Localization.h"

#include "Lux/Asset/AssetManager.h"
#include "Lux/Audio/DialogueTable.h"
#include "Lux/Project/Project.h"

#include <chrono>

namespace Lux
{
	namespace
	{
		std::string s_Language; // empty: the project's
		std::vector<AssetHandle> s_Tables;
		const Project* s_TablesProject = nullptr;
		std::chrono::steady_clock::time_point s_TablesRead;

		// Listing assets walks the whole registry, and every text asks each frame.
		const std::vector<AssetHandle>& Tables()
		{
			const Project* project = Project::GetActive().Raw();
			const auto now = std::chrono::steady_clock::now();
			if (project != s_TablesProject || now - s_TablesRead > std::chrono::milliseconds(500))
			{
				s_Tables.clear();
				if (project && Project::GetAssetManager())
				{
					const auto found = AssetManager::GetAllAssetsWithType<StringTable>();
					s_Tables.assign(found.begin(), found.end());
					std::sort(s_Tables.begin(), s_Tables.end(), [](AssetHandle a, AssetHandle b) { return static_cast<uint64_t>(a) < static_cast<uint64_t>(b); });
				}
				s_TablesProject = project;
				s_TablesRead = now;
			}
			return s_Tables;
		}

		std::vector<std::vector<std::string>> ParseCSV(std::string_view text, char separator)
		{
			std::vector<std::vector<std::string>> rows;
			std::vector<std::string> row;
			std::string field;
			bool quoted = false;
			for (size_t i = 0; i < text.size(); ++i)
			{
				const char c = text[i];
				if (quoted)
				{
					if (c != '"')
						field += c;
					else if (i + 1 < text.size() && text[i + 1] == '"')
					{
						field += '"';
						++i;
					}
					else
						quoted = false;
				}
				else if (c == '"' && field.empty())
					quoted = true;
				else if (c == separator)
				{
					row.push_back(std::move(field));
					field.clear();
				}
				else if (c == '\n')
				{
					row.push_back(std::move(field));
					field.clear();
					rows.push_back(std::move(row));
					row.clear();
				}
				else if (c != '\r')
					field += c;
			}
			if (!field.empty() || !row.empty())
			{
				row.push_back(std::move(field));
				rows.push_back(std::move(row));
			}
			return rows;
		}

		void AppendField(std::string& out, const std::string& field)
		{
			if (field.find_first_of(",;\"\r\n") == std::string::npos)
			{
				out += field;
				return;
			}
			out += '"';
			for (const char c : field)
			{
				if (c == '"')
					out += '"';
				out += c;
			}
			out += '"';
		}
	}

	const std::string* StringTable::Find(const std::string& key, const std::string& language) const
	{
		const auto row = Rows.find(key);
		if (row == Rows.end())
			return nullptr;

		const std::string base = language.substr(0, language.find_first_of("-_"));
		for (const std::string& wanted : { language, base })
		{
			const auto column = std::find(Languages.begin(), Languages.end(), wanted);
			if (column == Languages.end())
				continue;
			const size_t index = static_cast<size_t>(column - Languages.begin());
			if (index < row->second.size() && !row->second[index].empty())
				return &row->second[index];
		}
		return !row->second.empty() && !row->second.front().empty() ? &row->second.front() : nullptr;
	}

	std::string StringTable::ToCSV() const
	{
		LUX_PROFILE_SCOPE_NOSTACK("StringTable::ToCSV");
		std::string out = "key";
		for (const std::string& language : Languages)
			out += ',' + language;
		out += '\n';
		for (const auto& [key, texts] : Rows)
		{
			AppendField(out, key);
			for (size_t i = 0; i < Languages.size(); ++i)
			{
				out += ',';
				if (i < texts.size())
					AppendField(out, texts[i]);
			}
			out += '\n';
		}
		return out;
	}

	bool StringTable::FromCSV(std::string_view text, std::string& error)
	{
		LUX_PROFILE_SCOPE_NOSTACK("StringTable::FromCSV");
		if (text.starts_with("\xEF\xBB\xBF"))
			text.remove_prefix(3);
		if (text.size() > MaxBytes || text.find('\0') != std::string_view::npos)
		{
			error = "the file is larger than 8 MiB, or is not UTF-8 text";
			return false;
		}
		const std::string_view header = text.substr(0, text.find('\n'));
		const char separator = header.find(',') == std::string_view::npos && header.find(';') != std::string_view::npos ? ';' : ',';

		std::vector<std::vector<std::string>> rows = ParseCSV(text, separator);
		if (rows.empty() || rows.front().size() < 2 || rows.front().size() > MaxLanguages + 1 || rows.size() > MaxKeys + 1)
		{
			error = "the first line must be a header such as key,en,fr";
			return false;
		}

		std::vector<std::string> languages(rows.front().begin() + 1, rows.front().end());
		for (size_t i = 0; i < languages.size(); ++i)
		{
			if (!DialogueTable::ValidLanguage(languages[i]) || std::find(languages.begin(), languages.begin() + i, languages[i]) != languages.begin() + i)
			{
				error = "'" + languages[i] + "' in the header is not a language code, or appears twice";
				return false;
			}
		}

		std::map<std::string, std::vector<std::string>> parsed;
		for (size_t i = 1; i < rows.size(); ++i)
		{
			std::vector<std::string>& row = rows[i];
			if (row.empty() || row.front().empty())
				continue; // blank lines, which spreadsheets like to leave
			const std::string key = std::move(row.front());
			row.erase(row.begin());
			// A comma that was not quoted splits a text: refuse rather than drop it at the next save.
			if (row.size() > languages.size() && std::any_of(row.begin() + languages.size(), row.end(), [](const std::string& cell) { return !cell.empty(); }))
			{
				error = "the row '" + key + "' has more cells than the header; put text that holds a comma in quotes";
				return false;
			}
			row.resize(languages.size());
			if (!parsed.emplace(key, std::move(row)).second)
			{
				error = "the key '" + key + "' appears twice";
				return false;
			}
		}

		Languages = std::move(languages);
		Rows = std::move(parsed);
		return true;
	}

	namespace Localization
	{
		std::string GetLanguage()
		{
			if (!s_Language.empty())
				return s_Language;
			const Ref<Project> project = Project::GetActive();
			return project ? project->GetConfig().Audio.Dialogue.Language : "en";
		}

		bool SetLanguage(const std::string& language)
		{
			if (!DialogueTable::ValidLanguage(language))
				return false;
			s_Language = language;
			return true;
		}

		void ResetLanguage()
		{
			s_Language.clear();
		}

		std::vector<std::string> GetLanguages()
		{
			std::vector<std::string> languages;
			for (const AssetHandle handle : Tables())
			{
				const Ref<StringTable> table = AssetManager::GetAsset<StringTable>(handle);
				if (!table)
					continue;
				for (const std::string& language : table->Languages)
				{
					if (std::find(languages.begin(), languages.end(), language) == languages.end())
						languages.push_back(language);
				}
			}
			return languages;
		}

		const std::string* Find(const std::string& key)
		{
			if (key.empty() || Tables().empty())
				return nullptr;
			const std::string language = GetLanguage();
			for (const AssetHandle handle : Tables())
			{
				if (const Ref<StringTable> table = AssetManager::GetAsset<StringTable>(handle))
				{
					if (const std::string* text = table->Find(key, language))
						return text;
				}
			}
			return nullptr;
		}

		const std::string& Translate(const std::string& text)
		{
			const std::string* translated = Find(text);
			return translated ? *translated : text;
		}
	}
}

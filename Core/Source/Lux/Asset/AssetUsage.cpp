// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "AssetUsage.h"

#include "Lux/Asset/AssetExtensions.h"
#include "Lux/Utilities/FileSystem.h"

#include <fstream>
#include <iterator>

namespace Lux::AssetUsage
{
	namespace
	{
		// Whether [begin, end) is a whole YAML value: `key: v`, `- v`, `[v, w]`, quoted or not.
		// Widens the range over the quotes and reports them.
		bool IsWholeValue(std::string_view text, size_t& begin, size_t& end, char& quote)
		{
			quote = 0;
			if (begin > 0 && end < text.size() && (text[begin - 1] == '"' || text[begin - 1] == '\'') && text[end] == text[begin - 1])
			{
				quote = text[end];
				--begin;
				++end;
			}

			size_t before = begin;
			while (before > 0 && (text[before - 1] == ' ' || text[before - 1] == '\t'))
				--before;
			if (before > 0)
			{
				const char c = text[before - 1];
				const bool spaced = before < begin;
				if (c != '[' && c != '{' && c != ',' && !(spaced && (c == ':' || c == '-')))
					return false;
			}

			size_t after = end;
			while (after < text.size() && (text[after] == ' ' || text[after] == '\t' || text[after] == '\r'))
				++after;
			return after == text.size() || std::string_view("\n,]}#").find(text[after]) != std::string_view::npos;
		}

		bool HasValue(std::string_view text, std::string_view value)
		{
			for (size_t at = text.find(value); at != std::string_view::npos; at = text.find(value, at + 1))
			{
				size_t begin = at, end = at + value.size();
				char quote;
				if (IsWholeValue(text, begin, end, quote))
					return true;
			}
			return false;
		}

		bool NeedsQuotes(std::string_view value)
		{
			return value.empty() || std::string_view("!&*?|>'\"%@`-# ").find(value.front()) != std::string_view::npos
				|| value.find_first_of(",[]{}") != std::string_view::npos || value.find(": ") != std::string_view::npos
				|| value.find(" #") != std::string_view::npos || value.back() == ' ' || value.back() == ':';
		}

		bool ReadFile(const std::filesystem::path& path, std::string& text)
		{
			std::ifstream file(path, std::ios::binary);
			if (!file)
				return false;
			text.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
			return true;
		}

		// The asset types whose files are YAML documents that can refer to other assets.
		bool IsDocument(AssetType type)
		{
			switch (type)
			{
				case AssetType::None:
				case AssetType::Texture:
				case AssetType::EnvMap:
				case AssetType::Audio:
				case AssetType::Font:
				case AssetType::MeshSource:
				case AssetType::ScriptFile:
					return false;
				default:
					return true;
			}
		}

		bool IsYamlFile(const std::filesystem::path& path)
		{
			return path.extension() == ".luxproj" || IsDocument(AssetExtensions::GetAssetTypeFromPath(path));
		}

		// Every file under Assets (skipping tool folders) and the project file.
		template<typename TVisit>
		void ForEachProjectFile(const std::filesystem::path& projectDirectory, const std::filesystem::path& assetDirectory, TVisit&& visit)
		{
			std::error_code error;
			for (std::filesystem::directory_iterator it(projectDirectory, error), end; !error && it != end; it.increment(error))
			{
				if (it->path().extension() == ".luxproj")
					visit(it->path());
			}

			for (std::filesystem::recursive_directory_iterator it(assetDirectory, error), end; !error && it != end; it.increment(error))
			{
				std::error_code entryError;
				if (it->is_directory(entryError))
				{
					const std::string name = it->path().filename().string();
					if (!name.empty() && name.front() == '.')
						it.disable_recursion_pending();
					continue;
				}
				visit(it->path());
			}
		}
	}

	bool Uses(std::string_view document, const Target& target)
	{
		if (!target.Path.empty() && HasValue(document, target.Path))
			return true;
		return target.Handle && HasValue(document, std::to_string(static_cast<uint64_t>(target.Handle)));
	}

	bool RewritePaths(std::string& document, const std::vector<Move>& moves)
	{
		bool changed = false;
		for (const auto& [from, to] : moves)
		{
			if (from.empty() || from == to)
				continue;
			for (size_t at = document.find(from); at != std::string::npos; at = document.find(from, at))
			{
				size_t begin = at, end = at + from.size();
				char quote;
				if (!IsWholeValue(document, begin, end, quote))
				{
					++at;
					continue;
				}

				if (!quote && NeedsQuotes(to))
					quote = '"';
				std::string value = to;
				if (quote == '\'')
				{
					for (size_t i = value.find('\''); i != std::string::npos; i = value.find('\'', i + 2))
						value.insert(i, 1, '\'');
				}
				if (quote)
					value = quote + value + quote;

				document.replace(begin, end - begin, value);
				at = begin + value.size();
				changed = true;
			}
		}
		return changed;
	}

	std::vector<std::filesystem::path> FindReferencingFiles(const std::filesystem::path& projectDirectory,
		const std::filesystem::path& assetDirectory, const std::vector<Target>& targets)
	{
		std::vector<std::filesystem::path> files;
		std::string text;
		ForEachProjectFile(projectDirectory, assetDirectory, [&](const std::filesystem::path& file)
		{
			const bool yaml = IsYamlFile(file);
			const bool script = file.extension() == ".cs";
			const bool gltf = file.extension() == ".gltf";
			if (!yaml && !script && !gltf)
				return;

			const std::string own = file.lexically_relative(assetDirectory).generic_string();
			if (std::any_of(targets.begin(), targets.end(), [&](const Target& target) { return target.Path == own; }))
				return;
			if (!ReadFile(file, text))
				return;

			const bool used = std::any_of(targets.begin(), targets.end(), [&](const Target& target)
			{
				if (yaml)
					return Uses(text, target);
				// C# names an asset by its Assets-relative path, glTF by a path next to itself.
				const std::string name = script ? target.Path
					: (assetDirectory / target.Path).lexically_relative(file.parent_path()).generic_string();
				return !name.empty() && text.find('"' + name + '"') != std::string::npos;
			});
			if (used)
				files.push_back(file);
		});
		std::sort(files.begin(), files.end());
		return files;
	}

	size_t RewriteReferencingFiles(const std::filesystem::path& projectDirectory,
		const std::filesystem::path& assetDirectory, const std::vector<Move>& moves)
	{
		size_t written = 0;
		std::string text;
		ForEachProjectFile(projectDirectory, assetDirectory, [&](const std::filesystem::path& file)
		{
			if (!IsYamlFile(file) || !ReadFile(file, text) || !RewritePaths(text, moves))
				return;
			if (FileSystem::WriteFileAtomically(file, text, true))
				++written;
			else
				LUX_CORE_ERROR_TAG("AssetManager", "Could not update the references in '{}'", file.string());
		});
		return written;
	}
}

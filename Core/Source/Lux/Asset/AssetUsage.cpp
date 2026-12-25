// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "AssetUsage.h"

#include "Lux/Asset/AssetExtensions.h"
#include "Lux/Utilities/FileSystem.h"

#include <cstring>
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
				case AssetType::Terrain: // binary; searched separately, never rewritten
					return false;
				default:
					return true;
			}
		}

		// Whether a model file's bytes name a file. FBX, DAE, MTL and glTF all store the name as plain
		// text (a URI may write a space as %20), so no model parser is needed. A same-named file in
		// another folder also matches: this only warns.
		bool NamesFile(std::string_view bytes, std::string_view filename)
		{
			const auto same = [](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); };
			std::string encoded(filename);
			for (size_t i = encoded.find(' '); i != std::string::npos; i = encoded.find(' ', i + 3))
				encoded.replace(i, 1, "%20");

			for (const std::string_view name : { filename, std::string_view(encoded) })
			{
				for (auto at = bytes.begin(); (at = std::search(at, bytes.end(), name.begin(), name.end(), same)) != bytes.end(); ++at)
				{
					const unsigned char before = at == bytes.begin() ? 0 : static_cast<unsigned char>(at[-1]);
					if (!std::isalnum(before) && before != '_' && before != '-')
						return true;
				}
			}
			return false;
		}

		bool IsModelFile(const std::filesystem::path& path)
		{
			std::string extension = path.extension().string();
			std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return extension == ".fbx" || extension == ".dae" || extension == ".mtl" || extension == ".gltf" || extension == ".glb";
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
		const bool textures = std::any_of(targets.begin(), targets.end(), [](const Target& target)
		{
			const AssetType type = AssetExtensions::GetAssetTypeFromPath(target.Path);
			return type == AssetType::Texture || type == AssetType::EnvMap;
		});
		ForEachProjectFile(projectDirectory, assetDirectory, [&](const std::filesystem::path& file)
		{
			const bool yaml = IsYamlFile(file);
			const bool script = file.extension() == ".cs";
			const bool model = textures && IsModelFile(file);
			// A terrain stores its layer textures' paths in a binary file.
			const bool terrain = textures && file.extension() == ".lterrain";
			if (!yaml && !script && !model && !terrain)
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
				if (target.Path.empty())
					return false;
				if (terrain)
					return text.find(target.Path) != std::string::npos;
				if (script) // C# names an asset by its Assets-relative path.
					return text.find('"' + target.Path + '"') != std::string::npos;
				const AssetType type = AssetExtensions::GetAssetTypeFromPath(target.Path);
				return (type == AssetType::Texture || type == AssetType::EnvMap)
					&& NamesFile(text, std::filesystem::path(target.Path).filename().string());
			});
			if (used)
				files.push_back(file);
		});
		std::sort(files.begin(), files.end());
		return files;
	}

	namespace
	{
		// The layer texture paths of a .lterrain, laid out as Terrain::Serialize writes them: a 20-byte header,
		// then 4 layers of two length-prefixed paths and 20 bytes of values, then the samples.
		bool RewriteTerrainPaths(std::string& bytes, const std::vector<Move>& moves)
		{
			constexpr size_t headerBytes = 20, layerValueBytes = 20;
			if (bytes.size() < headerBytes || bytes.compare(0, 8, "LTRR\x01\0\0\0", 8) != 0)
				return false;
			std::string out = bytes.substr(0, headerBytes);
			size_t at = headerBytes;
			bool changed = false;
			for (int layer = 0; layer < 4; ++layer)
			{
				for (int texture = 0; texture < 2; ++texture)
				{
					uint32_t length = 0;
					if (bytes.size() - at < sizeof(length))
						return false;
					std::memcpy(&length, bytes.data() + at, sizeof(length));
					at += sizeof(length);
					if (bytes.size() - at < length)
						return false;
					std::string path = bytes.substr(at, length);
					at += length;
					for (const auto& [from, to] : moves)
					{
						if (path == from && from != to)
						{
							path = to;
							changed = true;
							break;
						}
					}
					length = static_cast<uint32_t>(path.size());
					out.append(reinterpret_cast<const char*>(&length), sizeof(length));
					out += path;
				}
				if (bytes.size() - at < layerValueBytes)
					return false;
				out.append(bytes, at, layerValueBytes);
				at += layerValueBytes;
			}
			if (changed)
				bytes = out.append(bytes, at, std::string::npos);
			return changed;
		}
	}

	size_t RewriteReferencingFiles(const std::filesystem::path& projectDirectory,
		const std::filesystem::path& assetDirectory, const std::vector<Move>& moves)
	{
		size_t written = 0;
		std::string text;
		ForEachProjectFile(projectDirectory, assetDirectory, [&](const std::filesystem::path& file)
		{
			const bool terrain = file.extension() == ".lterrain";
			if ((!terrain && !IsYamlFile(file)) || !ReadFile(file, text)
				|| !(terrain ? RewriteTerrainPaths(text, moves) : RewritePaths(text, moves)))
				return;
			if (FileSystem::WriteFileAtomically(file, text, true))
				++written;
			else
				LUX_CORE_ERROR_TAG("AssetManager", "Could not update the references in '{}'", file.string());
		});
		return written;
	}
}

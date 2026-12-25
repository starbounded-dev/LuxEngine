// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "StringTableSerializer.h"

#include "AssetManager.h"
#include "Lux/Localization/Localization.h"
#include "Lux/Project/Project.h"

#include <fstream>

namespace Lux
{
	namespace
	{
		Ref<StringTable> Parse(const std::string& text, const std::string& name)
		{
			Ref<StringTable> table = Ref<StringTable>::Create();
			std::string error;
			if (table->FromCSV(text, error))
				return table;
			LUX_CORE_ERROR_TAG("Localization", "Cannot load string table {}: {}", name, error);
			return nullptr;
		}
	}

	void StringTableSerializer::Serialize(const AssetMetadata& metadata, const Ref<Asset>& asset) const
	{
		TrySerialize(metadata, asset);
	}

	bool StringTableSerializer::TrySerialize(const AssetMetadata& metadata, const Ref<Asset>& asset) const
	{
		const Ref<StringTable> table = asset.As<StringTable>();
		const std::string text = table ? table->ToCSV() : std::string();
		if (text.empty() || text.size() > StringTable::MaxBytes)
		{
			LUX_CORE_ERROR_TAG("Localization", "Cannot save string table '{}': empty or over 8 MiB", metadata.FilePath.string());
			return false;
		}
		std::ofstream file(Project::GetActiveAssetDirectory() / metadata.FilePath, std::ios::binary);
		file << text;
		file.flush();
		if (!file)
			LUX_CORE_ERROR_TAG("Localization", "Failed to save string table '{}'", metadata.FilePath.string());
		return static_cast<bool>(file);
	}

	bool StringTableSerializer::TryLoadData(const AssetMetadata& metadata, Ref<Asset>& asset) const
	{
		std::ifstream file(Project::GetActiveAssetDirectory() / metadata.FilePath, std::ios::binary | std::ios::ate);
		if (!file || file.tellg() < 0 || static_cast<uint64_t>(file.tellg()) > StringTable::MaxBytes)
		{
			LUX_CORE_ERROR_TAG("Localization", "Cannot read string table '{}' (missing or over 8 MiB)", metadata.FilePath.string());
			return false;
		}
		std::string text(static_cast<size_t>(file.tellg()), '\0');
		file.seekg(0);
		if (!file.read(text.data(), text.size()))
			return false;
		const Ref<StringTable> table = Parse(text, metadata.FilePath.string());
		if (!table)
			return false;
		table->Handle = metadata.Handle;
		asset = table;
		return true;
	}

	bool StringTableSerializer::SerializeToAssetPack(AssetHandle handle, FileStreamWriter& stream, AssetSerializationInfo& outInfo) const
	{
		const Ref<StringTable> table = AssetManager::GetAsset<StringTable>(handle);
		if (!table)
			return false;
		const std::string text = table->ToCSV();
		if (text.size() > StringTable::MaxBytes)
			return false;
		outInfo.Offset = stream.GetStreamPosition();
		stream.WriteRaw<uint64_t>(text.size());
		stream.WriteData(text.data(), text.size());
		outInfo.Size = stream.GetStreamPosition() - outInfo.Offset;
		return stream.IsStreamGood();
	}

	Ref<Asset> StringTableSerializer::DeserializeFromAssetPack(FileStreamReader& stream, const AssetPackFile::AssetInfo& info) const
	{
		stream.SetStreamPosition(info.PackedOffset);
		uint64_t size = 0;
		if (info.PackedSize < sizeof(size) || !stream.ReadData(reinterpret_cast<char*>(&size), sizeof(size))
			|| size > StringTable::MaxBytes || size != info.PackedSize - sizeof(size))
		{
			LUX_CORE_ERROR_TAG("Localization", "Invalid packed string table size");
			return nullptr;
		}
		std::string text(static_cast<size_t>(size), '\0');
		if (!stream.ReadData(text.data(), text.size()))
			return nullptr;
		return Parse(text, "in the asset pack");
	}
}

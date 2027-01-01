// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once
#include "AssetSerializer.h"

#include "Lux/Renderer/GrassType.h"

namespace Lux
{
	// .lgrass YAML, and the same text in asset packs.
	class GrassTypeSerializer : public AssetSerializer
	{
	public:
		void Serialize(const AssetMetadata& metadata, const Ref<Asset>& asset) const override;
		bool TrySerialize(const AssetMetadata& metadata, const Ref<Asset>& asset) const override;
		bool TryLoadData(const AssetMetadata& metadata, Ref<Asset>& asset) const override;
		bool SerializeToAssetPack(AssetHandle handle, FileStreamWriter& stream, AssetSerializationInfo& outInfo) const override;
		Ref<Asset> DeserializeFromAssetPack(FileStreamReader& stream, const AssetPackFile::AssetInfo& assetInfo) const override;

		static std::string ToText(const GrassTypeData& data, AssetHandle mesh = 0, AssetHandle detail = 0);
		// Missing values keep their defaults, out of range ones are clamped; false when the text is not a grass type.
		static bool FromText(const std::string& text, GrassTypeData& data, AssetHandle* mesh = nullptr, AssetHandle* detail = nullptr);

		// A new meadow in `directory`, imported; 0 when it cannot be written.
		static AssetHandle CreateFile(const std::filesystem::path& directory);
	};
}

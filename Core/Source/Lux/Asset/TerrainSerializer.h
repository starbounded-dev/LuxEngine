// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once
#include "AssetSerializer.h"

namespace Lux
{
	// .lterrain: Terrain's own binary format, the same bytes in asset packs.
	class TerrainSerializer : public AssetSerializer
	{
	public:
		// Writes a new flat terrain into `directory` and imports it. 0 when it cannot be written.
		static AssetHandle CreateFile(const std::filesystem::path& directory);

		void Serialize(const AssetMetadata& metadata, const Ref<Asset>& asset) const override;
		bool TrySerialize(const AssetMetadata& metadata, const Ref<Asset>& asset) const override;
		bool TryLoadData(const AssetMetadata& metadata, Ref<Asset>& asset) const override;
		void RegisterDependencies(const AssetMetadata& metadata) const override;
		bool SerializeToAssetPack(AssetHandle handle, FileStreamWriter& stream, AssetSerializationInfo& outInfo) const override;
		Ref<Asset> DeserializeFromAssetPack(FileStreamReader& stream, const AssetPackFile::AssetInfo& assetInfo) const override;
	};
}

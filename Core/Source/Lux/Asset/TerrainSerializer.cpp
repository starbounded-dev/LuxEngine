// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "TerrainSerializer.h"

#include "AssetManager.h"
#include "AssetReference.h"
#include "Lux/Project/Project.h"
#include "Lux/Terrain/Terrain.h"
#include "Lux/Utilities/FileSystem.h"

namespace Lux
{
	namespace
	{
		// A terrain depends on its layer textures.
		void RegisterTerrainDependencies(const Terrain& terrain, AssetHandle handle)
		{
			AssetManager::DeregisterDependencies(handle);
			for (const TerrainLayer& layer : terrain.GetLayers())
			{
				if (layer.Albedo)
					AssetManager::RegisterDependency(layer.Albedo, handle);
				if (layer.Normal)
					AssetManager::RegisterDependency(layer.Normal, handle);
				if (layer.SurfaceMap)
					AssetManager::RegisterDependency(layer.SurfaceMap, handle);
			}
		}

		Ref<Terrain> LoadFile(const AssetMetadata& metadata)
		{
			const auto path = Project::GetActiveAssetDirectory() / metadata.FilePath;
			std::error_code error;
			const uint64_t size = std::filesystem::file_size(path, error);
			auto terrain = Ref<Terrain>::Create(65, 64.0f, 1.0f); // replaced by the file
			FileStreamReader stream(path);
			if (error || !stream.IsStreamGood() || !terrain->Deserialize(stream, size))
			{
				LUX_CORE_ERROR_TAG("AssetManager", "Cannot read terrain '{}' (missing, damaged or from a newer version)", metadata.FilePath.string());
				return nullptr;
			}
			return terrain;
		}
	}

	AssetHandle TerrainSerializer::CreateFile(const std::filesystem::path& directory)
	{
		const auto path = FileSystem::GetUniqueFileName(directory / "New Terrain.lterrain");
		std::error_code error;
		std::filesystem::create_directories(directory, error);
		{
			FileStreamWriter stream(path);
			if (stream.IsStreamGood())
				Ref<Terrain>::Create()->Serialize(stream);
			if (!stream.Flush() || !stream.IsStreamGood())
			{
				LUX_CORE_ERROR_TAG("AssetManager", "Could not create terrain '{}'", path.string());
				return 0;
			}
		}
		return AssetManager::ImportAsset(std::filesystem::relative(path, Project::GetActiveAssetDirectory()));
	}

	bool TerrainSerializer::TrySerialize(const AssetMetadata& metadata, const Ref<Asset>& asset) const
	{
		Ref<Terrain> terrain = asset.As<Terrain>();
		if (!terrain)
			return false;

		// Written beside the file and renamed over it, so a failed save keeps the old terrain.
		const auto path = Project::GetActiveAssetDirectory() / metadata.FilePath;
		auto temporary = path;
		temporary += ".tmp";
		bool written = false;
		{
			FileStreamWriter stream(temporary);
			if (stream.IsStreamGood())
			{
				AssetReference::PathModeScope pathMode; // the file stores asset paths
				terrain->Serialize(stream);
				written = stream.Flush() && stream.IsStreamGood();
			}
		}
		std::error_code error;
		if (written)
			std::filesystem::rename(temporary, path, error);
		if (!written || error)
		{
			std::filesystem::remove(temporary, error);
			LUX_CORE_ERROR_TAG("AssetManager", "Failed to save terrain '{}'", metadata.FilePath.string());
			return false;
		}
		terrain->SetDirty(false);
		RegisterTerrainDependencies(*terrain, metadata.Handle);
		return true;
	}

	void TerrainSerializer::Serialize(const AssetMetadata& metadata, const Ref<Asset>& asset) const
	{
		TrySerialize(metadata, asset);
	}

	bool TerrainSerializer::TryLoadData(const AssetMetadata& metadata, Ref<Asset>& asset) const
	{
		Ref<Terrain> terrain = LoadFile(metadata);
		if (!terrain)
			return false;
		terrain->Handle = metadata.Handle;
		// Re-bake on source reload as well as initial import, including version 2 terrain files.
		for (uint32_t i = 0; i < Terrain::LayerCount; i++)
			if (AssetHandle map = terrain->GetLayers()[i].SurfaceMap)
				terrain->BakeDisplacement(i, Project::GetEditorAssetManager()->GetFileSystemPath(map));
		RegisterTerrainDependencies(*terrain, metadata.Handle);
		asset = terrain;
		return true;
	}

	void TerrainSerializer::RegisterDependencies(const AssetMetadata& metadata) const
	{
		if (Ref<Terrain> terrain = LoadFile(metadata))
			RegisterTerrainDependencies(*terrain, metadata.Handle);
	}

	bool TerrainSerializer::SerializeToAssetPack(AssetHandle handle, FileStreamWriter& stream, AssetSerializationInfo& outInfo) const
	{
		const auto terrain = AssetManager::GetAsset<Terrain>(handle);
		if (!terrain)
			return false;
		outInfo.Offset = stream.GetStreamPosition();
		terrain->Serialize(stream);
		outInfo.Size = stream.GetStreamPosition() - outInfo.Offset;
		return stream.IsStreamGood();
	}

	Ref<Asset> TerrainSerializer::DeserializeFromAssetPack(FileStreamReader& stream, const AssetPackFile::AssetInfo& info) const
	{
		stream.SetStreamPosition(info.PackedOffset);
		auto terrain = Ref<Terrain>::Create(65, 64.0f, 1.0f);
		if (!terrain->Deserialize(stream, info.PackedSize))
		{
			LUX_CORE_ERROR_TAG("AssetManager", "Invalid packed terrain");
			return nullptr;
		}
		return terrain;
	}
}

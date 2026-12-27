// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "AssetImporter.h"
#include "AudioSurfaceTableSerializer.h"
#include "DialogueTableSerializer.h"
#include "SoundSerializer.h"
#include "SpriteSheetSerializer.h"
#include "TerrainSerializer.h"
#include "StringTableSerializer.h"

#include "AnimationAssetSerializer.h"
#include "AudioAssetSerializer.h"
#include "MaterialSerializer.h"
#include "MeshSerializer.h"
#include "SceneAssetSerializer.h"
#include "PrefabSerializer.h"
#include "TextureSerializer.h"

#include "Lux/Asset/AssetManager.h"
#include "Lux/Project/Project.h"

#include <mutex>
#include <unordered_map>

namespace Lux
{
	namespace
	{
		using SerializerMap = std::unordered_map<AssetType, std::unique_ptr<AssetSerializer>>;
		SerializerMap s_Serializers;

		void InitSerializers()
		{
			s_Serializers.clear();
			s_Serializers[AssetType::Scene] = std::make_unique<SceneAssetSerializer>();
			s_Serializers[AssetType::Texture] = std::make_unique<TextureSerializer>();
			s_Serializers[AssetType::EnvMap] = std::make_unique<TextureSerializer>();
			s_Serializers[AssetType::AudioSurfaceTable] = CreateScope<AudioSurfaceTableSerializer>();
			s_Serializers[AssetType::DialogueTable] = CreateScope<DialogueTableSerializer>();
			s_Serializers[AssetType::Sound] = CreateScope<SoundSerializer>();
			s_Serializers[AssetType::SoundBank] = CreateScope<SoundBankSerializer>();
			s_Serializers[AssetType::SpriteSheet] = CreateScope<SpriteSheetSerializer>();
		s_Serializers[AssetType::StringTable] = CreateScope<StringTableSerializer>();
			s_Serializers[AssetType::Audio] = std::make_unique<AudioAssetSerializer>();
			s_Serializers[AssetType::MeshSource] = std::make_unique<MeshSourceSerializer>();
			s_Serializers[AssetType::Mesh] = std::make_unique<MeshSerializer>();
			s_Serializers[AssetType::StaticMesh] = std::make_unique<StaticMeshSerializer>();
			s_Serializers[AssetType::MeshCollider] = std::make_unique<MeshColliderSerializer>();
			s_Serializers[AssetType::Material] = std::make_unique<MaterialSerializer>();
			s_Serializers[AssetType::Prefab] = std::make_unique<PrefabSerializer>();
			s_Serializers[AssetType::Skeleton] = CreateScope<SkeletonSerializer>();
			s_Serializers[AssetType::Animation] = CreateScope<AnimationSerializer>();
			s_Serializers[AssetType::AnimationGraph] = CreateScope<AnimationGraphSerializer>();
		s_Serializers[AssetType::ParticleGraph] = CreateScope<ParticleGraphSerializer>();
		s_Serializers[AssetType::Terrain] = CreateScope<TerrainSerializer>();
		}

		void EnsureInitialized()
		{
			static std::once_flag s_InitFlag;
			std::call_once(s_InitFlag, []
			{
				InitSerializers();
			});
		}
	}

	void AssetImporter::Init()
	{
		LUX_PROFILE_SCOPE_NOSTACK("AssetImporter::Init");
		EnsureInitialized();
	}

	void AssetImporter::Serialize(const AssetMetadata& metadata, const Ref<Asset>& asset)
	{
		EnsureInitialized();

		auto serializerIt = s_Serializers.find(metadata.Type);
		if (serializerIt == s_Serializers.end())
		{
			LUX_CORE_WARN("AssetImporter: no serializer for asset type {}", (uint16_t)metadata.Type);
			return;
		}

		serializerIt->second->Serialize(metadata, asset);
	}

	void AssetImporter::Serialize(const Ref<Asset>& asset)
	{
		if (!asset || !Project::GetEditorAssetManager())
			return;

		Serialize(Project::GetEditorAssetManager()->GetMetadata(asset->Handle), asset);
	}

	bool AssetImporter::TrySerialize(const Ref<Asset>& asset)
	{
		EnsureInitialized();
		const Ref<EditorAssetManager> manager = Project::GetEditorAssetManager();
		if (!asset || !manager)
		{
			LUX_CORE_ERROR_TAG("AssetManager",
							   "Cannot save a source asset without an asset and editor project");
			return false;
		}
		const AssetMetadata metadata = manager->GetMetadata(asset->Handle);
		const auto serializer = s_Serializers.find(metadata.Type);
		if (!metadata.IsValid() || serializer == s_Serializers.end())
		{
			LUX_CORE_ERROR_TAG("AssetManager", "Cannot save asset {}: missing metadata or serializer",
							   static_cast<uint64_t>(asset->Handle));
			return false;
		}
		return serializer->second->TrySerialize(metadata, asset);
	}

	bool AssetImporter::TryLoadData(const AssetMetadata& metadata, Ref<Asset>& asset)
	{
		LUX_PROFILE_SCOPE_NOSTACK("AssetImporter::TryLoadData");
		EnsureInitialized();

		auto serializerIt = s_Serializers.find(metadata.Type);
		if (serializerIt != s_Serializers.end())
			return serializerIt->second->TryLoadData(metadata, asset);

		LUX_CORE_WARN("AssetImporter: no loader for asset type {}", (uint16_t)metadata.Type);
		return false;
	}

	bool AssetImporter::TryLoadDataOffThread(const AssetMetadata& metadata, Ref<Asset>& asset)
	{
		LUX_PROFILE_SCOPE_NOSTACK("AssetImporter::TryLoadDataOffThread");
		EnsureInitialized();

		auto serializerIt = s_Serializers.find(metadata.Type);
		if (serializerIt != s_Serializers.end())
			return serializerIt->second->TryLoadDataOffThread(metadata, asset);

		LUX_CORE_WARN("AssetImporter: no loader for asset type {}", (uint16_t)metadata.Type);
		return false;
	}

	void AssetImporter::RegisterDependencies(const AssetMetadata& metadata)
	{
		EnsureInitialized();

		auto serializerIt = s_Serializers.find(metadata.Type);
		if (serializerIt != s_Serializers.end())
			serializerIt->second->RegisterDependencies(metadata);
	}

	Ref<Asset> AssetImporter::ImportAsset(AssetHandle handle, const AssetMetadata& metadata)
	{
		LUX_PROFILE_SCOPE_NOSTACK("AssetImporter::ImportAsset");
		AssetMetadata metadataWithHandle = metadata;
		if (!metadataWithHandle.Handle)
			metadataWithHandle.Handle = handle;

		Ref<Asset> asset;
		if (!TryLoadData(metadataWithHandle, asset))
			return nullptr;

		if (asset)
			asset->Handle = metadataWithHandle.Handle;

		return asset;
	}

	bool AssetImporter::SerializeToAssetPack(AssetHandle handle, FileStreamWriter& stream, AssetSerializationInfo& outInfo)
	{
		LUX_PROFILE_SCOPE_NOSTACK("AssetImporter::SerializeToAssetPack");
		EnsureInitialized();
		outInfo = {};

		if (!AssetManager::IsAssetHandleValid(handle))
			return false;

		const AssetType assetType = AssetManager::GetAssetType(handle);
		auto serializerIt = s_Serializers.find(assetType);
		if (serializerIt == s_Serializers.end())
		{
			LUX_CORE_WARN("AssetImporter: no asset-pack serializer for asset type {}", (uint16_t)assetType);
			return false;
		}

		return serializerIt->second->SerializeToAssetPack(handle, stream, outInfo);
	}

	Ref<Asset> AssetImporter::DeserializeFromAssetPack(FileStreamReader& stream, const AssetPackFile::AssetInfo& assetInfo)
	{
		LUX_PROFILE_SCOPE_NOSTACK("AssetImporter::DeserializeFromAssetPack");
		EnsureInitialized();

		const AssetType assetType = (AssetType)assetInfo.Type;
		auto serializerIt = s_Serializers.find(assetType);
		if (serializerIt == s_Serializers.end())
			return nullptr;

		// A damaged entry can hold YAML that does not parse or a size nothing can allocate; the asset
		// fails to load instead of taking the player down.
		try
		{
			return serializerIt->second->DeserializeFromAssetPack(stream, assetInfo);
		}
		catch (const std::exception& e)
		{
			LUX_CORE_ERROR_TAG("Asset Pack", "Packed {} at offset {} is damaged: {}", Utils::AssetTypeToString(assetType), assetInfo.PackedOffset, e.what());
			return nullptr;
		}
	}

	Ref<Scene> AssetImporter::DeserializeSceneFromAssetPack(FileStreamReader& stream, const AssetPackFile::SceneInfo& sceneInfo)
	{
		LUX_PROFILE_SCOPE_NOSTACK("AssetImporter::DeserializeSceneFromAssetPack");
		EnsureInitialized();

		auto serializerIt = s_Serializers.find(AssetType::Scene);
		if (serializerIt == s_Serializers.end())
			return nullptr;

		auto* sceneSerializer = dynamic_cast<SceneAssetSerializer*>(serializerIt->second.get());
		if (!sceneSerializer)
			return nullptr;

		try
		{
			return sceneSerializer->DeserializeSceneFromAssetPack(stream, sceneInfo);
		}
		catch (const std::exception& e)
		{
			LUX_CORE_ERROR_TAG("Asset Pack", "Packed scene at offset {} is damaged: {}", sceneInfo.PackedOffset, e.what());
			return nullptr;
		}
	}
}

// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "AssetPack.h"

#include "Lux/Localization/Localization.h"
#include "Lux/Asset/AssetImporter.h"
#include "Lux/Asset/AssetManager.h"
#include "Lux/Asset/TextureSerializer.h"
#include "Lux/Renderer/MaterialAsset.h"
#include "Lux/Audio/Sound.h"
#include "Lux/Audio/SoundBank.h"
#include "Lux/Core/Platform.h"
#include "Lux/Project/Project.h"
#include "Lux/Scene/Components.h"
#include "Lux/Scene/Entity.h"
#include "Lux/Scene/Prefab.h"
#include "Lux/Scene/Scene.h"
#include "Lux/Scene/SceneSerializer.h"
#include "Lux/Utilities/FileSystem.h"

namespace Lux
{
	namespace
	{
		static const AssetPackFile::AssetInfo* FindAssetInfo(const AssetPackFile::IndexTable& index, AssetHandle sceneHandle, AssetHandle assetHandle)
		{
			if (sceneHandle)
			{
				auto sceneIt = index.Scenes.find(sceneHandle);
				if (sceneIt != index.Scenes.end())
				{
					auto assetIt = sceneIt->second.Assets.find(assetHandle);
					if (assetIt != sceneIt->second.Assets.end())
						return &assetIt->second;
				}
			}

			for (const auto& [handle, sceneInfo] : index.Scenes)
			{
				auto assetIt = sceneInfo.Assets.find(assetHandle);
				if (assetIt != sceneInfo.Assets.end())
					return &assetIt->second;
			}

			return nullptr;
		}

		static bool IsSerializedByAssetPack(AssetType type)
		{
			switch (type)
			{
				case AssetType::Scene:
				case AssetType::Texture:
				case AssetType::EnvMap:
				case AssetType::MeshSource:
				case AssetType::Mesh:
				case AssetType::StaticMesh:
				case AssetType::Material:
				case AssetType::Audio:
				case AssetType::DialogueTable:
				case AssetType::AudioSurfaceTable:
				case AssetType::Sound:
				case AssetType::SoundBank:
				case AssetType::SpriteSheet:
				case AssetType::Terrain:
				case AssetType::StringTable:
				case AssetType::Prefab:
				case AssetType::Skeleton:
				case AssetType::Animation:
				case AssetType::AnimationGraph:
				case AssetType::ParticleGraph:
					return true;
				default:
					return false;
			}
		}

		static bool AddIfValid(std::unordered_set<AssetHandle>& assets, AssetHandle handle)
		{
			if (!handle || !AssetManager::IsAssetHandleValid(handle) || AssetManager::IsMemoryAsset(handle))
				return false;

			return assets.insert(handle).second;
		}

		static void AddPrefabDependencies(std::unordered_set<AssetHandle>& assets)
		{
			std::vector<AssetHandle> assetQueue(assets.begin(), assets.end());
			for (size_t i = 0; i < assetQueue.size(); i++)
			{
				AssetHandle assetHandle = assetQueue[i];
				if (!AssetManager::IsAssetHandleValid(assetHandle) || AssetManager::GetAssetType(assetHandle) != AssetType::Prefab)
					continue;

				Ref<Prefab> prefab = AssetManager::GetAsset<Prefab>(assetHandle);
				if (!prefab)
					continue;

				std::unordered_set<AssetHandle> prefabAssets = prefab->GetAssetList(true);
				for (AssetHandle childHandle : prefabAssets)
				{
					if (AddIfValid(assets, childHandle))
						assetQueue.push_back(childHandle);
				}
			}
		}

		static std::unordered_set<AssetHandle> CollectSceneAssetList(Ref<Scene> scene)
		{
			std::unordered_set<AssetHandle> assets = scene ? scene->GetAssetList() : std::unordered_set<AssetHandle>{};
			for (auto it = assets.begin(); it != assets.end();)
			{
				if (!*it || !AssetManager::IsAssetHandleValid(*it) || AssetManager::IsMemoryAsset(*it))
					it = assets.erase(it);
				else
					++it;
			}

			AddPrefabDependencies(assets);
			return assets;
		}
	}

	AssetPack::AssetPack(const std::filesystem::path& path)
		: m_Path(path)
	{
	}

	void AssetPack::AddAsset(Ref<Asset> asset)
	{
		if (!asset)
			return;

		m_AssetHandleIndex.insert(asset->Handle);
	}

	void AssetPack::Serialize()
	{
	}

	Ref<Scene> AssetPack::LoadScene(AssetHandle sceneHandle)
	{
		LUX_PROFILE_SCOPE_NOSTACK("AssetPack::LoadScene");
		auto it = m_File.Index.Scenes.find(sceneHandle);
		if (it == m_File.Index.Scenes.end())
			return nullptr;

		FileStreamReader stream(m_Path);
		Ref<Scene> scene = AssetImporter::DeserializeSceneFromAssetPack(stream, it->second);
		if (scene)
			scene->Handle = sceneHandle;
		return scene;
	}

	Ref<Asset> AssetPack::LoadAsset(AssetHandle sceneHandle, AssetHandle assetHandle)
	{
		LUX_PROFILE_SCOPE_NOSTACK("AssetPack::LoadAsset");
		const AssetPackFile::AssetInfo* assetInfo = FindAssetInfo(m_File.Index, sceneHandle, assetHandle);
		if (!assetInfo)
			return nullptr;

		FileStreamReader stream(m_Path);
		Ref<Asset> asset = AssetImporter::DeserializeFromAssetPack(stream, *assetInfo);
		if (asset)
			asset->Handle = assetHandle;
		return asset;
	}

	uint64_t AssetPack::GetPackedSize(AssetHandle sceneHandle, AssetHandle assetHandle) const
	{
		const AssetPackFile::AssetInfo* assetInfo = FindAssetInfo(m_File.Index, sceneHandle, assetHandle);
		return assetInfo ? assetInfo->PackedSize : 0;
	}

	bool AssetPack::IsAssetHandleValid(AssetHandle assetHandle) const
	{
		return m_AssetHandleIndex.find(assetHandle) != m_AssetHandleIndex.end();
	}

	bool AssetPack::IsAssetHandleValid(AssetHandle sceneHandle, AssetHandle assetHandle) const
	{
		auto sceneIterator = m_File.Index.Scenes.find(sceneHandle);
		if (sceneIterator == m_File.Index.Scenes.end())
			return false;

		return sceneIterator->second.Assets.find(assetHandle) != sceneIterator->second.Assets.end();
	}

	bool AssetPack::HasAppBinary() const
	{
		return m_File.Index.PackedAppBinarySize > sizeof(uint64_t);
	}

	Buffer AssetPack::ReadAppBinary()
	{
		FileStreamReader stream(m_Path);
		stream.SetStreamPosition(m_File.Index.PackedAppBinaryOffset);
		Buffer buffer;
		if (!stream.ReadBuffer(buffer) || m_File.Index.PackedAppBinarySize != buffer.Size + sizeof(uint64_t))
		{
			LUX_CORE_ERROR_TAG("Asset Pack", "'{}' is damaged: the app binary does not match its index entry", m_Path.string());
			buffer.Release();
		}
		return buffer;
	}

	uint64_t AssetPack::GetBuildVersion()
	{
		return m_File.Header.BuildVersion;
	}

	AssetType AssetPack::GetAssetType(AssetHandle sceneHandle, AssetHandle assetHandle) const
	{
		const AssetPackFile::AssetInfo* assetInfo = FindAssetInfo(m_File.Index, sceneHandle, assetHandle);
		return assetInfo ? (AssetType)assetInfo->Type : AssetType::None;
	}

	namespace
	{
		// Which of the export's textures its materials sample, and how (TextureImportCompression::Auto).
		std::unordered_map<AssetHandle, TexturePackUsage> CollectTextureUsage(const std::unordered_set<AssetHandle>& assets)
		{
			std::unordered_map<AssetHandle, TexturePackUsage> usage;
			const auto use = [&](AssetHandle texture, TexturePackUsage how)
			{
				if (!texture)
					return;
				const auto [it, added] = usage.try_emplace(texture, how);
				if (!added && it->second != how)
					it->second = TexturePackUsage::Keep;
			};

			for (AssetHandle handle : assets)
			{
				if (AssetManager::GetAssetType(handle) != AssetType::Material)
					continue;
				Ref<MaterialAsset> material = AssetManager::GetAsset<MaterialAsset>(handle);
				if (!material)
					continue;

				const MaterialSurfaceParameters surface = material->GetSurfaceParameters();
				use(material->GetAlbedoMapHandle(), surface.AlphaMode == MaterialAlphaMode::Cutout ? TexturePackUsage::Keep : TexturePackUsage::Color);
				use(surface.EmissiveMap, TexturePackUsage::Color);
				use(surface.DetailAlbedoMap, TexturePackUsage::Color);
				use(material->GetNormalMapHandle(), TexturePackUsage::Normal);
				use(surface.DetailNormalMap, TexturePackUsage::Normal);
				use(material->GetMetalnessMapHandle(), TexturePackUsage::Data);
				use(material->GetRoughnessMapHandle(), TexturePackUsage::Data);
				use(surface.OcclusionMap, TexturePackUsage::Data);
				use(surface.HeightMap, TexturePackUsage::Data);
				use(surface.DetailMaskMap, TexturePackUsage::Data);
				use(surface.DiffuseTransmissionMap, TexturePackUsage::Data);
			}
			return usage;
		}
	}

	Ref<AssetPack> AssetPack::CreateFromActiveProject(std::atomic<float>& progress)
	{
		LUX_PROFILE_SCOPE_NOSTACK("AssetPack::CreateFromActiveProject");
		AssetPackFile assetPackFile;
		assetPackFile.Header.BuildVersion = Platform::GetCurrentDateTimeU64();
		progress = 0.0f;

		std::unordered_set<AssetHandle> fullAssetList;
		const std::unordered_set<AssetHandle> sceneHandles = AssetManager::GetAllAssetsWithType<Scene>();
		const uint32_t sceneCount = (uint32_t)sceneHandles.size();
		if (sceneCount == 0)
		{
			LUX_CORE_ERROR("There are no scenes in the project. Nothing to serialize to asset pack.");
			return nullptr;
		}

		const AssetHandle surfaceTable = Project::GetActive()->GetConfig().Audio.SurfaceTable;
		if (surfaceTable && (!AssetManager::IsAssetHandleValid(surfaceTable)
			|| AssetManager::GetAssetType(surfaceTable) != AssetType::AudioSurfaceTable || AssetManager::IsMemoryAsset(surfaceTable)))
		{
			LUX_CORE_ERROR_TAG("Audio", "Cannot export missing or invalid project surface table {}", static_cast<uint64_t>(surfaceTable));
			return nullptr;
		}

		const AssetHandle dialogueTable = Project::GetActive()->GetConfig().Audio.Dialogue.Table;
		if (dialogueTable && (!AssetManager::IsAssetHandleValid(dialogueTable)
			|| AssetManager::GetAssetType(dialogueTable) != AssetType::DialogueTable || AssetManager::IsMemoryAsset(dialogueTable)))
		{
			LUX_CORE_ERROR_TAG("Audio", "Cannot export missing or invalid dialogue table {}", static_cast<uint64_t>(dialogueTable));
			return nullptr;
		}

		const float progressIncrement = 0.5f / (float)sceneCount;
		// Audio ships whole: components, zones, the music director, dialogue and scripts all name clips and Sounds.
		std::unordered_set<AssetHandle> audioFiles = AssetManager::GetAllAssetsWithType<AudioFile>();
		const std::unordered_set<AssetHandle> sounds = AssetManager::GetAllAssetsWithType<Sound>();
		audioFiles.insert(sounds.begin(), sounds.end());
		const std::unordered_set<AssetHandle> banks = AssetManager::GetAllAssetsWithType<SoundBank>();
		audioFiles.insert(banks.begin(), banks.end());
		fullAssetList.insert(audioFiles.begin(), audioFiles.end());
		// Any text may name a key, so every string table ships.
		const std::unordered_set<AssetHandle> stringTables = AssetManager::GetAllAssetsWithType<StringTable>();

		for (AssetHandle sceneHandle : sceneHandles)
		{
			const AssetMetadata metadata = Project::GetEditorAssetManager()->GetMetadata(sceneHandle);
			Ref<Scene> scene = Ref<Scene>::Create();
			SceneSerializer serializer(scene);
			LUX_CORE_TRACE("Deserializing Scene: {}", metadata.FilePath);

			if (!serializer.Deserialize(Project::GetActiveAssetDirectory() / metadata.FilePath))
			{
				LUX_CORE_ERROR("Failed to deserialize scene '{}' ({})", metadata.FilePath.string(), sceneHandle);
				continue;
			}
			scene->SyncAllPrefabInstances(); // the hierarchy that ships, so its assets are the ones listed

			std::unordered_set<AssetHandle> sceneAssetList = CollectSceneAssetList(scene);
			sceneAssetList.insert(audioFiles.begin(), audioFiles.end());
			sceneAssetList.insert(stringTables.begin(), stringTables.end());
			if (surfaceTable)
				sceneAssetList.insert(surfaceTable);
			if (dialogueTable)
				sceneAssetList.insert(dialogueTable);
			LUX_CORE_TRACE("  Scene has {} used assets", sceneAssetList.size());

			AssetPackFile::SceneInfo& sceneInfo = assetPackFile.Index.Scenes[sceneHandle];

			for (AssetHandle assetHandle : sceneAssetList)
			{
				const AssetType assetType = AssetManager::GetAssetType(assetHandle);
				if (!IsSerializedByAssetPack(assetType))
				{
					LUX_CORE_WARN("Skipping unsupported asset-pack type {} ({})", (uint16_t)assetType, (uint64_t)assetHandle);
					continue;
				}

				sceneInfo.Assets[assetHandle].Type = (uint16_t)assetType;
			}

			fullAssetList.insert(sceneAssetList.begin(), sceneAssetList.end());
			progress = progress + progressIncrement;
		}

		LUX_CONSOLE_LOG_INFO("Project contains {} used assets", fullAssetList.size());
		LUX_CORE_TRACE("Complete AssetPack:");
		for (AssetHandle handle : fullAssetList)
		{
			const AssetMetadata metadata = Project::GetEditorAssetManager()->GetMetadata(handle);
			const bool isMemory = AssetManager::IsMemoryAsset(handle);
			LUX_CORE_TRACE("{}: {} ({}{})", Utils::AssetTypeToString(AssetManager::GetAssetType(handle)), handle,
				isMemory ? "Memory" : "Physical: ", isMemory ? "" : metadata.FilePath.string());
		}

		Buffer appBinary;
		if (std::filesystem::exists(Project::GetActiveScriptModuleFilePath()))
			appBinary = FileSystem::ReadBytes(Project::GetActiveScriptModuleFilePath());

		const std::filesystem::path packPath = Project::GetActiveAssetDirectory() / "AssetPack.lap";
		const Ref<Project> activeProject = Project::GetActive();
		const std::optional<Obfuscation::Key> packKey = activeProject ? activeProject->GetConfig().Obfuscation.ExportKey() : std::nullopt;
		if (activeProject && activeProject->GetConfig().Obfuscation.Exports && !packKey)
		{
			LUX_CORE_ERROR_TAG("Asset Pack", "The project asks for an obfuscated export but has no valid key");
			return nullptr;
		}
		if (packKey)
			Obfuscation::SetActiveKey(*packKey); // the pack is read back below
		TextureSerializer::SetPackUsage(CollectTextureUsage(fullAssetList));
		if (!AssetPackSerializer::Serialize(packPath, assetPackFile, appBinary, progress, packKey ? &*packKey : nullptr))
			return nullptr;
		progress = 1.0f;

		std::unordered_map<AssetHandle, AssetPackFile::AssetInfo> serializedAssets;
		for (auto& [sceneHandle, sceneInfo] : assetPackFile.Index.Scenes)
		{
			for (auto& [assetHandle, assetInfo] : sceneInfo.Assets)
			{
				if (serializedAssets.find(assetHandle) == serializedAssets.end())
					serializedAssets[assetHandle] = assetInfo;
			}
		}

		LUX_CORE_TRACE_TAG("Asset Pack", "Serialized Assets:");
		for (const auto& [handle, info] : serializedAssets)
		{
			const AssetMetadata metadata = Project::GetEditorAssetManager()->GetMetadata(handle);
			LUX_CORE_TRACE_TAG("Asset Pack", "{}: {} (offset = {}, size = {})",
				Utils::AssetTypeToString(metadata.Type), metadata.FilePath.string(), info.PackedOffset, info.PackedSize);
		}

		return Load(packPath);
	}

	Ref<AssetPack> AssetPack::LoadActiveProject()
	{
		return Load(Project::GetActiveAssetDirectory() / "AssetPack.lap");
	}

	Ref<AssetPack> AssetPack::Load(const std::filesystem::path& path)
	{
		LUX_PROFILE_SCOPE_NOSTACK("AssetPack::Load");
		Ref<AssetPack> assetPack = Ref<AssetPack>::Create();
		assetPack->m_Path = path;

		// DeserializeIndex reports what is wrong; a missing or damaged pack is the caller's to handle.
		if (!AssetPackSerializer::DeserializeIndex(assetPack->m_Path, assetPack->m_File))
			return nullptr;

		for (const auto& [sceneHandle, sceneInfo] : assetPack->m_File.Index.Scenes)
		{
			assetPack->m_AssetHandleIndex.insert(sceneHandle);
			for (const auto& [assetHandle, assetInfo] : sceneInfo.Assets)
				assetPack->m_AssetHandleIndex.insert(assetHandle);
		}

#ifndef LUX_DIST
		{
			LUX_CORE_INFO_TAG("Asset Pack", "-----------------------------------------------------");
			LUX_CORE_INFO_TAG("Asset Pack", "AssetPack Dump {}", assetPack->m_Path.string());
			LUX_CORE_INFO_TAG("Asset Pack", "-----------------------------------------------------");
			std::unordered_map<AssetType, uint32_t> typeCounts;
			std::unordered_set<AssetHandle> duplicatePreventionSet;
			for (const auto& [sceneHandle, sceneInfo] : assetPack->m_File.Index.Scenes)
			{
				LUX_CORE_INFO_TAG("Asset Pack", "Scene {}:", sceneHandle);
				for (const auto& [assetHandle, assetInfo] : sceneInfo.Assets)
				{
					const AssetType type = (AssetType)assetInfo.Type;
					LUX_CORE_INFO_TAG("Asset Pack", "  {} - {}", Utils::AssetTypeToString(type), assetHandle);

					if (duplicatePreventionSet.find(assetHandle) == duplicatePreventionSet.end())
					{
						duplicatePreventionSet.insert(assetHandle);
						typeCounts[type]++;
					}
				}
			}
			LUX_CORE_INFO_TAG("Asset Pack", "-----------------------------------------------------");
			LUX_CORE_INFO_TAG("Asset Pack", "Summary:");
			for (const auto& [type, count] : typeCounts)
				LUX_CORE_INFO_TAG("Asset Pack", "  {} {}", count, Utils::AssetTypeToString(type));
			LUX_CORE_INFO_TAG("Asset Pack", "-----------------------------------------------------");
		}
#endif

		return assetPack;
	}
}

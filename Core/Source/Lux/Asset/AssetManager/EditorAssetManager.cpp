// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "Lux/Asset/AssetManager/EditorAssetManager.h"
#include "Lux/Core/SimulationThread.h"

#include "Lux/Asset/AssetManager.h"
#include "Lux/Asset/AssetImporter.h"
#include "Lux/Asset/AssetReference.h"
#include "Lux/Project/Project.h"
#include "Lux/Renderer/MaterialAsset.h"
#include "Lux/Renderer/Mesh.h"
#include "Lux/Renderer/Renderer.h"
#include "Lux/Renderer/Texture.h"
#include "Lux/Utilities/FileSystem.h"

#include <algorithm>
#include <fstream>
#include <map>
#include <sstream>
#include "Lux/Serialization/Yaml.h"

namespace Lux
{
	namespace
	{
		AssetMetadata s_NullMetadata;

		// The active project's manager, or null in the player (Ref::As is unchecked, so confirm the type).
		Ref<EditorAssetManager> ActiveEditorManager()
		{
			Ref<AssetManagerBase> base = Project::GetAssetManager();
			if (!base || !dynamic_cast<EditorAssetManager*>(base.Raw()))
				return {};
			return base.As<EditorAssetManager>();
		}

		// What AssetReference reaches the registry through (AssetReference.h). Read-only lookups.
		AssetHandle ReferenceFindByKey(const std::string& key)
		{
			Ref<EditorAssetManager> manager = ActiveEditorManager();
			return manager ? manager->GetAssetHandleFromPathKey(key) : AssetHandle(0);
		}

		AssetHandle ReferenceFindByPath(const std::string& path)
		{
			Ref<EditorAssetManager> manager = ActiveEditorManager();
			return manager ? manager->GetAssetHandleFromFilePath(std::filesystem::path(path).lexically_normal()) : AssetHandle(0);
		}

		bool ReferencePathOfHandle(AssetHandle handle, std::string& outPath)
		{
			Ref<EditorAssetManager> manager = ActiveEditorManager();
			if (!manager)
				return false;
			const AssetMetadata metadata = manager->GetMetadata(handle);
			if (!metadata.IsValid() || metadata.FilePath.empty())
				return false;
			outPath = metadata.FilePath.generic_string();
			return true;
		}

		void ReferenceFindByFilename(const std::string& filename, std::vector<std::string>& outPaths)
		{
			if (Ref<EditorAssetManager> manager = ActiveEditorManager())
				manager->FindPathsByFilename(filename, outPaths);
		}

		template<typename TAsset>
		void RegisterMaterialTableDependencies(EditorAssetManager& manager, const Ref<TAsset>& asset)
		{
			if (!asset)
				return;

			Ref<MaterialTable> materialTable = asset->GetMaterials();
			if (!materialTable)
				return;

			for (const auto& [slot, materialHandle] : materialTable->GetMaterials())
			{
				(void)slot;
				if (materialHandle)
					manager.RegisterDependency(materialHandle, asset->Handle);
			}
		}

		void RegisterMeshSourceMaterialDependencies(EditorAssetManager& manager, const Ref<MeshSource>& meshSource)
		{
			if (!meshSource)
				return;

			for (AssetHandle materialHandle : meshSource->GetMaterials())
			{
				if (materialHandle)
					manager.RegisterDependency(materialHandle, meshSource->Handle);
			}
		}
	}

	EditorAssetManager::EditorAssetManager()
	{
		m_AssetThread = Ref<EditorAssetSystem>::Create();
		AssetImporter::Init();

		// Saved asset references resolve through the registry (AssetReference.h).
		AssetReference::Hooks& hooks = AssetReference::GetHooks();
		hooks.FindByKey = &ReferenceFindByKey;
		hooks.FindByPath = &ReferenceFindByPath;
		hooks.PathOfHandle = &ReferencePathOfHandle;
		hooks.FindByFilename = &ReferenceFindByFilename;

		if (Project::GetActive() && !Project::GetActiveProjectDirectory().empty())
		{
			LoadAssetRegistry();
			ReloadAssets();
		}
	}

	EditorAssetManager::~EditorAssetManager()
	{
		Shutdown();
	}

	void EditorAssetManager::Shutdown()
	{
		if (m_AssetThread)
		{
			m_AssetThread->Stop();
			m_AssetThread = nullptr;
		}
		m_DeferredRealize.clear();
		m_DeferredRealizeCount.store(0, std::memory_order_relaxed);

		if (Project::GetActive() && !Project::GetActiveProjectDirectory().empty())
			WriteRegistryToFile();
	}

	AssetType EditorAssetManager::GetAssetType(AssetHandle assetHandle)
	{
		if (auto memoryAsset = GetMemoryAsset(assetHandle))
			return memoryAsset->GetAssetType();

		// Read the entry in place: GetMetadata returns a copy, and copying an AssetMetadata copies
		// its path. These lookups run per mesh and per material every frame.
		std::shared_lock lock(m_AssetRegistryMutex);
		const auto it = m_AssetRegistry.find(assetHandle);
		return it != m_AssetRegistry.end() && it->second.IsValid() ? it->second.Type : AssetType::None;
	}

	Ref<Asset> EditorAssetManager::GetAsset(AssetHandle assetHandle)
	{
		SyncWithAssetThread();

		Ref<Asset> asset = GetAssetIncludingInvalid(assetHandle);
		return asset;
	}

	AsyncAssetResult<Asset> EditorAssetManager::GetAssetAsync(AssetHandle assetHandle)
	{
		SimulationThread::WaitForSubmission();
		const auto assetLock = SimulationThread::LockAssets();
		SyncWithAssetThread();

		if (auto memoryAsset = GetMemoryAsset(assetHandle))
			return { memoryAsset, true };

		AssetMetadata metadata = GetMetadata(assetHandle);
		if (!metadata.IsValid())
			return {};

		if (metadata.IsDataLoaded && m_LoadedAssets.contains(assetHandle))
			return { m_LoadedAssets.at(assetHandle), true };

		if (metadata.Status != AssetStatus::Loading)
		{
			metadata.Status = AssetStatus::Loading;
			SetMetadata(assetHandle, metadata);
			LoadAssetAsync(assetHandle);
		}

		return {};
	}

	void EditorAssetManager::AddMemoryOnlyAsset(Ref<Asset> asset)
	{
		if (!asset)
			return;

		if (!asset->Handle)
			asset->Handle = AssetHandle();

		asset->Flags = (uint16_t)AssetFlag::None;

		std::scoped_lock lock(m_MemoryAssetsMutex);
		m_MemoryAssets[asset->Handle] = asset;
	}

	bool EditorAssetManager::ReloadData(AssetHandle assetHandle)
	{
		LUX_PROFILE_SCOPE_NOSTACK("EditorAssetManager::ReloadData");
		if (IsMemoryAsset(assetHandle))
			return GetMemoryAsset(assetHandle) != nullptr;

		AssetMetadata metadata = GetMetadata(assetHandle);
		if (!metadata.IsValid())
			return false;

		m_LoadedAssets.erase(assetHandle);
		DeregisterDependencies(assetHandle);
		metadata.IsDataLoaded = false;
		metadata.Status = AssetStatus::None;
		SetMetadata(assetHandle, metadata);

		Ref<Asset> asset;
		if (!LoadAssetData(metadata, asset))
			return false;

		MarkDataChanged();
		UpdateDependents(assetHandle);
		return asset != nullptr;
	}

	void EditorAssetManager::ReloadDataAsync(AssetHandle assetHandle)
	{
		if (IsMemoryAsset(assetHandle))
			return;

		AssetMetadata metadata = GetMetadata(assetHandle);
		if (!metadata.IsValid())
			return;

		m_LoadedAssets.erase(assetHandle);
		DeregisterDependencies(assetHandle);
		metadata.IsDataLoaded = false;
		metadata.Status = AssetStatus::Loading;
		SetMetadata(assetHandle, metadata);
		LoadAssetAsync(assetHandle);
	}

	bool EditorAssetManager::SetGenerateLightmapUVs(AssetHandle handle, bool enabled)
	{
		const AssetMetadata previous = GetMetadata(handle);
		if (!previous.IsValid() || previous.Type != AssetType::MeshSource || previous.Status == AssetStatus::Loading)
			return false;
		if (previous.GenerateLightmapUVs == enabled)
			return true;

		AssetMetadata updated = previous;
		updated.GenerateLightmapUVs = enabled;
		SetMetadata(handle, updated);
		if (!WriteRegistryToFile())
		{
			SetMetadata(handle, previous);
			return false;
		}
		ReloadDataAsync(handle);
		return true;
	}

	bool EditorAssetManager::SetTextureResidency(AssetHandle handle, TextureResidency residency)
	{
		const AssetMetadata original = GetMetadata(handle);
		if (!original.IsValid() || original.Type != AssetType::Texture || original.Status == AssetStatus::Loading)
			return false;
		if (original.Residency == residency)
			return true;
		AssetMetadata updated = original;
		updated.Residency = residency;
		SetMetadata(handle, updated);
		if (!WriteRegistryToFile())
		{
			SetMetadata(handle, original);
			return false;
		}
		ReloadDataAsync(handle);
		return true;
	}

	bool EditorAssetManager::SetImportOptions(AssetHandle handle, const TextureImportOptions& options)
	{
		const AssetMetadata original = GetMetadata(handle);
		if (!original.IsValid() || original.Type != AssetType::Texture || original.Status == AssetStatus::Loading)
			return false;
		if (original.TextureImport == options)
			return true;
		AssetMetadata updated = original;
		updated.TextureImport = options;
		SetMetadata(handle, updated);
		if (!WriteRegistryToFile())
		{
			SetMetadata(handle, original);
			return false;
		}
		ReloadDataAsync(handle);
		return true;
	}

	bool EditorAssetManager::SetImportOptions(AssetHandle handle, const MeshImportOptions& options)
	{
		const AssetMetadata original = GetMetadata(handle);
		if (!original.IsValid() || original.Type != AssetType::MeshSource || original.Status == AssetStatus::Loading)
			return false;
		if (original.MeshImport == options)
			return true;
		AssetMetadata updated = original;
		updated.MeshImport = options;
		SetMetadata(handle, updated);
		if (!WriteRegistryToFile())
		{
			SetMetadata(handle, original);
			return false;
		}
		ReloadDataAsync(handle);
		return true;
	}

	void EditorAssetManager::PollSourceFiles()
	{
		LUX_PROFILE_SCOPE_NOSTACK("EditorAssetManager::PollSourceFiles");
		const auto now = std::chrono::steady_clock::now();
		if (now < m_NextSourceFilePoll)
			return;
		m_NextSourceFilePoll = now + std::chrono::seconds(1);

		// Watched once loaded, and from then on even when a reload failed, so a repaired file is picked up.
		for (const auto& [handle, asset] : m_LoadedAssets)
		{
			const AssetType type = asset ? asset->GetAssetType() : AssetType::None;
			if ((type == AssetType::Texture || type == AssetType::EnvMap || type == AssetType::MeshSource) && !m_SourceFileTimes.contains(handle))
			{
				if (const AssetMetadata metadata = GetMetadata(handle); metadata.IsValid())
					m_SourceFileTimes[handle] = { metadata.FileLastWriteTime, 0 };
			}
		}

		std::vector<AssetHandle> changed;
		for (auto& [handle, times] : m_SourceFileTimes)
		{
			const AssetMetadata metadata = GetMetadata(handle);
			if (!metadata.IsValid() || metadata.Status == AssetStatus::Loading)
				continue;

			const std::filesystem::path path = GetFileSystemPath(metadata);
			std::error_code ec;
			const uint64_t written = std::filesystem::exists(path, ec) ? FileSystem::GetLastWriteTime(path) : 0;
			if (written == 0 || written == times.Loaded)
				times.Pending = 0;
			else if (written != times.Pending)
				times.Pending = written;
			else
			{
				times = { written, 0 };
				changed.push_back(handle);
			}
		}

		for (AssetHandle handle : changed)
		{
			LUX_CORE_INFO_TAG("AssetManager", "'{}' changed on disk, re-importing", GetMetadata(handle).FilePath.generic_string());
			if (GetMetadata(handle).Type == AssetType::EnvMap)
				ReloadData(handle);
			else
				ReloadDataAsync(handle);
		}
	}

	bool EditorAssetManager::EnsureCurrent(AssetHandle assetHandle)
	{
		if (IsMemoryAsset(assetHandle))
			return true;

		AssetMetadata metadata = GetMetadata(assetHandle);
		if (!metadata.IsValid())
			return false;

		if (!FileExists(metadata))
		{
			metadata.Status = AssetStatus::Missing;
			metadata.IsDataLoaded = false;
			m_LoadedAssets.erase(assetHandle);
			SetMetadata(assetHandle, metadata);
			return false;
		}

		uint64_t currentTimestamp = FileSystem::GetLastWriteTime(GetFileSystemPath(metadata));
		if (!metadata.IsDataLoaded || currentTimestamp > metadata.FileLastWriteTime)
			return ReloadData(assetHandle);

		return metadata.Status != AssetStatus::Invalid && metadata.Status != AssetStatus::Missing;
	}

	bool EditorAssetManager::EnsureAllLoadedCurrent()
	{
		bool allCurrent = true;

		std::vector<AssetHandle> handles;
		handles.reserve(m_LoadedAssets.size());
		for (const auto& [handle, asset] : m_LoadedAssets)
		{
			(void)asset;
			handles.push_back(handle);
		}

		for (AssetHandle handle : handles)
			allCurrent &= EnsureCurrent(handle);

		return allCurrent;
	}

	bool EditorAssetManager::IsAssetHandleValid(AssetHandle assetHandle)
	{
		if (GetMemoryAsset(assetHandle))
			return true;

		std::shared_lock lock(m_AssetRegistryMutex);
		const auto it = m_AssetRegistry.find(assetHandle);
		return it != m_AssetRegistry.end() && it->second.IsValid();
	}

	Ref<Asset> EditorAssetManager::GetMemoryAsset(AssetHandle handle)
	{
		std::shared_lock lock(m_MemoryAssetsMutex);
		auto it = m_MemoryAssets.find(handle);
		return it != m_MemoryAssets.end() ? it->second : nullptr;
	}

	bool EditorAssetManager::IsAssetLoaded(AssetHandle handle)
	{
		if (IsMemoryAsset(handle))
			return true;

		AssetMetadata metadata = GetMetadata(handle);
		const auto assetLock = SimulationThread::LockAssets();
		return metadata.IsValid() && metadata.IsDataLoaded && m_LoadedAssets.contains(handle);
	}

	bool EditorAssetManager::IsAssetValid(AssetHandle handle)
	{
		if (IsMemoryAsset(handle))
			return true;

		AssetMetadata metadata = GetMetadata(handle);
		if (!metadata.IsValid())
			return false;

		if (!metadata.IsDataLoaded)
			return GetAsset(handle) != nullptr;

		return metadata.Status == AssetStatus::Ready && m_LoadedAssets.contains(handle);
	}

	bool EditorAssetManager::IsAssetMissing(AssetHandle handle)
	{
		if (IsMemoryAsset(handle))
			return false;

		AssetMetadata metadata = GetMetadata(handle);
		if (!metadata.IsValid())
			return false;

		if (!FileExists(metadata))
		{
			SetMetadata(handle, metadata);
			m_LoadedAssets.erase(handle);
			return true;
		}

		return false;
	}

	bool EditorAssetManager::IsMemoryAsset(AssetHandle handle)
	{
		std::shared_lock lock(m_MemoryAssetsMutex);
		return m_MemoryAssets.find(handle) != m_MemoryAssets.end();
	}

	bool EditorAssetManager::IsPhysicalAsset(AssetHandle handle)
	{
		return !IsMemoryAsset(handle) && GetMetadata(handle).IsValid();
	}

	void EditorAssetManager::RemoveAsset(AssetHandle handle)
	{
		{
			std::scoped_lock lock(m_MemoryAssetsMutex);
			m_MemoryAssets.erase(handle);
		}

		m_LoadedAssets.erase(handle);
		DeregisterDependencies(handle);

		size_t registered;
		{
			std::unique_lock lock(m_AssetRegistryMutex);
			registered = m_AssetRegistry.Remove(handle);
		}

		// Memory assets are never in the registry: don't rewrite the file for them.
		if (registered)
			WriteRegistryToFile();
	}

	void EditorAssetManager::RegisterDependency(AssetHandle dependency, AssetHandle handle)
	{
		if (!dependency || !handle || dependency == handle)
			return;

		std::scoped_lock lock(m_AssetDependenciesMutex);
		m_AssetDependencies[handle].insert(dependency);
		m_AssetDependents[dependency].insert(handle);
	}

	void EditorAssetManager::DeregisterDependency(AssetHandle dependency, AssetHandle handle)
	{
		std::scoped_lock lock(m_AssetDependenciesMutex);
		if (m_AssetDependencies.contains(handle))
		{
			m_AssetDependencies[handle].erase(dependency);
			if (m_AssetDependencies[handle].empty())
				m_AssetDependencies.erase(handle);
		}

		if (m_AssetDependents.contains(dependency))
		{
			m_AssetDependents[dependency].erase(handle);
			if (m_AssetDependents[dependency].empty())
				m_AssetDependents.erase(dependency);
		}
	}

	void EditorAssetManager::DeregisterDependencies(AssetHandle handle)
	{
		std::scoped_lock lock(m_AssetDependenciesMutex);
		auto it = m_AssetDependencies.find(handle);
		if (it == m_AssetDependencies.end())
			return;

		for (AssetHandle dependency : it->second)
		{
			if (m_AssetDependents.contains(dependency))
			{
				m_AssetDependents[dependency].erase(handle);
				if (m_AssetDependents[dependency].empty())
					m_AssetDependents.erase(dependency);
			}
		}

		m_AssetDependencies.erase(it);
	}

	std::unordered_set<AssetHandle> EditorAssetManager::GetDependencies(AssetHandle handle)
	{
		std::shared_lock lock(m_AssetDependenciesMutex);
		auto it = m_AssetDependencies.find(handle);
		return it != m_AssetDependencies.end() ? it->second : std::unordered_set<AssetHandle>{};
	}

	Ref<Texture2D> EditorAssetManager::FetchTexture(AssetHandle handle, bool& pending)
	{
		pending = false;
		auto* editor = dynamic_cast<EditorAssetManager*>(Project::GetAssetManager().Raw());
		if (!editor || !Application::IsMainThread())
			return AssetManager::GetAsset<Texture2D>(handle);

		const AssetMetadata metadata = editor->GetMetadata(handle);
		if (!metadata.IsValid() || metadata.Type != AssetType::Texture || metadata.Residency != TextureResidency::Resident
			|| metadata.IsDataLoaded || metadata.Status == AssetStatus::Invalid || metadata.Status == AssetStatus::Missing)
			return AssetManager::GetAsset<Texture2D>(handle);

		AsyncAssetResult<Asset> result = editor->GetAssetAsync(handle);
		if (result.IsReady)
			return result.Asset.As<Texture2D>();
		pending = true;
		return nullptr;
	}

	void EditorAssetManager::SyncWithAssetThread()
	{
		LUX_PROFILE_SCOPE_NOSTACK("EditorAssetManager::SyncWithAssetThread");
		// Nothing is committed while the game update and render submission overlap; the next sync does it.
		if (!m_AssetThread || SimulationThread::IsForked())
			return;

		std::vector<EditorAssetLoadResponse> loadedAssets;
		m_AssetThread->SyncLoadedAssets(loadedAssets);

		const bool onMainThread = Application::IsMainThread();
		auto isUnrealizedTexture = [](const EditorAssetLoadResponse& response)
		{
			return response.Asset && response.Asset->GetAssetType() == AssetType::Texture && !response.Asset.As<Texture2D>()->IsRealized();
		};

		// A decoded texture still needs its GPU image, and the upload and mip chain that come with it cost the render
		// thread about half a millisecond each (a project with a hundred textures stalled a frame for 70 ms when
		// they all came at once). They are realized under a budget of 4 megapixels per frame, oldest first, and the
		// asset is committed once it is whole. Off the main thread there is no budget: the image is made at once.
		std::vector<EditorAssetLoadResponse> ready;
		for (auto& response : loadedAssets)
		{
			if (!isUnrealizedTexture(response))
			{
				ready.push_back(std::move(response));
				continue;
			}
			if (!onMainThread)
			{
				response.Asset.As<Texture2D>()->Realize();
				ready.push_back(std::move(response));
				continue;
			}
			m_DeferredRealize.push_back(std::move(response));
		}

		if (onMainThread && !m_DeferredRealize.empty())
		{
			// The cost is on the render thread, so the budget counts pixels (upload plus a mip chain) instead of
			// measuring the main thread's few microseconds of recording. One texture always goes through.
			constexpr uint64_t k_PixelBudget = 4ull * 1024 * 1024;
			const uint64_t frame = Application::Get().GetFrameNumber();
			if (frame != m_RealizeFrame)
			{
				m_RealizeFrame = frame;
				m_RealizePixelsUsed = 0;
			}
			while (!m_DeferredRealize.empty() && m_RealizePixelsUsed < k_PixelBudget)
			{
				EditorAssetLoadResponse response = std::move(m_DeferredRealize.front());
				m_DeferredRealize.pop_front();
				Ref<Texture2D> texture = response.Asset.As<Texture2D>();
				m_RealizePixelsUsed += static_cast<uint64_t>(texture->GetWidth()) * texture->GetHeight();
				texture->Realize();
				ready.push_back(std::move(response));
			}
		}
		m_DeferredRealizeCount.store(static_cast<uint32_t>(m_DeferredRealize.size()), std::memory_order_relaxed);

		if (ready.empty())
			return;

		// The worker queued these assets' GPU work (uploads, mips, environment maps) before handing them
		// over, so queue it now: the next draw of the asset must come after it.
		if (onMainThread)
			Renderer::ExecuteBackgroundThreadSubmits();

		bool committedTexture = false;
		for (auto& response : ready)
		{
			AssetMetadata metadata = GetMetadata(response.Metadata.Handle);
			if (!metadata.IsValid())
				metadata = response.Metadata;

			if (response.Asset)
			{
				// Loaded synchronously while this one was on its way (a reload clears IsDataLoaded first): keep that one.
				if (metadata.IsDataLoaded && m_LoadedAssets.contains(metadata.Handle))
					continue;

				response.Asset->Handle = metadata.Handle;
				response.Asset->Flags = (uint16_t)AssetFlag::None;
				m_LoadedAssets[metadata.Handle] = response.Asset;
				committedTexture |= response.Asset->GetAssetType() == AssetType::Texture;

				metadata.IsDataLoaded = true;
				metadata.Status = AssetStatus::Ready;
				metadata.FileLastWriteTime = FileSystem::GetLastWriteTime(GetFileSystemPath(metadata));
				SetMetadata(metadata.Handle, metadata);
				RegisterAssetDependencies(response.Asset);
				UpdateDependents(metadata.Handle);
				MarkDataChanged();
			}
			else
			{
				m_LoadedAssets.erase(metadata.Handle);
				metadata.IsDataLoaded = false;
				metadata.Status = FileSystem::Exists(GetFileSystemPath(metadata)) ? AssetStatus::Invalid : AssetStatus::Missing;
				SetMetadata(metadata.Handle, metadata);
			}
		}

		// Materials that were given a placeholder while their textures loaded take them now.
		if (committedTexture)
			MaterialAsset::ResolvePendingTextureMaps();
	}

	std::unordered_set<AssetHandle> EditorAssetManager::GetAllAssetsWithType(AssetType type)
	{
		std::unordered_set<AssetHandle> result;

		{
			std::shared_lock lock(m_MemoryAssetsMutex);
			for (const auto& [handle, asset] : m_MemoryAssets)
			{
				if (asset && asset->GetAssetType() == type)
					result.insert(handle);
			}
		}

		std::shared_lock lock(m_AssetRegistryMutex);
		for (const auto& [handle, metadata] : m_AssetRegistry)
		{
			if (metadata.Type == type)
				result.insert(handle);
		}

		return result;
	}

	AssetMetadata EditorAssetManager::GetMetadata(AssetHandle handle) const
	{
		std::shared_lock lock(m_AssetRegistryMutex);
		if (m_AssetRegistry.Contains(handle))
			return m_AssetRegistry.Get(handle);

		return s_NullMetadata;
	}

	void EditorAssetManager::SetMetadata(AssetHandle handle, const AssetMetadata& metadata)
	{
		std::unique_lock lock(m_AssetRegistryMutex);
		m_AssetRegistry.Set(handle, metadata);
	}

	AssetHandle EditorAssetManager::ImportAsset(const std::filesystem::path& filepath)
	{
		std::filesystem::path path = GetRelativePath(filepath);
		if (path.empty())
			return 0;

		AssetType type = GetAssetTypeFromPath(path);
		if (type == AssetType::None)
			return 0;

		if (auto existingHandle = GetAssetHandleFromFilePath(path); existingHandle)
		{
			AssetMetadata metadata = GetMetadata(existingHandle);
			metadata.FilePath = path;
			metadata.Type = type;
			metadata.FileLastWriteTime = FileSystem::GetLastWriteTime(GetFileSystemPath(metadata));
			if (metadata.Status == AssetStatus::Missing)
				metadata.Status = AssetStatus::None;
			SetMetadata(existingHandle, metadata);
			return existingHandle;
		}

		AssetMetadata metadata;
		metadata.Handle = AssetHandle();
		metadata.FilePath = path;
		metadata.Type = type;
		metadata.FileLastWriteTime = FileSystem::GetLastWriteTime(GetFileSystemPath(metadata));
		SetMetadata(metadata.Handle, metadata);
		WriteRegistryToFile();
		return metadata.Handle;
	}

	AssetHandle EditorAssetManager::ImportScriptAsset(const std::filesystem::path& filepath, uint64_t uuid)
	{
		std::filesystem::path path = GetRelativePath(filepath);
		if (path.empty())
			return 0;

		AssetType type = GetAssetTypeFromPath(path);
		if (type == AssetType::None)
			return 0;

		if (auto existingHandle = GetAssetHandleFromFilePath(path); existingHandle)
		{
			AssetMetadata metadata = GetMetadata(existingHandle);
			metadata.FilePath = path;
			metadata.Type = type;
			metadata.FileLastWriteTime = FileSystem::GetLastWriteTime(GetFileSystemPath(metadata));
			if (metadata.Status == AssetStatus::Missing)
				metadata.Status = AssetStatus::None;
			SetMetadata(existingHandle, metadata);
			return existingHandle;
		}

		AssetMetadata metadata;
		metadata.Handle = uuid;
		metadata.FilePath = path;
		metadata.Type = type;
		metadata.FileLastWriteTime = FileSystem::GetLastWriteTime(GetFileSystemPath(metadata));
		SetMetadata(metadata.Handle, metadata);
		WriteRegistryToFile();
		return metadata.Handle;
	}

	void EditorAssetManager::FindPathsByFilename(const std::string& filename, std::vector<std::string>& outPaths) const
	{
		std::shared_lock lock(m_AssetRegistryMutex);
		for (const auto& [handle, metadata] : m_AssetRegistry)
		{
			if (metadata.FilePath.filename().generic_string() == filename)
				outPaths.push_back(metadata.FilePath.generic_string());
		}
		std::sort(outPaths.begin(), outPaths.end());
	}

	AssetHandle EditorAssetManager::GetAssetHandleFromPathKey(const std::string& key) const
	{
		std::shared_lock lock(m_AssetRegistryMutex);
		return m_AssetRegistry.FindByPathKey(key);
	}

	AssetHandle EditorAssetManager::GetAssetHandleFromFilePath(const std::filesystem::path& filepath) const
	{
		std::filesystem::path relativePath = GetRelativePath(filepath).lexically_normal();
		std::shared_lock lock(m_AssetRegistryMutex);
		if (const AssetHandle indexed = m_AssetRegistry.FindByPathKey(AssetRegistry::PathKey(relativePath)))
			return indexed;

		// Miss: scan with path comparison, which can match what the exact-string index does not.
		for (const auto& [handle, metadata] : m_AssetRegistry)
		{
			if (metadata.FilePath.lexically_normal() == relativePath)
				return handle;
		}

		return 0;
	}

	AssetHandle EditorAssetManager::GetOrImportAsset(const std::filesystem::path& assetRelativePath)
	{
		if (AssetHandle handle = GetAssetHandleFromFilePath(assetRelativePath))
			return handle;

		const std::filesystem::path filesystemPath = Project::GetActiveAssetDirectory() / assetRelativePath;
		if (!std::filesystem::exists(filesystemPath))
			return 0;

		return ImportAsset(filesystemPath);
	}

	AssetType EditorAssetManager::GetAssetTypeFromExtension(const std::string& extension) const
	{
		return AssetExtensions::GetAssetTypeFromExtension(extension);
	}

	std::string EditorAssetManager::GetDefaultExtensionForAssetType(AssetType type) const
	{
		return AssetExtensions::GetDefaultExtensionForAssetType(type);
	}

	AssetType EditorAssetManager::GetAssetTypeFromPath(const std::filesystem::path& path) const
	{
		return AssetExtensions::GetAssetTypeFromPath(path);
	}

	std::filesystem::path EditorAssetManager::GetFileSystemPath(AssetHandle handle) const
	{
		AssetMetadata metadata = GetMetadata(handle);
		return metadata.IsValid() ? GetFileSystemPath(metadata) : std::filesystem::path();
	}

	std::filesystem::path EditorAssetManager::GetFileSystemPath(const AssetMetadata& metadata) const
	{
		if (metadata.FilePath.is_absolute())
			return metadata.FilePath;

		return Project::GetActiveAssetDirectory() / metadata.FilePath;
	}

	std::string EditorAssetManager::GetFileSystemPathString(const AssetMetadata& metadata) const
	{
		return GetFileSystemPath(metadata).string();
	}

	std::filesystem::path EditorAssetManager::GetRelativePath(const std::filesystem::path& filepath) const
	{
		if (filepath.empty())
			return {};

		std::filesystem::path normalizedPath = filepath.lexically_normal();
		std::filesystem::path assetDirectory = Project::GetActiveAssetDirectory().lexically_normal();

		std::string pathString = normalizedPath.generic_string();
		std::string assetDirectoryString = assetDirectory.generic_string();
		if (!assetDirectoryString.empty() && pathString.rfind(assetDirectoryString, 0) == 0)
			return std::filesystem::relative(normalizedPath, assetDirectory).lexically_normal();

		return normalizedPath;
	}

	std::filesystem::path EditorAssetManager::GetFilePath(AssetHandle handle) const
	{
		return GetMetadata(handle).FilePath;
	}

	bool EditorAssetManager::FileExists(AssetMetadata& metadata) const
	{
		if (!metadata.IsValid())
			return false;

		bool exists = FileSystem::Exists(GetFileSystemPath(metadata));
		if (!exists)
		{
			metadata.Status = AssetStatus::Missing;
			metadata.IsDataLoaded = false;
		}

		return exists;
	}

	void EditorAssetManager::LoadAssetAsync(AssetHandle handle)
	{
		if (!m_AssetThread)
			return;

		AssetMetadata metadata = GetMetadata(handle);
		if (!metadata.IsValid() || metadata.IsDataLoaded)
			return;

		m_AssetThread->QueueAssetLoad(metadata);
	}

	void EditorAssetManager::SyncLoadedAssets()
	{
		SyncWithAssetThread();
	}

	void EditorAssetManager::SerializeAssetRegistry()
	{
		WriteRegistryToFile();
	}

	bool EditorAssetManager::DeserializeAssetRegistry()
	{
		LoadAssetRegistry();
		return true;
	}

	Ref<Asset> EditorAssetManager::GetAssetIncludingInvalid(AssetHandle assetHandle)
	{
		if (auto memoryAsset = GetMemoryAsset(assetHandle))
			return memoryAsset;

		// A load on the simulation thread creates GPU resources and updates materials: let submission finish
		// first. Before the lock, which submission takes.
		if (SimulationThread::IsCurrent() && !IsAssetLoaded(assetHandle))
			SimulationThread::WaitForSubmission();
		const auto assetLock = SimulationThread::LockAssets();

		// Already loaded (the per-frame case): answer from the registry entry in place, without
		// copying its metadata.
		{
			std::shared_lock lock(m_AssetRegistryMutex);
			const auto it = m_AssetRegistry.find(assetHandle);
			if (it == m_AssetRegistry.end() || !it->second.IsValid())
				return nullptr;

			if (it->second.IsDataLoaded)
			{
				if (const auto loaded = m_LoadedAssets.find(assetHandle); loaded != m_LoadedAssets.end())
					return loaded->second;
			}
		}

		AssetMetadata metadata = GetMetadata(assetHandle);
		if (!metadata.IsValid())
			return nullptr;

		if (metadata.IsDataLoaded && m_LoadedAssets.contains(assetHandle))
			return m_LoadedAssets.at(assetHandle);

		Ref<Asset> asset;
		if (!LoadAssetData(metadata, asset))
			return nullptr;

		return asset;
	}

	bool EditorAssetManager::LoadAssetData(const AssetMetadata& metadata, Ref<Asset>& asset)
	{
		AssetMetadata mutableMetadata = metadata;
		if (!FileExists(mutableMetadata))
		{
			SetMetadata(mutableMetadata.Handle, mutableMetadata);
			return false;
		}

		if (!AssetImporter::TryLoadData(mutableMetadata, asset) || !asset)
		{
			mutableMetadata.Status = AssetStatus::Invalid;
			mutableMetadata.IsDataLoaded = false;
			SetMetadata(mutableMetadata.Handle, mutableMetadata);
			return false;
		}

		asset->Handle = mutableMetadata.Handle;
		asset->Flags = (uint16_t)AssetFlag::None;
		m_LoadedAssets[mutableMetadata.Handle] = asset;

		mutableMetadata.Status = AssetStatus::Ready;
		mutableMetadata.IsDataLoaded = true;
		mutableMetadata.FileLastWriteTime = FileSystem::GetLastWriteTime(GetFileSystemPath(mutableMetadata));
		SetMetadata(mutableMetadata.Handle, mutableMetadata);
		RegisterAssetDependencies(asset);
		return true;
	}

	void EditorAssetManager::LoadAssetRegistry()
	{
		LUX_PROFILE_SCOPE_NOSTACK("EditorAssetManager::LoadAssetRegistry");
		std::unique_lock lock(m_AssetRegistryMutex);
		m_AssetRegistry.Clear();
		lock.unlock();

		std::filesystem::path assetRegistryPath = Project::GetActiveAssetRegistryPath();
		if (!FileSystem::Exists(assetRegistryPath))
			return;

		Yaml::Node data;
		try
		{
			data = Yaml::LoadFile(assetRegistryPath.string());
		}
		catch (const Yaml::Exception& e)
		{
			LUX_CORE_ERROR("Failed to load asset registry '{}': {}", assetRegistryPath.string(), e.what());
			return;
		}

		Yaml::Node assetsNode = data["Assets"];
		if (!assetsNode)
			assetsNode = data["AssetRegistry"];
		if (!assetsNode)
			return;

		for (const auto& node : assetsNode)
		{
			AssetMetadata metadata;
			metadata.Handle = node["Handle"].as<uint64_t>();
			metadata.FilePath = node["FilePath"].as<std::string>();
			metadata.Type = AssetTypeFromString(node["Type"].as<std::string>());
			if (metadata.Type == AssetType::MeshSource)
				metadata.GenerateLightmapUVs = node["GenerateLightmapUVs"].as<bool>(false);
			if (metadata.Type == AssetType::Texture)
			{
				const uint32_t value = node["TextureResidency"].as<uint32_t>(0);
				if (value <= static_cast<uint32_t>(TextureResidency::VirtualPages))
					metadata.Residency = static_cast<TextureResidency>(value);

				TextureImportOptions& options = metadata.TextureImport;
				if (const uint32_t compression = node["TextureCompression"].as<uint32_t>(0); compression <= static_cast<uint32_t>(TextureImportCompression::BC5))
					options.Compression = static_cast<TextureImportCompression>(compression);
				if (const uint32_t colorSpace = node["TextureColorSpace"].as<uint32_t>(0); colorSpace <= static_cast<uint32_t>(TextureImportColorSpace::Linear))
					options.ColorSpace = static_cast<TextureImportColorSpace>(colorSpace);
				options.PointFilter = node["TexturePointFilter"].as<bool>(false);
				options.MaxSize = node["TextureMaxSize"].as<uint32_t>(0);
			}
			if (metadata.Type == AssetType::MeshSource)
			{
				const float scale = node["MeshScale"].as<float>(1.0f);
				metadata.MeshImport.Scale = std::isfinite(scale) && scale > 0.0f ? scale : 1.0f;
				metadata.MeshImport.ZUp = node["MeshZUp"].as<bool>(false);
			}
			if (metadata.Type == AssetType::AudioProject || metadata.Type == AssetType::AudioBank)
			{
				// FMOD Studio files are no longer assets; the next registry save drops the entry.
				LUX_CORE_INFO_TAG("Audio", "Skipping the FMOD registry entry for '{}'", metadata.FilePath.generic_string());
				continue;
			}
			metadata.IsDataLoaded = false;
			SetMetadata(metadata.Handle, metadata);
		}
	}

	namespace {

		// True when the directory is the root of an FMOD Studio project left in an older project, i.e.
		// it directly contains a .fspro. Mirrors the rule ContentBrowserPanel::ProcessDirectory applies.
		bool IsFMODStudioProjectDirectory(const std::filesystem::path& directoryPath)
		{
			std::error_code ec;
			for (const auto& entry : std::filesystem::directory_iterator(directoryPath, ec))
			{
				if (ec)
					break;

				if (entry.is_regular_file(ec) && entry.path().extension() == ".fspro")
					return true;
			}

			return false;
		}

	}

	void EditorAssetManager::ProcessDirectory(const std::filesystem::path& directoryPath)
	{
		if (!FileSystem::Exists(directoryPath) || !FileSystem::IsDirectory(directoryPath))
			return;

		for (auto it = std::filesystem::recursive_directory_iterator(directoryPath);
			it != std::filesystem::recursive_directory_iterator(); ++it)
		{
			if (it->is_directory())
			{
				// An FMOD Studio project left in an older project is tooling internals, not engine
				// content: importing its files would fill the registry with assets nothing plays.
				if (IsFMODStudioProjectDirectory(it->path()))
					it.disable_recursion_pending();

				// Tool state (.cache, .user, .git) is never content.
				const std::string name = it->path().filename().string();
				if (!name.empty() && name.front() == '.')
					it.disable_recursion_pending();

				continue;
			}

			if (!it->is_regular_file())
				continue;

			ImportAsset(it->path());
		}
	}

	void EditorAssetManager::ReloadAssets()
	{
		LUX_PROFILE_SCOPE_NOSTACK("EditorAssetManager::ReloadAssets");
		std::filesystem::path assetDirectory = Project::GetActiveAssetDirectory();
		if (!FileSystem::Exists(assetDirectory))
			return;

		ProcessDirectory(assetDirectory);
		WriteRegistryToFile();
	}

	bool EditorAssetManager::WriteRegistryToFile()
	{
		LUX_PROFILE_SCOPE_NOSTACK("EditorAssetManager::WriteRegistryToFile");
		std::scoped_lock writeLock(m_AssetRegistryWriteMutex);
		if (!Project::GetActive())
			return false;

		std::filesystem::path assetRegistryPath = Project::GetActiveAssetRegistryPath();
		if (assetRegistryPath.empty())
			return false;

		std::filesystem::create_directories(assetRegistryPath.parent_path());

		// Asset identities and source import settings persist. Status and FileLastWriteTime describe this
		// session: every entry loads as not loaded, and ProcessDirectory re-reads each file's
		// timestamp at startup, so writing them out would only churn the tracked registry.
		struct AssetRegistryEntry
		{
			std::string FilePath;
			AssetType Type = AssetType::None;
			bool GenerateLightmapUVs = false;
			TextureResidency Residency = TextureResidency::Resident;
			TextureImportOptions TextureImport;
			MeshImportOptions MeshImport;
		};

		std::map<uint64_t, AssetRegistryEntry> sortedEntries;
		{
			std::shared_lock lock(m_AssetRegistryMutex);
			for (const auto& [handle, metadata] : m_AssetRegistry)
				sortedEntries[static_cast<uint64_t>(handle)] = { metadata.FilePath.generic_string(), metadata.Type, metadata.GenerateLightmapUVs, metadata.Residency, metadata.TextureImport, metadata.MeshImport };
		}

		Yaml::Writer out;
		out << Yaml::BeginMap;
		out << Yaml::Key << "Assets" << Yaml::Value << Yaml::BeginSeq;
		for (const auto& [handle, entry] : sortedEntries)
		{
			out << Yaml::BeginMap;
			out << Yaml::Key << "Handle" << Yaml::Value << handle;
			out << Yaml::Key << "FilePath" << Yaml::Value << entry.FilePath;
			out << Yaml::Key << "Type" << Yaml::Value << std::string(AssetTypeToString(entry.Type));
			if (entry.Type == AssetType::MeshSource && entry.GenerateLightmapUVs)
				out << Yaml::Key << "GenerateLightmapUVs" << Yaml::Value << true;
			if (entry.Type == AssetType::Texture && entry.Residency != TextureResidency::Resident)
				out << Yaml::Key << "TextureResidency" << Yaml::Value << static_cast<uint32_t>(entry.Residency);
			if (entry.Type == AssetType::Texture)
			{
				const TextureImportOptions& options = entry.TextureImport;
				if (options.Compression != TextureImportCompression::Auto)
					out << Yaml::Key << "TextureCompression" << Yaml::Value << static_cast<uint32_t>(options.Compression);
				if (options.ColorSpace != TextureImportColorSpace::Auto)
					out << Yaml::Key << "TextureColorSpace" << Yaml::Value << static_cast<uint32_t>(options.ColorSpace);
				if (options.PointFilter)
					out << Yaml::Key << "TexturePointFilter" << Yaml::Value << true;
				if (options.MaxSize)
					out << Yaml::Key << "TextureMaxSize" << Yaml::Value << options.MaxSize;
			}
			if (entry.Type == AssetType::MeshSource && entry.MeshImport.Scale != 1.0f)
				out << Yaml::Key << "MeshScale" << Yaml::Value << entry.MeshImport.Scale;
			if (entry.Type == AssetType::MeshSource && entry.MeshImport.ZUp)
				out << Yaml::Key << "MeshZUp" << Yaml::Value << true;
			out << Yaml::EndMap;
		}
		out << Yaml::EndSeq;
		out << Yaml::EndMap;

		// Leave an unchanged registry untouched, so a launch that imports nothing writes nothing.
		if (std::ifstream existing(assetRegistryPath); existing.is_open())
		{
			std::stringstream existingContent;
			existingContent << existing.rdbuf();
			if (existingContent.str() == out.c_str())
				return true;
		}

		if (!FileSystem::WriteFileAtomically(assetRegistryPath, out.c_str()))
		{
			LUX_CORE_ERROR("Failed to write asset registry '{}'", assetRegistryPath.string());
			return false;
		}
		return true;
	}

	void EditorAssetManager::RegisterAssetDependencies(const Ref<Asset>& asset)
	{
		if (!asset)
			return;

		// Ref::As is an unchecked cast. Only inspect the layouts owned here; other
		// serializers (including Sounds and banks) register their own dependencies.
		const AssetType type = asset->GetAssetType();
		if (type != AssetType::Material && type != AssetType::MeshSource && type != AssetType::Mesh &&
			type != AssetType::StaticMesh)
			return;

		DeregisterDependencies(asset->Handle);

		if (type == AssetType::Material)
		{
			const auto materialAsset = asset.As<MaterialAsset>();
			if (materialAsset->GetAlbedoMapHandle())
				RegisterDependency(materialAsset->GetAlbedoMapHandle(), materialAsset->Handle);
			if (materialAsset->GetNormalMapHandle())
				RegisterDependency(materialAsset->GetNormalMapHandle(), materialAsset->Handle);
			if (materialAsset->GetMetalnessMapHandle())
				RegisterDependency(materialAsset->GetMetalnessMapHandle(), materialAsset->Handle);
			if (materialAsset->GetRoughnessMapHandle())
				RegisterDependency(materialAsset->GetRoughnessMapHandle(), materialAsset->Handle);
			if (materialAsset->GetParent())
				RegisterDependency(materialAsset->GetParent(), materialAsset->Handle);
			return;
		}

		if (type == AssetType::MeshSource)
		{
			const auto meshSource = asset.As<MeshSource>();
			RegisterMeshSourceMaterialDependencies(*this, meshSource);
			return;
		}

		if (type == AssetType::Mesh)
		{
			const auto mesh = asset.As<Mesh>();
			if (mesh->GetMeshSource())
				RegisterDependency(mesh->GetMeshSource(), mesh->Handle);
			RegisterMaterialTableDependencies(*this, mesh);
			return;
		}

		if (type == AssetType::StaticMesh)
		{
			const auto staticMesh = asset.As<StaticMesh>();
			if (staticMesh->GetMeshSource())
				RegisterDependency(staticMesh->GetMeshSource(), staticMesh->Handle);
			RegisterMaterialTableDependencies(*this, staticMesh);
		}
	}

	void EditorAssetManager::UpdateDependents(AssetHandle handle)
	{
		std::unordered_set<AssetHandle> dependents;
		{
			std::shared_lock lock(m_AssetDependenciesMutex);
			auto it = m_AssetDependents.find(handle);
			if (it != m_AssetDependents.end())
				dependents = it->second;
		}

		for (AssetHandle dependentHandle : dependents)
		{
			if (!IsAssetLoaded(dependentHandle))
				continue;

			Ref<Asset> dependentAsset = IsMemoryAsset(dependentHandle) ? GetMemoryAsset(dependentHandle) : m_LoadedAssets.at(dependentHandle);
			if (dependentAsset)
				dependentAsset->OnDependencyUpdated(handle);
		}
	}
}

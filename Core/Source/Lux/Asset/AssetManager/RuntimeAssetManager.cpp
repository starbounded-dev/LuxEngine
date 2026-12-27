// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "Lux/Asset/AssetManager/RuntimeAssetManager.h"
#include "Lux/Core/SimulationThread.h"
#include "Lux/Asset/AssetManager.h"
#include "Lux/Renderer/Renderer.h"

namespace Lux
{
	RuntimeAssetManager::RuntimeAssetManager() = default;

	RuntimeAssetManager::~RuntimeAssetManager()
	{
		Shutdown();
	}

	void RuntimeAssetManager::Shutdown()
	{
		m_AssetSystem.StopAndWait();
		m_PendingAssets.clear();
		m_FailedAssets.clear();
		m_LoadedAssets.clear();
		m_MemoryAssets.clear();
		m_AssetPack = nullptr;
		m_ActiveScene = 0;
	}

	AssetType RuntimeAssetManager::GetAssetType(AssetHandle assetHandle)
	{
		if (auto memoryAsset = GetMemoryAsset(assetHandle))
			return memoryAsset->GetAssetType();

		if (!m_AssetPack)
			return AssetType::None;

		return m_AssetPack->GetAssetType(m_ActiveScene, assetHandle);
	}

	Ref<Asset> RuntimeAssetManager::GetAsset(AssetHandle assetHandle)
	{
		SyncWithAssetThread();

		if (auto memoryAsset = GetMemoryAsset(assetHandle))
			return memoryAsset;

		// As in EditorAssetManager: a load on the simulation thread waits for submission, before the lock.
		if (SimulationThread::IsCurrent() && !IsAssetLoaded(assetHandle))
			SimulationThread::WaitForSubmission();
		const auto assetLock = SimulationThread::LockAssets();

		if (!m_AssetPack || !IsAssetHandleValid(assetHandle))
			return nullptr;

		if (IsAssetLoaded(assetHandle))
		{
			m_LastUsed[assetHandle] = std::chrono::steady_clock::now();
			return m_LoadedAssets.at(assetHandle);
		}

		if (m_Evicted.erase(assetHandle))
			LUX_CORE_INFO_TAG("Streaming", "Reloading asset {}", (uint64_t)assetHandle);

		Ref<Asset> asset = m_AssetSystem.GetAsset(m_ActiveScene, assetHandle);
		if (asset)
		{
			m_LoadedAssets[assetHandle] = asset;
			m_LastUsed[assetHandle] = std::chrono::steady_clock::now();
			m_FailedAssets.erase(assetHandle);
			UpdateDependents(assetHandle);
		}

		return asset;
	}

	AsyncAssetResult<Asset> RuntimeAssetManager::GetAssetAsync(AssetHandle assetHandle)
	{
		SimulationThread::WaitForSubmission();
		const auto assetLock = SimulationThread::LockAssets();
		SyncWithAssetThread();

		if (auto memoryAsset = GetMemoryAsset(assetHandle))
			return { memoryAsset, true };

		if (!m_AssetPack || !IsAssetHandleValid(assetHandle))
			return {};

		if (IsAssetLoaded(assetHandle))
		{
			m_LastUsed[assetHandle] = std::chrono::steady_clock::now();
			return { m_LoadedAssets.at(assetHandle), true };
		}

		if (!m_PendingAssets.contains(assetHandle) && !m_FailedAssets.contains(assetHandle))
		{
			m_PendingAssets.insert(assetHandle);
			m_AssetSystem.QueueAssetLoad({ m_ActiveScene, assetHandle });
		}

		return { AssetManager::GetPlaceholderAsset(m_AssetPack->GetAssetType(m_ActiveScene, assetHandle)), false };
	}

	void RuntimeAssetManager::AddMemoryOnlyAsset(Ref<Asset> asset)
	{
		if (!asset)
			return;

		std::scoped_lock lock(m_MemoryAssetsMutex);
		m_MemoryAssets[asset->Handle] = asset;
	}

	bool RuntimeAssetManager::ReloadData(AssetHandle assetHandle)
	{
		LUX_PROFILE_SCOPE_NOSTACK("RuntimeAssetManager::ReloadData");
		if (!m_AssetPack || !IsAssetHandleValid(assetHandle))
			return false;

		Ref<Asset> asset = m_AssetPack->LoadAsset(m_ActiveScene, assetHandle);
		if (asset)
		{
			m_LoadedAssets[assetHandle] = asset;
			m_FailedAssets.erase(assetHandle);
			MarkDataChanged();
			UpdateDependents(assetHandle);
		}

		return asset != nullptr;
	}

	void RuntimeAssetManager::ReloadDataAsync(AssetHandle assetHandle)
	{
		if (!m_AssetPack || !IsAssetHandleValid(assetHandle))
			return;

		m_FailedAssets.erase(assetHandle);

		if (!m_PendingAssets.contains(assetHandle))
		{
			m_PendingAssets.insert(assetHandle);
			m_AssetSystem.QueueAssetLoad({ m_ActiveScene, assetHandle });
		}
	}

	bool RuntimeAssetManager::EnsureCurrent(AssetHandle assetHandle)
	{
		return IsAssetValid(assetHandle);
	}

	bool RuntimeAssetManager::EnsureAllLoadedCurrent()
	{
		if (!m_AssetPack)
			return false;

		bool allCurrent = true;
		for (const auto& [handle, asset] : m_LoadedAssets)
			allCurrent &= EnsureCurrent(handle);
		return allCurrent;
	}

	bool RuntimeAssetManager::IsAssetHandleValid(AssetHandle assetHandle)
	{
		if (assetHandle == 0)
			return false;

		return GetMemoryAsset(assetHandle) || (m_AssetPack && m_AssetPack->IsAssetHandleValid(assetHandle));
	}

	Ref<Asset> RuntimeAssetManager::GetMemoryAsset(AssetHandle handle)
	{
		std::shared_lock lock(m_MemoryAssetsMutex);
		auto it = m_MemoryAssets.find(handle);
		return it != m_MemoryAssets.end() ? it->second : nullptr;
	}

	bool RuntimeAssetManager::IsAssetLoaded(AssetHandle handle)
	{
		const auto assetLock = SimulationThread::LockAssets();
		return m_LoadedAssets.contains(handle);
	}

	bool RuntimeAssetManager::IsAssetValid(AssetHandle handle)
	{
		return GetAsset(handle) != nullptr;
	}

	bool RuntimeAssetManager::IsAssetMissing(AssetHandle handle)
	{
		return !IsAssetValid(handle);
	}

	bool RuntimeAssetManager::IsMemoryAsset(AssetHandle handle)
	{
		std::shared_lock lock(m_MemoryAssetsMutex);
		return m_MemoryAssets.contains(handle);
	}

	bool RuntimeAssetManager::IsPhysicalAsset(AssetHandle handle)
	{
		return !IsMemoryAsset(handle);
	}

	void RuntimeAssetManager::RemoveAsset(AssetHandle handle)
	{
		{
			std::scoped_lock lock(m_MemoryAssetsMutex);
			m_MemoryAssets.erase(handle);
		}

		m_LoadedAssets.erase(handle);
		m_PendingAssets.erase(handle);
		m_FailedAssets.erase(handle);
		DeregisterDependencies(handle);
	}

	void RuntimeAssetManager::RegisterDependency(AssetHandle dependency, AssetHandle handle)
	{
		std::scoped_lock lock(m_AssetDependenciesMutex);
		m_AssetDependencies[handle].insert(dependency);
		m_AssetDependents[dependency].insert(handle);
	}

	void RuntimeAssetManager::DeregisterDependency(AssetHandle dependency, AssetHandle handle)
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

	void RuntimeAssetManager::DeregisterDependencies(AssetHandle handle)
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

	std::unordered_set<AssetHandle> RuntimeAssetManager::GetDependencies(AssetHandle handle)
	{
		std::shared_lock lock(m_AssetDependenciesMutex);
		auto it = m_AssetDependencies.find(handle);
		return it != m_AssetDependencies.end() ? it->second : std::unordered_set<AssetHandle>{};
	}

	void RuntimeAssetManager::SyncWithAssetThread()
	{
		LUX_PROFILE_SCOPE_NOSTACK("RuntimeAssetManager::SyncWithAssetThread");
		// Nothing is committed while the game update and render submission overlap; the next sync does it.
		if (SimulationThread::IsForked())
			return;

		std::vector<Ref<Asset>> freshAssets;
		std::vector<AssetHandle> failedHandles;
		if (!m_AssetSystem.RetrieveReadyAssets(freshAssets, failedHandles))
			return;

		// The worker queued these assets' GPU work before handing them over; it must reach the
		// render queue ahead of the first draw that uses them.
		if (Application::IsMainThread())
			Renderer::ExecuteBackgroundThreadSubmits();

		for (const auto& asset : freshAssets)
		{
			m_LoadedAssets[asset->Handle] = asset;
			m_LastUsed[asset->Handle] = std::chrono::steady_clock::now();
			m_PendingAssets.erase(asset->Handle);
		}

		// A failed load is final: it keeps its placeholder and is not queued again every frame.
		for (AssetHandle handle : failedHandles)
		{
			m_PendingAssets.erase(handle);
			m_FailedAssets.insert(handle);
		}

		m_AssetSystem.UpdateLoadedAssetList(m_LoadedAssets);

		for (const auto& asset : freshAssets)
			UpdateDependents(asset->Handle);
	}

	void RuntimeAssetManager::EvictUnused(uint64_t budgetBytes)
	{
		const auto now = std::chrono::steady_clock::now();
		if (!budgetBytes || !m_AssetPack || now < m_NextEviction || SimulationThread::IsForked())
			return;
		m_NextEviction = now + std::chrono::seconds(1);
		const auto assetLock = SimulationThread::LockAssets();

		struct Candidate { std::chrono::steady_clock::time_point LastUsed; AssetHandle Handle; uint64_t Size; };
		std::vector<Candidate> candidates;
		uint64_t total = 0;
		for (const auto& [handle, asset] : m_LoadedAssets)
		{
			// Only heavy assets a game does not change: unloading a material or prefab would lose its edits.
			const AssetType type = asset->GetAssetType();
			if (type != AssetType::MeshSource && type != AssetType::Mesh && type != AssetType::StaticMesh && type != AssetType::Texture)
				continue;
			// shortcut: the size in the pack stands for the size in memory; measure per type if budgets prove far off.
			const uint64_t size = m_AssetPack->GetPackedSize(m_ActiveScene, handle);
			total += size;
			candidates.push_back({ m_LastUsed[handle], handle, size });
		}
		if (total <= budgetBytes)
			return;

		std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) { return a.LastUsed < b.LastUsed; });
		// The asset thread keeps a copy of the loaded list; refreshed here so it can be subtracted exactly.
		m_AssetSystem.UpdateLoadedAssetList(m_LoadedAssets);
		std::vector<AssetHandle> evicted;
		for (const Candidate& candidate : candidates)
		{
			if (total <= budgetBytes || now - candidate.LastUsed < std::chrono::seconds(5))
				break;
			// Two references: this list and the asset thread's copy. More means something is using it.
			if (m_LoadedAssets.at(candidate.Handle)->GetRefCount() > 2)
				continue;
			evicted.push_back(candidate.Handle);
			total -= candidate.Size;
		}
		if (evicted.empty())
			return;

		for (AssetHandle handle : evicted)
		{
			m_LoadedAssets.erase(handle);
			m_LastUsed.erase(handle);
			m_Evicted.insert(handle);
		}
		m_AssetSystem.UpdateLoadedAssetList(m_LoadedAssets); // drops the last reference
		LUX_CORE_INFO_TAG("Streaming", "Unloaded {} unused assets; {} KB of streamable assets stay loaded", evicted.size(), total / 1024);
	}

	std::unordered_set<AssetHandle> RuntimeAssetManager::GetAllAssetsWithType(AssetType type)
	{
		std::unordered_set<AssetHandle> result;
		if (!m_AssetPack)
			return result;

		for (const auto& [sceneHandle, sceneInfo] : m_AssetPack->m_File.Index.Scenes)
		{
			if (sceneHandle == m_ActiveScene)
			{
				for (const auto& [assetHandle, assetInfo] : sceneInfo.Assets)
				{
					if ((AssetType)assetInfo.Type == type)
						result.insert(assetHandle);
				}
			}
		}

		return result;
	}

	Ref<Scene> RuntimeAssetManager::LoadScene(AssetHandle handle)
	{
		LUX_PROFILE_SCOPE_NOSTACK("RuntimeAssetManager::LoadScene");
		if (!m_AssetPack)
			return nullptr;

		Ref<Scene> scene = m_AssetPack->LoadScene(handle);
		if (scene)
			m_ActiveScene = handle;

		return scene;
	}

	void RuntimeAssetManager::SetAssetPack(Ref<AssetPack> assetPack)
	{
		m_AssetPack = assetPack;
		m_AssetSystem.SetAssetPack(assetPack);
	}

	void RuntimeAssetManager::UpdateDependents(AssetHandle handle)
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

// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "Lux/Asset/AssetSystem/RuntimeAssetSystem.h"

namespace Lux
{
	RuntimeAssetSystem::RuntimeAssetSystem()
		: m_Thread("Asset Thread")
	{
		m_Thread.Dispatch([this]() { AssetThreadFunc(); });
	}

	RuntimeAssetSystem::~RuntimeAssetSystem()
	{
		StopAndWait();
	}

	void RuntimeAssetSystem::Stop()
	{
		m_Running = false;
		m_AssetLoadingQueueCV.notify_one();
	}

	void RuntimeAssetSystem::StopAndWait()
	{
		Stop();
		m_Thread.Join();
	}

	void RuntimeAssetSystem::AssetThreadFunc()
	{
		LUX_PROFILE_THREAD("Runtime Asset Worker");
		while (m_Running)
		{
			bool queueEmptyOrStop = false;
			while (!queueEmptyOrStop)
			{
				RuntimeAssetLoadRequest request;
				{
					std::scoped_lock<std::mutex> lock(m_AssetLoadingQueueMutex);
					if (m_AssetLoadingQueue.empty() || !m_Running)
					{
						queueEmptyOrStop = true;
					}
					else
					{
						request = m_AssetLoadingQueue.front();
						m_AssetLoadingQueue.pop();
					}
				}

				if (request.Handle != 0 && request.SceneHandle != 0 && !TryLoadData(request))
				{
					// Reported back so the manager stops waiting for it.
					std::scoped_lock<std::mutex> lock(m_LoadedAssetsMutex);
					m_FailedAssets.push_back(request.Handle);
				}
			}

			std::unique_lock<std::mutex> lock(m_AssetLoadingQueueMutex);
			if (m_AssetLoadingQueue.empty() && m_Running)
			{
				LUX_PROFILE_SCOPE_NOSTACK("RuntimeAssets::WaitForRequest");
				m_AssetLoadingQueueCV.wait(lock, [this]
				{
					return !m_Running || !m_AssetLoadingQueue.empty();
				});
			}
		}
	}

	Ref<Asset> RuntimeAssetSystem::TryLoadData(const RuntimeAssetLoadRequest& request)
	{
		LUX_PROFILE_SCOPE_NOSTACK("RuntimeAssets::LoadRequest");
		if (!m_AssetPack)
			return nullptr;

		Ref<Asset> asset = m_AssetPack->LoadAsset(request.SceneHandle, request.Handle);
		if (asset)
		{
			std::scoped_lock<std::mutex> lock(m_LoadedAssetsMutex);
			m_LoadedAssets.emplace_back(asset);
		}
		else
		{
			LUX_CORE_ERROR_TAG("AssetManager", "RuntimeAssetSystem: failed to load asset {}", (uint64_t)request.Handle);
		}

		return asset;
	}

	void RuntimeAssetSystem::QueueAssetLoad(const RuntimeAssetLoadRequest& request)
	{
		{
			std::scoped_lock<std::mutex> lock(m_AssetLoadingQueueMutex);
			m_AssetLoadingQueue.push(request);
		}
		m_AssetLoadingQueueCV.notify_one();
	}

	Ref<Asset> RuntimeAssetSystem::GetAsset(AssetHandle sceneHandle, AssetHandle assetHandle)
	{
		{
			std::scoped_lock<std::mutex> lock(m_AMLoadedAssetsMutex);
			if (auto it = m_AMLoadedAssets.find(assetHandle); it != m_AMLoadedAssets.end())
				return it->second;
		}

		return TryLoadData({ sceneHandle, assetHandle });
	}

	bool RuntimeAssetSystem::RetrieveReadyAssets(std::vector<Ref<Asset>>& outAssetList, std::vector<AssetHandle>& outFailedHandles)
	{
		std::scoped_lock<std::mutex> lock(m_LoadedAssetsMutex);
		if (m_LoadedAssets.empty() && m_FailedAssets.empty())
			return false;

		outAssetList = std::move(m_LoadedAssets);
		outFailedHandles = std::move(m_FailedAssets);
		m_LoadedAssets.clear();
		m_FailedAssets.clear();
		return true;
	}

	void RuntimeAssetSystem::UpdateLoadedAssetList(const AssetMap& loadedAssets)
	{
		std::scoped_lock<std::mutex> lock(m_AMLoadedAssetsMutex);
		m_AMLoadedAssets = loadedAssets;
	}
}

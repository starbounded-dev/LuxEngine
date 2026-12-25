// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "AssetManagerBase.h"

#include "Lux/Asset/AssetExtensions.h"
#include "Lux/Asset/AssetMetadata.h"
#include "Lux/Asset/AssetRegistry.h"
#include "Lux/Asset/AssetSystem/EditorAssetSystem.h"

#include <atomic>
#include <chrono>
#include <deque>
#include <mutex>
#include <shared_mutex>

namespace Lux
{
	class Texture2D;

	class EditorAssetManager : public AssetManagerBase
	{
	public:
		EditorAssetManager();
		virtual ~EditorAssetManager();

		virtual void Shutdown() override;

		virtual AssetType GetAssetType(AssetHandle assetHandle) override;
		virtual Ref<Asset> GetAsset(AssetHandle assetHandle) override;
		virtual AsyncAssetResult<Asset> GetAssetAsync(AssetHandle assetHandle) override;

		virtual void AddMemoryOnlyAsset(Ref<Asset> asset) override;

		virtual bool ReloadData(AssetHandle assetHandle) override;
		virtual void ReloadDataAsync(AssetHandle assetHandle) override;
		virtual bool EnsureCurrent(AssetHandle assetHandle) override;
		virtual bool EnsureAllLoadedCurrent() override;
		virtual bool IsAssetHandleValid(AssetHandle assetHandle) override;
		virtual Ref<Asset> GetMemoryAsset(AssetHandle handle) override;
		virtual bool IsAssetLoaded(AssetHandle handle) override;
		virtual bool IsAssetValid(AssetHandle handle) override;
		virtual bool IsAssetMissing(AssetHandle handle) override;
		virtual bool IsMemoryAsset(AssetHandle handle) override;
		virtual bool IsPhysicalAsset(AssetHandle handle) override;
		virtual void RemoveAsset(AssetHandle handle) override;

		virtual void RegisterDependency(AssetHandle dependency, AssetHandle handle) override;
		virtual void DeregisterDependency(AssetHandle dependency, AssetHandle handle) override;
		virtual void DeregisterDependencies(AssetHandle handle) override;
		virtual std::unordered_set<AssetHandle> GetDependencies(AssetHandle handle) override;

		virtual void SyncWithAssetThread() override;

		virtual std::unordered_set<AssetHandle> GetAllAssetsWithType(AssetType type) override;
		virtual const AssetMap& GetLoadedAssets() override { return m_LoadedAssets; }

		const AssetRegistry& GetAssetRegistry() const { return m_AssetRegistry; }

		AssetMetadata GetMetadata(AssetHandle handle) const;
		void SetMetadata(AssetHandle handle, const AssetMetadata& metadata);
		// Persists the mesh import option and schedules a reload. Main thread only.
		bool SetGenerateLightmapUVs(AssetHandle handle, bool enabled);
		bool SetTextureResidency(AssetHandle handle, TextureResidency residency);
		bool SetImportOptions(AssetHandle handle, const TextureImportOptions& options);
		bool SetImportOptions(AssetHandle handle, const MeshImportOptions& options);
		// Reloads textures, environment maps and mesh sources whose file changed on disk. Call each frame from the
		// main thread; it looks at the files once a second.
		void PollSourceFiles();

		AssetHandle ImportAsset(const std::filesystem::path& filepath);
		AssetHandle ImportScriptAsset(const std::filesystem::path& filepath, uint64_t uuid);

		AssetHandle GetAssetHandleFromFilePath(const std::filesystem::path& filepath) const;
		// Exact lookup by the key AssetRegistry::PathKey builds (a normalized generic path): O(1), no path parsing.
		AssetHandle GetAssetHandleFromPathKey(const std::string& key) const;
		// Every registered path whose filename equals `filename`, sorted. Read-only.
		void FindPathsByFilename(const std::string& filename, std::vector<std::string>& outPaths) const;
		// Handle for an asset-directory-relative path, importing the file first if it exists on disk
		// but is not registered yet. Returns 0 when the file does not exist. Main thread only.
		AssetHandle GetOrImportAsset(const std::filesystem::path& assetRelativePath);

		AssetType GetAssetTypeFromExtension(const std::string& extension) const;
		std::string GetDefaultExtensionForAssetType(AssetType type) const;
		AssetType GetAssetTypeFromPath(const std::filesystem::path& path) const;

		std::filesystem::path GetFileSystemPath(AssetHandle handle) const;
		std::filesystem::path GetFileSystemPath(const AssetMetadata& metadata) const;
		std::string GetFileSystemPathString(const AssetMetadata& metadata) const;
		std::filesystem::path GetRelativePath(const std::filesystem::path& filepath) const;
		std::filesystem::path GetFilePath(AssetHandle handle) const;

		bool FileExists(AssetMetadata& metadata) const;

		void LoadAssetAsync(AssetHandle handle);
		// Async loads not yet committed to the registry. Zero means streaming is idle.
		// Includes the decoded textures still waiting for their GPU image (see SyncWithAssetThread).
		// The texture behind a handle without stalling the frame. In the editor, on the main thread, a resident texture that is
		// not loaded yet is requested from the asset thread: null comes back with `pending` set and the caller keeps a placeholder
		// (the white texture) until a later frame finds it ready. Everything else (the runtime, other threads, streamed
		// textures, a failed load) is the synchronous load it always was.
		static Ref<Texture2D> FetchTexture(AssetHandle handle, bool& pending);

		uint32_t GetPendingAsyncLoadCount() const { return (m_AssetThread ? m_AssetThread->GetPendingLoadCount() : 0) + m_DeferredRealizeCount.load(std::memory_order_relaxed); }
		void SyncLoadedAssets();
		void SerializeAssetRegistry();
		bool DeserializeAssetRegistry();

	private:
		Ref<Asset> GetAssetIncludingInvalid(AssetHandle assetHandle);
		bool LoadAssetData(const AssetMetadata& metadata, Ref<Asset>& asset);
		void LoadAssetRegistry();
		void ProcessDirectory(const std::filesystem::path& directoryPath);
		void ReloadAssets();
		bool WriteRegistryToFile();
		void RegisterAssetDependencies(const Ref<Asset>& asset);
		void UpdateDependents(AssetHandle handle);

	private:
		AssetMap m_LoadedAssets;
		std::unordered_map<AssetHandle, Ref<Asset>> m_MemoryAssets;
		mutable std::shared_mutex m_MemoryAssetsMutex;

		std::unordered_map<AssetHandle, std::unordered_set<AssetHandle>> m_AssetDependents;
		std::unordered_map<AssetHandle, std::unordered_set<AssetHandle>> m_AssetDependencies;
		mutable std::shared_mutex m_AssetDependenciesMutex;

		Ref<EditorAssetSystem> m_AssetThread;
		// Textures the asset thread decoded, waiting for the main thread to create their GPU image a few at a time.
		std::deque<EditorAssetLoadResponse> m_DeferredRealize;
		std::atomic<uint32_t> m_DeferredRealizeCount{ 0 };
		uint64_t m_RealizeFrame = ~0ull;
		uint64_t m_RealizePixelsUsed = 0;

		// PollSourceFiles: the write time each watched source was last loaded at, and one seen but not yet stable
		// (an exporter may still be writing the file).
		struct SourceFileTime
		{
			uint64_t Loaded = 0;
			uint64_t Pending = 0;
		};
		std::unordered_map<AssetHandle, SourceFileTime> m_SourceFileTimes;
		std::chrono::steady_clock::time_point m_NextSourceFilePoll{};

		AssetRegistry m_AssetRegistry;
		mutable std::shared_mutex m_AssetRegistryMutex;
		std::mutex m_AssetRegistryWriteMutex;
	};
}

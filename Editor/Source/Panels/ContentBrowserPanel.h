// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Asset/Asset.h"
#include "Lux/Asset/AssetUsage.h"
#include "Lux/Editor/EditorPanel.h"
#include "Lux/Core/Events/ApplicationEvent.h"
#include "Lux/Project/Project.h"

#include "ContentBrowser/ContentBrowserItem.h"
#include "ThumbnailCache.h"
#include "MaterialEditor/MaterialThumbnailer.h"
#include "ContentBrowser/WaveformThumbnailer.h"

#include <functional>
#include <limits>
#include <mutex>
#include <unordered_map>

namespace Lux {

	class SelectionStack
	{
	public:
		void CopyFrom(const SelectionStack& other)
		{
			m_Selections.assign(other.begin(), other.end());
		}

		void CopyFrom(const std::vector<AssetHandle>& other)
		{
			m_Selections.assign(other.begin(), other.end());
		}

		void Select(AssetHandle handle)
		{
			if (IsSelected(handle))
				return;

			m_Selections.push_back(handle);
		}

		void Deselect(AssetHandle handle)
		{
			for (auto it = m_Selections.begin(); it != m_Selections.end(); ++it)
			{
				if (*it == handle)
				{
					m_Selections.erase(it);
					return;
				}
			}
		}

		bool IsSelected(AssetHandle handle) const
		{
			for (AssetHandle selectedHandle : m_Selections)
			{
				if (selectedHandle == handle)
					return true;
			}

			return false;
		}

		void Clear()
		{
			m_Selections.clear();
		}

		size_t SelectionCount() const { return m_Selections.size(); }
		const AssetHandle* SelectionData() const { return m_Selections.data(); }

		AssetHandle operator[](size_t index) const
		{
			LUX_CORE_ASSERT(index < m_Selections.size());
			return m_Selections[index];
		}

		std::vector<AssetHandle>::iterator begin() { return m_Selections.begin(); }
		std::vector<AssetHandle>::const_iterator begin() const { return m_Selections.begin(); }
		std::vector<AssetHandle>::iterator end() { return m_Selections.end(); }
		std::vector<AssetHandle>::const_iterator end() const { return m_Selections.end(); }

	private:
		std::vector<AssetHandle> m_Selections;
	};

	struct ContentBrowserItemList
	{
		static constexpr size_t InvalidItem = std::numeric_limits<size_t>::max();

		std::vector<Ref<ContentBrowserItem>> Items;

		std::vector<Ref<ContentBrowserItem>>::iterator begin() { return Items.begin(); }
		std::vector<Ref<ContentBrowserItem>>::iterator end() { return Items.end(); }
		std::vector<Ref<ContentBrowserItem>>::const_iterator begin() const { return Items.begin(); }
		std::vector<Ref<ContentBrowserItem>>::const_iterator end() const { return Items.end(); }

		Ref<ContentBrowserItem>& operator[](size_t index) { return Items[index]; }
		const Ref<ContentBrowserItem>& operator[](size_t index) const { return Items[index]; }

		ContentBrowserItemList() = default;

		ContentBrowserItemList(const ContentBrowserItemList& other)
			: Items(other.Items)
		{
		}

		ContentBrowserItemList& operator=(const ContentBrowserItemList& other)
		{
			Items = other.Items;
			return *this;
		}

		void Clear()
		{
			std::scoped_lock<std::mutex> lock(Mutex);
			Items.clear();
		}

		void erase(AssetHandle handle)
		{
			size_t index = FindItem(handle);
			if (index == InvalidItem)
				return;

			std::scoped_lock<std::mutex> lock(Mutex);
			Items.erase(Items.begin() + static_cast<int64_t>(index));
		}

		size_t FindItem(AssetHandle handle) const
		{
			std::scoped_lock<std::mutex> lock(Mutex);
			for (size_t i = 0; i < Items.size(); i++)
			{
				if (Items[i]->GetID() == handle)
					return i;
			}

			return InvalidItem;
		}

		mutable std::mutex Mutex;
	};

	class ContentBrowserPanel : public EditorPanel
	{
	public:
		ContentBrowserPanel();

		// Golden captures: no thumbnail rendering while frames are timed or captured.
		static void SetThumbnailWorkPaused(bool paused) { s_ThumbnailWorkPaused = paused; }

		virtual void OnImGuiRender(bool& isOpen) override;
		virtual void OnEvent(Event& e) override;
		virtual void OnProjectChanged(const Ref<Project>& project) override;
		void SaveState(Yaml::Writer& out) const override;
		void LoadState(const Yaml::Node& node) override;
#ifndef LUX_DIST
		static bool RunSelfTests(const std::filesystem::path& directory, std::vector<std::string>& failures);
#endif

		ContentBrowserItemList& GetCurrentItems() { return m_CurrentItems; }
		Ref<DirectoryInfo> GetDirectory(const std::filesystem::path& filepath) const;
		Ref<ThumbnailCache> GetThumbnailCache() const { return m_ThumbnailCache; }
		// Imports one dropped file per frame behind a progress window with Cancel. Call once per frame, outside any window.
		void DrawImportProgress();
		void SetTextureLibraryDropCallback(std::function<void()> callback) { m_TextureLibraryDropCallback = std::move(callback); }
		void RevealImportedAsset(AssetHandle handle);

		void RegisterItemActivateCallbackForType(AssetType type, const std::function<void(const AssetMetadata&)>& callback)
		{
			m_ItemActivationCallbacks[type] = callback;
		}

		bool IsItemSelected(AssetHandle handle) const { return m_SelectedItems.IsSelected(handle); }
		size_t GetSelectionCount() const { return m_SelectedItems.SelectionCount(); }
		const AssetHandle* GetSelectionData() const { return m_SelectedItems.SelectionData(); }
		AssetHandle GetSelection(size_t index) const { return m_SelectedItems[index]; }
		// The audio clips a "Create Sound" on this item applies to: the selection when the item is in
		// it, else the item alone.
		std::vector<AssetHandle> GetSoundClips(AssetHandle item) const;
		AssetHandle GetSelectionAnchor() const { return m_SelectionAnchor; }

		void SelectItem(AssetHandle handle);
		void DeselectItem(AssetHandle handle);
		void ClearSelections();
		void SelectRangeTo(AssetHandle handle);
		void SetSelectionAnchor(AssetHandle handle) { m_SelectionAnchor = handle; }

		bool MoveSelectionTo(const std::filesystem::path& destination);

		bool DeleteDirectory(const Ref<DirectoryInfo>& directory);
		bool MoveDirectory(const Ref<DirectoryInfo>& directory, const std::filesystem::path& destination);
		bool RenameDirectory(const Ref<DirectoryInfo>& directory, const std::string& newName);

		bool DeleteAsset(AssetHandle handle);
		bool MoveAsset(AssetHandle handle, const std::filesystem::path& destination);
		bool RenameAsset(AssetHandle handle, const std::string& newName);

		// Set by EditorLayer so asset delete/move/rename can push reversible steps onto the editor's
		// undo stack. Delete moves the file to <project>/.trash (never a real delete), so undo can
		// restore it — see docs/Editor/Undo-Redo.md.
		using UndoPushFn = std::function<void(const std::string&, std::function<void()>, std::function<void()>)>;
		void SetUndoPush(UndoPushFn push) { m_UndoPush = std::move(push); }

		// EditorLayer keeps what it holds by path (the open scene) right after a rename or move.
		using AssetsMovedFn = std::function<void(const std::vector<AssetUsage::Move>&)>;
		void SetAssetsMovedCallback(AssetsMovedFn callback) { m_AssetsMoved = std::move(callback); }
		// The open scene as text, so its unsaved references count too.
		void SetOpenSceneText(std::function<std::string()> callback) { m_OpenSceneText = std::move(callback); }

		Ref<Texture2D> GetItemThumbnail(AssetHandle handle);
		enum class ViewMode { Grid, List };
		enum class SortMode { Name, Type, Modified };

		float GetThumbnailSize() const;
		bool GetShowAssetTypes() const { return m_ShowAssetType; }
		bool IsListView() const { return m_ViewMode == ViewMode::List; }
		bool IsFocused() const { return m_IsContentBrowserFocused; }
		void SetThumbnailSize(float size);
		void SetShowAssetTypes(bool show);

		static ContentBrowserPanel& Get()
		{
			LUX_CORE_ASSERT(s_Instance);
			return *s_Instance;
		}

		// Creates "<parent> Instance" next to `parent`: a material instance with no overrides yet.
		// Registers it, rescans, and starts renaming it. 0 when `parent` is not a loaded material.
		AssetHandle CreateMaterialInstance(AssetHandle parent);

	private:
		AssetHandle ProcessDirectory(const std::filesystem::path& directoryPath, const Ref<DirectoryInfo>& parent);
		void ChangeDirectory(const Ref<DirectoryInfo>& directory);
		void OnBrowseBack();
		void OnBrowseForward();

		void RenderDirectoryHierarchy(const Ref<DirectoryInfo>& directory);
		void RenderTopBar();
		void RenderFolders();
		void RebuildItems();
		void RenderItems();
		void RenderBottomBar(float height);

		void Refresh();

		// Creates a self-contained prefab variant of `baseHandle` (a copy of the base scene that
		// remembers its base), registers it, and rescans so it appears.
		void CreatePrefabVariant(AssetHandle baseHandle);
		void UpdateInput();

		bool OnKeyPressedEvent(KeyPressedEvent& e);
		bool OnMouseButtonPressed(MouseButtonPressedEvent& e);
		bool OnFilesDropped(WindowDropEvent& e);
		bool ImportDroppedFile(const std::filesystem::path& source);

		void PasteCopiedAssets();
		void RenderDeleteDialogue();
		void RenderReferencesPopup();
		// Fills m_Uses with what refers to these assets: project files, and the open scene.
		void CollectUses(const std::vector<AssetHandle>& handles);
		bool RenderUses(); // true once a file was picked and shown
		// Rewrites saved paths after files moved on disk.
		static void OnAssetsMoved(const std::vector<AssetUsage::Move>& moves);

		// Reversible primitives (no undo push of their own) that the public asset ops build on.
		static bool RawRenameAsset(AssetHandle handle, const std::string& newName);
		static bool RawMoveAsset(AssetHandle handle, const std::filesystem::path& destination);
		static bool TrashAsset(AssetHandle handle);                                   // move file to trash + deregister
		static bool RestoreAsset(AssetHandle handle, const AssetMetadata& metadata);  // move back from trash + reregister
		static std::filesystem::path TrashPathFor(AssetHandle handle, const std::filesystem::path& originalFileName);
		static bool TrashDirectory(const std::filesystem::path& relative, const std::filesystem::path& trash, const std::vector<AssetMetadata>& assets);
		static bool RestoreDirectory(const std::filesystem::path& relative, const std::filesystem::path& trash, const std::vector<AssetMetadata>& assets);
		void RemoveDirectory(Ref<DirectoryInfo> directory, bool removeFromParent = true);
		void UpdateDropArea(const Ref<DirectoryInfo>& target);
		void SortItemList();
		void LoadSettings();
		void SaveSettings() const;
		void StartRenamingItem(AssetHandle handle);
		void ActivateAsset(const AssetMetadata& metadata);

		void BeginNewScript();
		void UpdateScriptPreview();
		void RenderNewScriptDialogue();
		bool CreateNewFolder();
		AssetHandle CreateSceneAsset();
		AssetHandle CreateMaterialAsset();
		AssetHandle CreateAudioSurfaceTable();
		AssetHandle CreateAnimationGraph();
	public:
		AssetHandle CreateParticleGraph(); // also the Particle Editor's New Graph
		void CreateTerrainRecipe();
	private:
		AssetHandle CreateDialogueTable();
		AssetHandle CreateStringTable();
		// A Sound playing clip (an Audio asset), or an empty one when clip is 0. Named after the clip.
		// One clip makes a Sound playing it; several make a Random container of them.
		AssetHandle CreateSoundAsset(const std::vector<AssetHandle>& clips = {});
		AssetHandle CreateSoundBankAsset();
		// A sprite sheet over the first selected texture, cut as one frame the size of the image.
		AssetHandle CreateSpriteSheetAsset();
		// Packs the selected textures into one atlas image and a sheet with a named frame for each.
		AssetHandle CreateSpriteAtlasFromSelection();

		ContentBrowserItemList Search(const std::string& query, const Ref<DirectoryInfo>& directoryInfo) const;
		Ref<Texture2D> GetAssetIcon(const AssetMetadata& metadata) const;

	private:
		Ref<Project> m_Project;
		Ref<ThumbnailCache> m_ThumbnailCache;
		Ref<MaterialThumbnailer> m_MaterialThumbnailer; // created on the first material thumbnail
		Ref<WaveformThumbnailer> m_WaveformThumbnailer; // created on the first audio or Sound thumbnail

		std::map<std::string, Ref<Texture2D>> m_AssetIconMap;

		ContentBrowserItemList m_CurrentItems;
		Ref<DirectoryInfo> m_CurrentDirectory;
		Ref<DirectoryInfo> m_BaseDirectory;
		Ref<DirectoryInfo> m_NextDirectory;
		Ref<DirectoryInfo> m_PreviousDirectory;

		std::unordered_map<AssetHandle, Ref<DirectoryInfo>> m_Directories;
		std::unordered_map<AssetType, std::function<void(const AssetMetadata&)>> m_ItemActivationCallbacks;

		SelectionStack m_SelectedItems;
		SelectionStack m_CopiedAssets;
		AssetHandle m_SelectionAnchor = 0;

		char m_SearchBuffer[MAX_INPUT_BUFFER_LENGTH]{};
		std::vector<Ref<DirectoryInfo>> m_BreadCrumbData;
		std::vector<Ref<DirectoryInfo>> m_FolderRoots;
		std::string m_LocationLabel;
		float m_FolderFraction = 0.2f;
		bool m_ShowFolders = true;
		size_t m_VisibleItems = 0;
		AssetHandle m_StatusSelection = 0;
		size_t m_StatusCount = 0;
		std::string m_StatusText;
		uint64_t m_RegistryRevision = 0;

		bool m_IsAnyItemHovered = false;
		bool m_IsContentBrowserHovered = false;
		bool m_IsContentBrowserFocused = false;
		bool m_OpenDeletePopup = false;
		bool m_OpenNewScriptPopup = false;
		bool m_NewScriptDialogOpen = false;
		bool m_FocusNewScriptName = false;
		char m_NewScriptName[128]{};
		std::string m_ScriptTemplate;
		std::string m_ScriptPreview;
		std::string m_ScriptTemplateError;
		std::string m_ScriptCreateError;
		bool m_FocusSearchWidget = false;

		float m_ThumbnailSize = 80.0f;
		bool m_ShowAssetType = true;
		std::function<void()> m_TextureLibraryDropCallback;
		std::vector<std::filesystem::path> m_ImportQueue;
		std::filesystem::path m_ImportDirectory; // fixed at drop time, so browsing meanwhile changes nothing
		size_t m_ImportNext = 0, m_ImportedCount = 0;

		// Remake: view mode, sort, type-filter and favourites — persisted via LoadSettings/SaveSettings.
		ViewMode m_ViewMode = ViewMode::Grid;
		SortMode m_SortMode = SortMode::Name;
		bool m_SortAscending = true;
		int m_TypeFilter = 0;                    // 0 = All; see s_TypeFilters in the .cpp
		std::vector<std::string> m_Favorites;    // favourite folders, generic paths relative to Assets/
		UndoPushFn m_UndoPush;                   // pushes reversible asset ops onto the editor undo stack
		AssetsMovedFn m_AssetsMoved;
		std::function<std::string()> m_OpenSceneText;
		std::vector<std::filesystem::path> m_Uses; // for the delete dialog and Find References
		bool m_UsedByOpenScene = false;
		AssetHandle m_ReferencesAsset = 0;
		bool m_OpenReferencesPopup = false;

		bool IsFavorite(const std::string& genericPath) const;
		void ToggleFavorite(const std::string& genericPath);
		bool AssetMatchesFilter(AssetHandle handle) const;
		void RenderFavorites();

	private:
		static ContentBrowserPanel* s_Instance;

		inline static bool s_ThumbnailWorkPaused = false;
	};

}

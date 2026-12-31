// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Editor/EditorPanel.h"
#include "Lux/Editor/SelectionManager.h"
#include "Lux/Scene/Scene.h"
#include "Lux/Scene/Entity.h"
#include "Lux/Terrain/Terrain.h"

#include <functional>
#include <future>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Lux {

	class SceneHierarchyPanel : public EditorPanel
	{
	public:
		SceneHierarchyPanel() = default;
		~SceneHierarchyPanel() override;
		SceneHierarchyPanel(const Ref<Scene>& scene, SelectionContext selectionContext = SelectionContext::Scene, bool isWindow = true);

		void SetContext(const Ref<Scene>& scene);
		// The inspector's Generate World button: a previewed world, with water on its lakes, on a terrain entity.
		static struct WorldMap GenerateWorld(Entity ground, uint32_t seed);
		// "Why is this here?" is ticked: a click on the ground asks about that spot.
		bool IsExplainingTerrain() const { return m_ExplainTerrain; }
		void ExplainTerrainSpot(const Ref<class Terrain>& terrain, const glm::vec3& at, const struct WorldTuning& tuning);
		virtual void SetSceneContext(const Ref<Scene>& context) override { SetContext(context); }
		Ref<Scene> GetSceneContext() const { return m_Context; }

		virtual void OnImGuiRender(bool& isOpen) override;
		virtual void OnEvent(Event& e) override;
		void OnPropertiesImGuiRender(bool& isOpen);
		void OnPropertiesEvent(Event& event);
		void OnPropertiesClosed() { m_IsPropertiesFocused = false; }
		void OnClose() override { m_IsHierarchyFocused = false; }
#ifndef LUX_DIST
		static bool RunSelfTests(const std::filesystem::path& directory, std::vector<std::string>& failures);
#endif

		Entity GetSelectedEntity() const;
		std::vector<Entity> GetSelectedEntities() const;
		void SetSelectedEntity(Entity entity);
		static SelectionContext GetActiveSelectionContext() { return s_ActiveSelectionContext; }

		// Invoked by the material slots' Edit buttons; the editor opens the Material Editor.
		void SetOpenMaterialCallback(std::function<void(AssetHandle)> callback) { m_OpenMaterialCallback = std::move(callback); }
		void SetMaterialDropCallback(std::function<void(UUID, std::optional<uint32_t>)> callback) { m_MaterialDropCallback = std::move(callback); }
		static bool ApplyMaterial(struct StaticMeshComponent& component, AssetHandle material, std::optional<uint32_t> slot);
		void SetOpenSoundCallback(std::function<void(AssetHandle)> callback) { m_OpenSoundCallback = std::move(callback); }
		void SetOpenPrefabCallback(std::function<void(AssetHandle)> callback) { m_OpenPrefabCallback = std::move(callback); }
		// Invoked by the Tilemap's Open Tile Palette button.
		void SetOpenTilePaletteCallback(std::function<void()> callback) { m_OpenTilePaletteCallback = std::move(callback); }
		// Invoked by the Terrain's Sculpt and Paint buttons: the editor takes up that tool.
		void SetOpenTerrainToolCallback(std::function<void(bool paint)> callback) { m_OpenTerrainToolCallback = std::move(callback); }
		using UndoPushFn = std::function<void(const std::string&, std::function<void()>, std::function<void()>)>;
		void SetUndoCallback(UndoPushFn callback) { m_PushUndo = std::move(callback); }

		// The Reflection Probe's Bake button; `isBaking` greys it out while a bake runs.
		void SetBakeProbesCallback(std::function<void(const std::vector<UUID>&)> bake, std::function<bool()> isBaking)
		{
			m_BakeProbesCallback = std::move(bake);
			m_IsBakingProbesCallback = std::move(isBaking);
		}
		// Invoked by the Particle System's Open Particle Editor button.
		void SetOpenParticleEditorCallback(std::function<void()> callback) { m_OpenParticleEditorCallback = std::move(callback); }
	private:
		// The values of a .lgrass: live in the scene, saved to its file when the edit ends.
		void DrawGrassType(AssetHandle handle);
		AssetHandle m_EditedGrass = 0;

		void PruneInvalidSelection();
		void QueueEntityDeletion(const std::vector<UUID>& entityIDs);
		void FlushQueuedEntityDeletions();
		void DrawEntityCreateMenu(Entity parent = {});
		void DrawEntityNode(Entity entity, const std::string& searchFilter = {});
		void DrawComponents(const std::vector<UUID>& entityIDs);
		void DrawStaticMeshMaterialSlots(struct StaticMeshComponent& component, const std::vector<UUID>& selectedEntities);

		// The Sound assignment for an Audio Source, with an Edit Sound button. Lists what the loaded banks
		// describe, so it is empty until the project's banks are built.
		void DrawAudioEventPicker(struct AudioSourceComponent& component, const std::vector<UUID>& selectedEntities);

		// Per-entity variation of a shared event: name/value pairs applied when its instance is
		// created. First-selected entity only, since the list is variable-length.
		void DrawAudioParameterOverrides(struct AudioSourceComponent& component);

		bool TagSearchRecursive(Entity entity, std::string_view searchFilter, uint32_t maxSearchDepth, uint32_t currentDepth = 1);
	private:
		Ref<Scene> m_Context;
		std::string m_SearchString;
		SelectionContext m_SelectionContext = SelectionContext::Scene;
		bool m_IsWindow = true;
		bool m_IsHierarchyFocused = false;
		bool m_IsPropertiesFocused = false;
		bool m_ActivateSearchWidget = false;
		std::string m_ComponentSearch;
		size_t m_VisibleEntityCount = 0;
		float m_ListRight = 0.0f; // right edge of the rows, which the column titles above them line up with
		float m_RowHeight = 0.0f; // of the last row drawn, for the rows skipped out of view
		std::vector<UUID> m_QueuedEntityDeletions;
		std::function<void(AssetHandle)> m_OpenMaterialCallback;
		std::function<void(UUID, std::optional<uint32_t>)> m_MaterialDropCallback;
		std::function<void(AssetHandle)> m_OpenSoundCallback;
		std::function<void(AssetHandle)> m_OpenPrefabCallback;
		std::function<void()> m_OpenTilePaletteCallback;
		void DrawTerrainInspector(struct TerrainComponent& component, const std::vector<UUID>& selectedEntities);
		std::function<void(bool)> m_OpenTerrainToolCallback;
		UndoPushFn m_PushUndo;
		// The layers before the layer edit in progress, and the terrain they belong to.
		std::optional<std::pair<AssetHandle, std::array<TerrainLayer, Terrain::LayerCount>>> m_TerrainLayersBefore;
		std::function<void()> m_OpenParticleEditorCallback;
		std::function<void(const std::vector<UUID>&)> m_BakeProbesCallback;
		std::function<bool()> m_IsBakingProbesCallback;
		// A material whose graph parameter was edited here: saved once no widget is active.
		AssetHandle m_PendingMaterialSave = 0;

		static SelectionContext s_ActiveSelectionContext;

		// Generate World runs on its own thread; the result is put on these entities when it is ready.
		std::future<std::pair<Ref<Terrain>, std::shared_ptr<const WorldMap>>> m_WorldJob;
		std::vector<UUID> m_WorldTargets;
		Ref<Scene> m_WorldScene;
		bool m_ExplainTerrain = false;
		std::string m_Explanation;
		void FinishWorld();
	};

}

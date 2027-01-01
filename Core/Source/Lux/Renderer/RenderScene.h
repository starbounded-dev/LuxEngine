// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Renderer/SceneGrass.h"
#include "Lux/Renderer/SceneProbes.h"
#include "Lux/Renderer/Water/Water.h"
#include "Lux/Renderer/Wind.h"
#include "Lux/Asset/Asset.h"
#include "Lux/Core/Math/Sphere.h"
#include "Lux/Renderer/GPUScene.h"
#include "Lux/Renderer/MaterialScene.h"
#include "Lux/Renderer/MaterialAsset.h"
#include "Lux/Renderer/Mesh.h"
#include "Lux/Renderer/TextureScene.h"

#include <glm/glm.hpp>

#include <cstddef>
#include <unordered_map>
#include <vector>

namespace Lux {

	struct StaticMeshRenderProxy
	{
		RenderPrimitiveID PrimitiveID = InvalidRenderPrimitiveID;
		UUID EntityID = 0;

		AssetHandle StaticMeshHandle = 0;
		AssetHandle MeshSourceHandle = 0;
		uint64_t MaterialHash = 0;
		uint64_t MaterialTableRevision = 0; // MaterialTable->GetRevision() when MaterialHash was taken

		Ref<StaticMesh> StaticMesh;
		Ref<MeshSource> MeshSource;
		Ref<MaterialTable> MaterialTable;
		// StaticMesh's own table. A StaticMesh sets it only when constructed, and StaticMesh keeps it alive.
		const ::Lux::MaterialTable* MeshMaterialTable = nullptr;
		AssetHandle ResolveMaterialHandle(uint32_t materialIndex) const;

		glm::mat4 WorldTransform{ 1.0f };
		BoundingSphere WorldBounds;
		std::vector<GPUSceneInstanceRef> SubmeshInstances;

		// Skinning (SkeletonComponent): one matrix per bone of the mesh, `bone model pose * inverse bind`,
		// empty when the entity draws unskinned. A skinned proxy's rows ignore the submesh node transform,
		// and its bounds cover every palette-transformed copy of the mesh bounds.
		std::vector<glm::mat4> SkinPalette;
		uint64_t SkinPaletteHash = 0;
		bool IsSkinned() const { return !SkinPalette.empty(); }

		bool Visible = true;
		bool Selected = false;
		bool Tree = false;
		bool Sways = false;    // bends with the wind (Sway.glslh): trees
		float MaxDrawDistance = 0.0f;
		bool RayTraced = true;

		RenderProxyDirtyFlags DirtyFlags = RenderProxyDirtyFlags::None;
		uint32_t LastDirtyFrame = 0;
		uint32_t LastMovedFrame = 0; // last frame created, given a new mesh or moved (a shadow caster settles from here)
		uint32_t LastTouchedFrame = 0;
		uint64_t Revision = 0; // bumped on every frame the proxy changed (DirtyFlags != None)
	};

	// What the scene knows about one static-mesh entity this frame. SyncStaticMesh compares it with
	// the retained proxy in place, so an unchanged entity costs a few compares.
	struct StaticMeshSyncInputs
	{
		AssetHandle StaticMeshHandle = 0;
		// The component's material overrides. Null or empty uses the static mesh's own table.
		const Ref<MaterialTable>* ComponentMaterialTable = nullptr;
		glm::mat4 WorldTransform{ 1.0f };
		bool Visible = true;
		bool Selected = false;
		bool Tree = false;
		bool Sways = false;    // bends with the wind (Sway.glslh): trees
		float MaxDrawDistance = 0.0f; // StaticMeshComponent::MaxDrawDistance
		bool RayTraced = true;        // false: left out of ray tracing (terrain far away, grass)
		// The entity's skin palette (null or empty: unskinned), and a hash that changes whenever it does.
		// Only read while the sync call runs.
		const std::vector<glm::mat4>* SkinPalette = nullptr;
		uint64_t SkinPaletteHash = 0;
	};

	struct RenderSceneSyncStats
	{
		uint32_t StaticMeshProxyCount = 0;
		uint32_t VisibleStaticMeshProxyCount = 0;
		uint32_t CreatedProxies = 0;
		uint32_t RemovedProxies = 0;
		uint32_t UpdatedProxies = 0;
		uint32_t TransformDirtyProxies = 0;
		uint32_t MeshDirtyProxies = 0;
		uint32_t MaterialDirtyProxies = 0;
		uint32_t VisibilityDirtyProxies = 0;
		uint32_t SelectionDirtyProxies = 0;
		uint32_t GPUSceneDirtyInstances = 0;
		uint32_t MaterialSceneDirtyMaterials = 0;
		uint32_t TextureSceneDirtyTextures = 0;
	};

	// The renderer's retained copy of a scene's static meshes. Each frame the scene calls BeginSync,
	// SyncStaticMesh for every drawable entity, then EndSync, which drops the proxies not synced.
	// Proxies, material rows and texture slots persist across frames and are only rebuilt when their
	// inputs change. Main thread.
	class RenderScene : public RefCounted
	{
	public:
		RenderScene();
		RenderScene(const RenderScene&) = delete;
		RenderScene& operator=(const RenderScene&) = delete;

		void BeginSync();
		// Returns InvalidRenderPrimitiveID, and leaves the entity to be dropped, when its mesh does not resolve.
		RenderPrimitiveID SyncStaticMesh(UUID entityID, const StaticMeshSyncInputs& inputs);
		void EndSync();
		void Clear();

		// The visible proxies synced this frame, in sync order.
		const std::vector<const StaticMeshRenderProxy*>& GetStaticMeshProxies() const { return m_StaticMeshProxies; }
		// Primitives created or changed this frame, and primitives removed this frame.
		const std::vector<RenderPrimitiveID>& GetChangedPrimitives() const { return m_ChangedPrimitives; }
		const std::vector<RenderPrimitiveID>& GetRemovedPrimitives() const { return m_RemovedPrimitives; }
		const StaticMeshRenderProxy* FindStaticMeshProxy(UUID entityID) const;
		const GPUScene& GetGPUScene() const { return m_GPUScene; }
		GPUScene& GetGPUScene() { return m_GPUScene; }
		const MaterialScene& GetMaterialScene() const { return m_MaterialScene; }
		MaterialScene& GetMaterialScene() { return m_MaterialScene; }
		const TextureScene& GetTextureScene() const { return m_TextureScene; }
		TextureScene& GetTextureScene() { return m_TextureScene; }
		// This frame's probes and decals, between BeginSync and EndSync. Decals keep a reference on
		// their material rows until the next call replaces them.
		void SetReflectionProbes(std::vector<SceneReflectionProbe> probes) { m_ReflectionProbes = std::move(probes); }
		void SetDecals(std::vector<SceneDecal> decals);
		void SetWind(const WindState& wind) { m_Wind = wind; }
		const WindState& GetWind() const { return m_Wind; }
		void SetGrassFields(std::vector<SceneGrassField> fields) { m_GrassFields = std::move(fields); }
		const std::vector<SceneGrassField>& GetGrassFields() const { return m_GrassFields; }
		void SetWater(WaterBodies water, float time) { m_Water = std::move(water); m_WaterTime = time; }
		const WaterBodies& GetWater() const { return m_Water; }
		float GetWaterTime() const { return m_WaterTime; }
		void SetFogVolumes(std::vector<GPUFogVolume> volumes) { m_FogVolumes = std::move(volumes); }
		const std::vector<GPUFogVolume>& GetFogVolumes() const { return m_FogVolumes; }
		void SetFogTerrain(SceneFogTerrain terrain) { m_FogTerrain = std::move(terrain); }
		const SceneFogTerrain& GetFogTerrain() const { return m_FogTerrain; }
		const std::vector<SceneReflectionProbe>& GetReflectionProbes() const { return m_ReflectionProbes; }
		// In draw order.
		const std::vector<SceneDecal>& GetDecals() const { return m_Decals; }
		const RenderSceneSyncStats& GetLastSyncStats() const { return m_LastSyncStats; }
		size_t GetStaticMeshProxyCount() const { return m_StaticMeshProxiesByEntity.size(); }
		size_t GetVisibleStaticMeshProxyCount() const { return m_StaticMeshProxies.size(); }
		uint32_t GetFrameIndex() const { return m_FrameIndex; }
		bool HasSameSyncOrder() const { return m_SameSyncOrder; }
		// Unique across every RenderScene and renewed by Clear (which restarts primitive IDs), so a
		// cache keyed by RenderPrimitiveID can tell a cleared or reallocated scene from the one it saw.
		uint64_t GetGeneration() const { return m_Generation; }

	private:
		RenderPrimitiveID GetOrCreatePrimitiveID(UUID entityID);
		// Takes a reference on the submesh's material row; the instance's Metadata.z holds it.
		RenderMaterialID AcquireRenderMaterialID(const StaticMeshRenderProxy& proxy, uint32_t submeshIndex);
		void ReleaseInstanceMaterials(const StaticMeshRenderProxy& proxy);
		// The inputs an entity was last synced from, kept densely in sync order so an unchanged entity
		// is a sequential compare that never touches its proxy.
		struct StaticMeshSyncRecord
		{
			StaticMeshRenderProxy* Proxy = nullptr;
			UUID EntityID = 0;
			RenderPrimitiveID PrimitiveID = InvalidRenderPrimitiveID;
			AssetHandle StaticMeshHandle = 0;
			const MaterialTable* ComponentMaterialTable = nullptr;
			glm::mat4 WorldTransform{ 1.0f };
			bool Visible = true;
			bool Selected = false;
			bool Tree = false;
			bool Sways = false;    // bends with the wind (Sway.glslh): trees
			float MaxDrawDistance = 0.0f;
			bool RayTraced = true;
			uint64_t SkinPaletteHash = 0;
			bool Dirty = false; // changed that frame, so the next frame must refresh it (settle frame)
		};

		// Last frame's record for this entity, searched just ahead of the cursor: the scene syncs in
		// the same order every frame, so this finds it without hashing, and skips a few removed ones.
		const StaticMeshSyncRecord* FindPreviousSyncRecord(UUID entityID);
		void RebuildStaticMeshGPUInstances(StaticMeshRenderProxy& proxy, bool forceDirty, const glm::mat4& previousWorldTransform);
		void RefreshStaticMeshGPUInstances(StaticMeshRenderProxy& proxy);

	private:
		uint32_t m_FrameIndex = 0;
		uint64_t m_Generation = 0;
		RenderPrimitiveID m_NextPrimitiveID = 1;

		GPUScene m_GPUScene;
		TextureScene m_TextureScene;
		MaterialScene m_MaterialScene;
		RenderSceneSyncStats m_LastSyncStats;

		std::unordered_map<UUID, RenderPrimitiveID> m_PrimitiveIDsByEntity;
		std::unordered_map<UUID, StaticMeshRenderProxy> m_StaticMeshProxiesByEntity;

		// Pointers into m_StaticMeshProxiesByEntity: its nodes do not move on insert, and EndSync only
		// erases proxies that were not synced (so are not in the list).
		std::vector<const StaticMeshRenderProxy*> m_StaticMeshProxies;
		std::vector<RenderPrimitiveID> m_ChangedPrimitives;
		std::vector<RenderPrimitiveID> m_RemovedPrimitives;
		std::vector<RenderMaterialID> m_MaterialReleaseScratch;
		std::vector<SceneReflectionProbe> m_ReflectionProbes;
		std::vector<SceneDecal> m_Decals;
		std::vector<SceneGrassField> m_GrassFields;
		WindState m_Wind;
		std::vector<GPUFogVolume> m_FogVolumes;
		WaterBodies m_Water;
		float m_WaterTime = 0.0f;
		SceneFogTerrain m_FogTerrain;

		// This frame's and last frame's records, in sync order. Last frame's proxies were all synced,
		// so EndSync kept them and the Proxy pointers are valid.
		std::vector<StaticMeshSyncRecord> m_SyncOrder;
		std::vector<StaticMeshSyncRecord> m_PreviousSyncOrder;
		size_t m_SyncCursor = 0;
		bool m_SameSyncOrder = false;
		// Proxies synced this frame: EndSync skips its removal walk when that is all of them.
		size_t m_SyncedProxyCount = 0;
		// MaterialTable::GetGlobalRevision() at the last sync; when it moved, every entity re-reads its table.
		uint64_t m_MaterialTableGlobalRevision = 0;
		bool m_MaterialTablesChanged = true;
		// AssetManager::GetDataGeneration() at the last sync; when it moved (an asset was reloaded), every
		// entity looks its mesh up again, so a reloaded mesh replaces the one its proxy holds.
		uint64_t m_AssetDataGeneration = 0;
		bool m_AssetDataChanged = true;
	};

}

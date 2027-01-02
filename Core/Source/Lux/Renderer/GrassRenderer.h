// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Core/Math/AABB.h"
#include "Lux/Core/Math/Frustum.h"
#include "Lux/Renderer/ComputePass.h"
#include "Lux/Renderer/Material.h"
#include "Lux/Renderer/RayTracing/RayTracingScene.h"
#include "Lux/Renderer/RenderCommandBuffer.h"
#include "Lux/Renderer/RenderPass.h"
#include "Lux/Renderer/SceneGrass.h"
#include "Lux/Renderer/StorageBuffer.h"
#include "Lux/Renderer/UniformBufferSet.h"

#include <tuple>
#include <unordered_map>
#include <vector>

namespace Lux {

	// Blade grass on a terrain (Grass.glsl): a compute pass writes the visible blades of the tiles around the
	// camera, then one indirect draw per tile renders them into the G-buffer.
	// Tiles are 5 m near the camera and twice as wide at each further level, every one with the same number of blades
	// (every 2nd, 4th... blade of one lattice). shortcut: one terrain a frame.
	class GrassRenderer : public RefCounted
	{
	public:
		static constexpr float TileSize = 5.0f;
		static constexpr uint32_t BladesPerSide = 80;  // 6.25 cm apart
		static constexpr uint32_t BladesPerTile = BladesPerSide * BladesPerSide;
		static constexpr uint32_t ShadowCascades = 2; // beyond them blades are too small to matter
		static constexpr uint32_t ShadowTiles = 18;   // 5 m tiles a side; 90 m canopy, fade ends inside the snapped edge
		static constexpr float BladeShadowDistance = 22.0f; // GrassShadow.glsl fades blades out by this camera distance
		static constexpr uint32_t MaxTiles = 416;     // a 500 m disk reached 383 tiles before frustum culling
		static constexpr int32_t Levels = 7;          // tiles of 5, 10, 20 ... 320 m
		static constexpr float LevelRange = 20.0f;    // the first level's blades reach this far; each next one twice as far
		static constexpr float Distance = 500.0f;

		// `gbuffer`: the G-buffer's images, loaded and depth written.
		GrassRenderer(const Ref<Framebuffer>& gbuffer, const Ref<UniformBufferSet>& camera, const Ref<UniformBufferSet>& rendererData);

		// Main thread, in frame order: picks the tiles and writes the blades.
		void Generate(const Ref<RenderCommandBuffer>& commandBuffer, const SceneGrassField& field, const Frustum& frustum, const glm::vec3& cameraPosition,
			uint32_t viewportHeight, bool showTiles);
		// Overlay animated blades and plants on the restored sun cascades.
		void CreateShadowPasses(const std::array<PipelineSpecification, ShadowCascades>& map, const Ref<UniformBufferSet>& shadowData);
		void DrawShadows(const Ref<RenderCommandBuffer>& commandBuffer, uint32_t cascade);
		// Zero while there is nothing to cast.
		uint64_t ShadowKey() const { return m_ShadowKey; }
		void Draw(const Ref<RenderCommandBuffer>& commandBuffer);
		// The same blades and meshes, depth only, into `visibility`: MSAA's multisampled depth. Without them there,
		// its resolve takes every grass pixel for an edge against the ground behind and thins the grass.
		void DrawVisibility(const Ref<RenderCommandBuffer>& commandBuffer, const Ref<Framebuffer>& visibility);
		// Same widened coverage into the single-sample PreDepth image, so MSAA and PreDepth agree on grass.
		void DrawPreDepth(const Ref<RenderCommandBuffer>& commandBuffer, const Ref<Framebuffer>& preDepth);
		// Main thread, when a ray-traced pass needs the scene: a blade mesh and the plant instances around the camera.
		void PrepareRayTracing(const SceneGrassField& field, const glm::vec3& cameraPosition);
		void AppendRayTracingInstances(std::vector<RayTracingScene::InstanceInput>& instances, bool collectCutouts) const;
		// After the G-buffer whose images the draw borrows.
		void Resize(uint32_t width, uint32_t height) { m_DrawPass->GetTargetFramebuffer()->Resize(width, height); }

	private:
		std::array<Ref<RenderPass>, ShadowCascades> m_ShadowPasses;
		std::array<Ref<RenderPass>, ShadowCascades> m_PropShadowPasses;
		Ref<Texture2D> m_BladeDetail;
		std::array<Ref<Texture2D>, 4> m_BladeDetails;
		Ref<IndexBuffer> m_ShadowIndices;
		bool UpdateTerrain(const Ref<Terrain>& terrain);
		// Brings the window of tracks around `local` up to date on the GPU.
		void UpdateTrails(const Ref<RenderCommandBuffer>& commandBuffer, const GrassTracks* tracks, glm::ivec2 first);

		// Picks each type's mesh spots, and remembers what Draw draws.
		void DrawBlades(const Ref<RenderCommandBuffer>& commandBuffer, const Ref<RenderPass>& pass);
		void GenerateProps(const Ref<RenderCommandBuffer>& commandBuffer, const SceneGrassField& field, const glm::vec2& camera, float scale);

		// The meshes' draws into `pass`: the G-buffer's (cascade -1) or a shadow cascade's.
		void SubmitProps(const Ref<RenderCommandBuffer>& commandBuffer, const Ref<RenderPass>& pass, int32_t cascade);

		struct PropDraw
		{
			Ref<VertexBuffer> Vertices;
			Ref<IndexBuffer> Indices;
			Ref<Material> Material;
			Ref<Lux::Material> ShadowMaterial;
			glm::mat4 Local;
			glm::vec4 Color;
			uint32_t Argument; // its slot in m_PropArguments
		};
		std::vector<PropDraw> m_PropDraws;
		std::unordered_map<uint64_t, std::pair<Ref<Material>, Ref<Material>>> m_PropMaterials; // drawn, shadow; // by mesh and material slot
		Ref<ComputePass> m_PropGeneratePass;
		Ref<RenderPass> m_PropPass;
		Ref<StorageBuffer> m_Props, m_PropArguments;

		struct TrailSlot
		{
			glm::ivec2 Tile{ 0 };
			uint64_t Revision = 0; // 0: the slot holds nothing
		};
		std::vector<TrailSlot> m_TrailSlots;
		Ref<StorageBuffer> m_Trails;

		Ref<ComputePass> m_GeneratePass;
		Ref<RenderPass> m_DrawPass;
		// Built on first use and again when the depth image changes; keyed by it and its size.
		void DrawDepth(const Ref<RenderCommandBuffer>& commandBuffer, const Ref<Framebuffer>& depth,
			Ref<RenderPass>& blades, Ref<RenderPass>& props, std::tuple<const void*, uint32_t, uint32_t, uint32_t>& key, const char* debugName);
		Ref<RenderPass> m_VisibilityPass, m_PropVisibilityPass;
		std::tuple<const void*, uint32_t, uint32_t, uint32_t> m_VisibilityKey{};
		Ref<RenderPass> m_PreDepthPass, m_PropPreDepthPass;
		std::tuple<const void*, uint32_t, uint32_t, uint32_t> m_PreDepthKey{};
		Ref<MeshSource> m_RayTracingBlades;
		std::vector<RayTracingScene::InstanceInput> m_RayTracingPlants;
		uint64_t m_RayTracingKey = 0;
		glm::vec3 m_RayTracingAlbedo{ 0.18f, 0.28f, 0.08f };
		Ref<UniformBufferSet> m_Camera, m_RendererData;
		Ref<UniformBufferSet> m_Params;
		Ref<StorageBuffer> m_Blades, m_Arguments;
		Ref<VertexBuffer> m_Vertices; // unused by the shader, which builds vertices from their index
		Ref<IndexBuffer> m_Indices;
		Ref<Texture2D> m_Heights;
		const Terrain* m_Terrain = nullptr;
		uint64_t m_HeightRevision = 0;
		uint32_t m_TileCount = 0;
		uint32_t m_ShadowTileCount = 0;
		glm::ivec2 m_ShadowTile{ 0 }; // the first of the tiles that cast
		uint64_t m_ShadowKey = 0;
	};

}

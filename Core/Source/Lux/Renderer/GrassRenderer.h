// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Core/Math/AABB.h"
#include "Lux/Core/Math/Frustum.h"
#include "Lux/Renderer/ComputePass.h"
#include "Lux/Renderer/RenderCommandBuffer.h"
#include "Lux/Renderer/RenderPass.h"
#include "Lux/Renderer/SceneGrass.h"
#include "Lux/Renderer/StorageBuffer.h"
#include "Lux/Renderer/UniformBufferSet.h"

#include <vector>

namespace Lux {

	// Blade grass on a terrain (Grass.glsl): a compute pass writes the visible blades of the tiles around the
	// camera, then one indirect draw per tile renders them into the G-buffer.
	// shortcut: one terrain a frame and one level of detail; further tiles and levels come with the distance stage.
	class GrassRenderer : public RefCounted
	{
	public:
		static constexpr float TileSize = 8.0f;
		static constexpr uint32_t BladesPerSide = 128; // 6.25 cm apart
		static constexpr uint32_t BladesPerTile = BladesPerSide * BladesPerSide;
		static constexpr uint32_t ShadowCascades = 2; // beyond them blades are too small to matter
		static constexpr uint32_t ShadowTiles = 6;    // 8 m tiles a side, around the camera
		static constexpr uint32_t MaxTiles = 64;
		static constexpr float Distance = 72.0f;

		// `gbuffer`: the G-buffer's images, loaded and depth written.
		GrassRenderer(const Ref<Framebuffer>& gbuffer, const Ref<UniformBufferSet>& camera, const Ref<UniformBufferSet>& rendererData);

		// Main thread, in frame order: picks the tiles and writes the blades.
		void Generate(const Ref<RenderCommandBuffer>& commandBuffer, const SceneGrassField& field, const Frustum& frustum, const glm::vec3& cameraPosition);
		// The ground raised to the grass's height into the first cascades of the sun's shadow map, after Generate.
		// `map` and `cache` are the pipelines that render the shadow map and its static cache, one a cascade.
		void CreateShadowPasses(const std::array<PipelineSpecification, ShadowCascades>& map, const std::array<PipelineSpecification, ShadowCascades>& cache,
			const Ref<UniformBufferSet>& shadowData);
		// One cascade, over what it holds. The raised ground does not sway, so it is cached with the static shadows:
		// draw it where static casters were just rendered, and have them rendered again when ShadowKey changes.
		void DrawShadows(const Ref<RenderCommandBuffer>& commandBuffer, uint32_t cascade, bool cache);
		// Zero while there is nothing to cast.
		uint64_t ShadowKey() const { return m_ShadowKey; }
		void Draw(const Ref<RenderCommandBuffer>& commandBuffer);
		// After the G-buffer whose images the draw borrows.
		void Resize(uint32_t width, uint32_t height) { m_DrawPass->GetTargetFramebuffer()->Resize(width, height); }

	private:
		std::array<Ref<RenderPass>, ShadowCascades * 2> m_ShadowPasses; // the map's, then the cache's
		Ref<IndexBuffer> m_ShadowIndices;
		bool UpdateTerrain(const Ref<Terrain>& terrain);

		Ref<ComputePass> m_GeneratePass;
		Ref<RenderPass> m_DrawPass;
		Ref<UniformBufferSet> m_Params;
		Ref<StorageBuffer> m_Blades, m_Arguments;
		Ref<VertexBuffer> m_Vertices; // unused by the shader, which builds vertices from their index
		Ref<IndexBuffer> m_Indices;
		Ref<Texture2D> m_Heights;
		const Terrain* m_Terrain = nullptr;
		uint64_t m_HeightRevision = 0;
		uint32_t m_TileCount = 0;
		glm::ivec2 m_ShadowTile{ 0 }; // the first of the tiles that cast
		uint64_t m_ShadowKey = 0;
	};

}

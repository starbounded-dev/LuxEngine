// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "GrassRenderer.h"

#include "Lux/Core/Hash.h"
#include "Lux/Renderer/Renderer.h"

namespace Lux {

	namespace {

		// GrassCommon.glslh's GrassParams.
		struct GrassParams
		{
			glm::mat4 Model;
			glm::vec4 Terrain;
			glm::vec4 CameraRange;
			glm::vec4 BladeShape;
			std::array<GrassTypeData, 4> Types;
		};
		static_assert(sizeof(GrassTypeData) == 8 * sizeof(glm::vec4));

		constexpr uint32_t c_BladeBytes = 16 * sizeof(float);
		constexpr uint32_t c_BladeIndices = 39; // 15 vertices, 13 triangles
		constexpr uint32_t c_FarBladeIndices = 15; // 7 vertices, 5 triangles, after the near ones
		// Where tiles of 16 m and of 32 m begin, each with a quarter of the blades of the level before.
		constexpr float c_SecondLevel = 20.0f, c_ThirdLevel = 40.0f;
	}

	GrassRenderer::GrassRenderer(const Ref<Framebuffer>& gbuffer, const Ref<UniformBufferSet>& camera, const Ref<UniformBufferSet>& rendererData)
	{
		m_Params = UniformBufferSet::Create(sizeof(GrassParams));

		StorageBufferSpecification bufferSpec;
		bufferSpec.DebugName = "GrassBlades";
		m_Blades = StorageBuffer::Create(MaxTiles * BladesPerTile * c_BladeBytes, bufferSpec);
		bufferSpec.DebugName = "GrassArguments";
		bufferSpec.DrawIndirect = true;
		m_Arguments = StorageBuffer::Create(MaxTiles * sizeof(DrawIndexedIndirectCommand), bufferSpec);

		// Pairs of vertices up the blade, a triangle at the tip.
		std::vector<uint32_t> indices;
		for (uint32_t row = 0; row < 6; row++)
		{
			const uint32_t v = row * 2;
			indices.insert(indices.end(), { v, v + 1, v + 2, v + 1, v + 3, v + 2 });
		}
		indices.insert(indices.end(), { 12, 13, 14 });
		LUX_CORE_ASSERT(indices.size() == c_BladeIndices);
		indices.insert(indices.end(), { 0, 1, 2, 1, 3, 2, 2, 3, 4, 3, 5, 4, 4, 5, 6 });
		m_Indices = IndexBuffer::Create(Buffer(indices.data(), indices.size() * sizeof(uint32_t)));
		const std::array<float, 15> vertices{};
		m_Vertices = VertexBuffer::Create(Buffer(vertices.data(), sizeof(vertices)));

		ComputePassSpecification generateSpec;
		generateSpec.DebugName = "GrassGenerate";
		generateSpec.Pipeline = PipelineCompute::Create(Renderer::GetShaderLibrary()->Get("GrassGenerate"));
		m_GeneratePass = ComputePass::Create(generateSpec);
		m_GeneratePass->SetInput("Camera", camera);
		m_GeneratePass->SetInput("RendererData", rendererData);
		m_GeneratePass->SetInput("GrassParams", m_Params);
		m_GeneratePass->SetInput("GrassBlades", m_Blades);
		m_GeneratePass->SetInput("GrassArguments", m_Arguments);
		m_GeneratePass->SetInput("u_GrassHeights", Renderer::GetWhiteTexture());
		m_GeneratePass->SetInput("u_GrassMask", Renderer::GetWhiteTexture());
		m_GeneratePass->SetInput("r_PointSampler", Renderer::GetPointSampler());
		m_GeneratePass->SetInput("r_LinearSampler", Renderer::GetClampSampler());
		LUX_CORE_VERIFY(m_GeneratePass->Validate());
		m_GeneratePass->Bake();

		PipelineSpecification pipelineSpec;
		pipelineSpec.DebugName = "Grass";
		pipelineSpec.Shader = Renderer::GetShaderLibrary()->Get("Grass");
		pipelineSpec.TargetFramebuffer = gbuffer;
		pipelineSpec.BackfaceCulling = false;
		pipelineSpec.DepthOperator = DepthCompareOperator::GreaterOrEqual;
		pipelineSpec.DepthWrite = true;
		RenderPassSpecification passSpec;
		passSpec.DebugName = "GrassPass";
		passSpec.Pipeline = Pipeline::Create(pipelineSpec);
		m_DrawPass = RenderPass::Create(passSpec);
		m_DrawPass->SetInput("Camera", camera);
		m_DrawPass->SetInput("RendererData", rendererData);
		m_DrawPass->SetInput("GrassParams", m_Params);
		m_DrawPass->SetInput("GrassBlades", m_Blades);
		LUX_CORE_VERIFY(m_DrawPass->Validate());
		m_DrawPass->Bake();
	}

	bool GrassRenderer::UpdateTerrain(const Ref<Terrain>& terrain)
	{
		const Ref<Texture2D> weights = terrain->GetWeightTexture();
		if (!weights)
			return false;

		if (terrain.Raw() != m_Terrain || terrain->GetHeightRevision() != m_HeightRevision)
		{
			const uint32_t resolution = terrain->GetResolution();
			std::vector<float> heights((size_t)resolution * resolution);
			for (uint32_t z = 0; z < resolution; z++)
				for (uint32_t x = 0; x < resolution; x++)
					heights[(size_t)z * resolution + x] = terrain->GetSampleHeight((int32_t)x, (int32_t)z);

			TextureSpecification spec;
			spec.Format = ImageFormat::RED32F;
			spec.Width = resolution;
			spec.Height = resolution;
			spec.SamplerWrap = TextureWrap::Clamp;
			spec.GenerateMips = false;
			spec.DebugName = "Grass heights";
			m_Heights = Texture2D::Create(spec, Buffer(heights.data(), heights.size() * sizeof(float)));
			m_Terrain = terrain.Raw();
			m_HeightRevision = terrain->GetHeightRevision();
		}

		Renderer::Submit([pass = m_GeneratePass, shadows = m_ShadowPasses, heights = m_Heights, weights]() mutable
			{
				pass->SetInput("u_GrassHeights", heights);
				pass->SetInput("u_GrassMask", weights);
				for (Ref<RenderPass> shadow : shadows)
				{
					if (!shadow)
						continue;
					shadow->SetInput("u_GrassHeights", heights);
					shadow->SetInput("u_GrassMask", weights);
				}
			});
		return true;
	}

	void GrassRenderer::Generate(const Ref<RenderCommandBuffer>& commandBuffer, const SceneGrassField& field, const Frustum& frustum, const glm::vec3& cameraPosition)
	{
		m_TileCount = 0;
		m_ShadowKey = 0;
		const Ref<Terrain>& terrain = field.Terrain;
		if (!terrain || !UpdateTerrain(terrain))
			return;

		const glm::vec3 local = glm::vec3(glm::inverse(field.Transform) * glm::vec4(cameraPosition, 1.0f));
		// Uploaded even when no tile is in view: the shadows are still drawn then.
		GrassParams params;
		params.Model = field.Transform;
		params.Terrain = { terrain->GetSize(), terrain->GetSpacing(), (float)terrain->GetResolution(), 0.0f };
		params.CameraRange = { cameraPosition, Distance };
		params.BladeShape = { c_SecondLevel, c_ThirdLevel, TileSize, (float)BladesPerSide };
		params.Types = field.Types;
		Renderer::Submit([commandBuffer = commandBuffer, set = m_Params, params]() mutable { set->RT_Get()->RT_SetData(commandBuffer, &params, sizeof(params)); });

		m_ShadowTile = glm::ivec2(glm::floor(glm::vec2(local.x, local.z) / TileSize + 0.5f)) - (int32_t)ShadowTiles / 2;
		GrassParams cast = params;
		cast.CameraRange = glm::vec4(0.0f); // the camera moving inside a tile changes nothing
		m_ShadowKey = Hash::GenerateFNVHash(std::string_view((const char*)&cast, sizeof(cast)));
		for (uint64_t part : { (uint64_t)(uint32_t)m_ShadowTile.x, (uint64_t)(uint32_t)m_ShadowTile.y, terrain->GetHeightRevision(), terrain->GetWeightRevision() })
			m_ShadowKey = (m_ShadowKey ^ part) * 0x100000001b3ull;

		// The tiles within reach of the camera that the frustum sees, nearest first.
		const float scale = std::max(glm::length(glm::vec3(field.Transform[0])), 1e-4f);
		const float reach = Distance / scale;
		const float half = 0.5f * terrain->GetSize();
		const float spacing = terrain->GetSpacing();

		// How far a blade reaches out of its tile (clumps pull it, then it leans) and above the ground.
		float tallest = 0.0f, pull = 0.0f;
		for (const GrassTypeData& type : field.Types)
		{
			if (type.Surface.w <= 0.0f)
				continue;
			tallest = std::max(tallest, type.Size.x * (1.0f + type.Size.y) * (1.0f + type.Shape.x));
			pull = std::max(pull, type.Clump.x * type.Clump.y * 1.5f);
		}
		if (tallest <= 0.0f)
			return;
		const float margin = pull + tallest;
		std::vector<std::pair<float, glm::ivec4>> tiles;
		// A quadtree around the camera: 32 m tiles, split where a finer level reaches.
		auto visit = [&](auto&& self, glm::ivec2 cell, int32_t stride) -> void
			{
				const float tileSize = TileSize * stride;
				const glm::vec2 min = glm::vec2(cell) * TileSize;
				const glm::vec2 nearest = glm::clamp(glm::vec2(local.x, local.z), min, min + tileSize);
				const float distance = glm::distance(nearest, glm::vec2(local.x, local.z));
				if (distance > reach || min.x >= half || min.y >= half || min.x + tileSize <= -half || min.y + tileSize <= -half)
					return;
				if (stride > 1 && distance < (stride == 4 ? c_ThirdLevel : c_SecondLevel) / scale)
				{
					for (int child = 0; child < 4; child++)
						self(self, cell + glm::ivec2(child & 1, child >> 1) * (stride / 2), stride / 2);
					return;
				}

				float low = std::numeric_limits<float>::max(), high = std::numeric_limits<float>::lowest();
				for (int32_t j = (int32_t)((min.y - margin + half) / spacing); j <= (int32_t)std::ceil((min.y + tileSize + margin + half) / spacing); j++)
				{
					for (int32_t i = (int32_t)((min.x - margin + half) / spacing); i <= (int32_t)std::ceil((min.x + tileSize + margin + half) / spacing); i++)
					{
						const float height = terrain->GetSampleHeight(i, j);
						low = std::min(low, height);
						high = std::max(high, height);
					}
				}

				AABB box;
				box.Min = glm::vec3(std::numeric_limits<float>::max());
				box.Max = glm::vec3(std::numeric_limits<float>::lowest());
				for (int corner = 0; corner < 8; corner++)
				{
					const glm::vec3 point = glm::vec3(field.Transform * glm::vec4((corner & 1) ? min.x + tileSize + margin : min.x - margin,
						(corner & 2) ? high + tallest : low, (corner & 4) ? min.y + tileSize + margin : min.y - margin, 1.0f));
					box.Min = glm::min(box.Min, point);
					box.Max = glm::max(box.Max, point);
				}
				if (frustum.IsBoxVisible(box))
					tiles.push_back({ distance, glm::ivec4(cell, 0, stride) });
			};
		const glm::ivec2 first = glm::ivec2(glm::floor((glm::vec2(local.x, local.z) - reach) / (4.0f * TileSize)));
		const glm::ivec2 last = glm::ivec2(glm::floor((glm::vec2(local.x, local.z) + reach) / (4.0f * TileSize)));
		for (int32_t z = first.y; z <= last.y; z++)
		{
			for (int32_t x = first.x; x <= last.x; x++)
				visit(visit, glm::ivec2(x, z) * 4, 4);
		}
		std::ranges::sort(tiles, {}, [](const auto& tile) { return tile.first; });
		if (tiles.size() > MaxTiles)
			LUX_CORE_WARN_TAG("Grass", "{} tiles in view, drawing the nearest {}", tiles.size(), MaxTiles);
		m_TileCount = (uint32_t)std::min<size_t>(tiles.size(), MaxTiles);
		if (m_TileCount == 0)
			return;

		std::array<DrawIndexedIndirectCommand, MaxTiles> arguments{};
		for (uint32_t slot = 0; slot < m_TileCount; slot++)
		{
			const bool close = tiles[slot].second.w == 1;
			arguments[slot].IndexCount = close ? c_BladeIndices : c_FarBladeIndices;
			arguments[slot].FirstIndex = close ? 0 : c_BladeIndices;
			arguments[slot].FirstInstance = slot * BladesPerTile;
		}
		m_Arguments->SetData(commandBuffer, arguments.data(), m_TileCount * sizeof(DrawIndexedIndirectCommand));

		Ref<PipelineCompute> pipeline = m_GeneratePass->GetPipeline();
		Renderer::BeginComputePass(commandBuffer, m_GeneratePass);
		// Last frame's draws may still be reading the blades.
		pipeline->BufferMemoryBarrier(commandBuffer, m_Blades, PipelineStage::VertexShader, ResourceAccessFlags::ShaderRead,
			PipelineStage::ComputeShader, ResourceAccessFlags::ShaderWrite);
		for (uint32_t slot = 0; slot < m_TileCount; slot++)
		{
			glm::ivec4 cell = tiles[slot].second;
			cell.z = (int32_t)slot;
			Renderer::DispatchCompute(commandBuffer, m_GeneratePass, nullptr, { BladesPerSide / 8, BladesPerSide / 8, 1 }, Buffer(&cell, sizeof(cell)));
		}
		pipeline->BufferMemoryBarrier(commandBuffer, m_Blades, PipelineStage::ComputeShader, ResourceAccessFlags::ShaderWrite,
			PipelineStage::VertexShader, ResourceAccessFlags::ShaderRead);
		pipeline->BufferMemoryBarrier(commandBuffer, m_Arguments, PipelineStage::ComputeShader, ResourceAccessFlags::ShaderWrite,
			PipelineStage::DrawIndirect, ResourceAccessFlags::IndirectCommandRead);
		Renderer::EndComputePass(commandBuffer, m_GeneratePass);
	}

	void GrassRenderer::CreateShadowPasses(const std::array<PipelineSpecification, ShadowCascades>& map,
		const std::array<PipelineSpecification, ShadowCascades>& cache, const Ref<UniformBufferSet>& shadowData)
	{
		constexpr uint32_t quads = 32;
		std::vector<uint32_t> indices;
		indices.reserve(quads * quads * 6);
		for (uint32_t z = 0; z < quads; z++)
		{
			for (uint32_t x = 0; x < quads; x++)
			{
				const uint32_t v = z * (quads + 1) + x;
				indices.insert(indices.end(), { v, v + quads + 1, v + 1, v + 1, v + quads + 1, v + quads + 2 });
			}
		}
		m_ShadowIndices = IndexBuffer::Create(Buffer(indices.data(), indices.size() * sizeof(uint32_t)));

		for (uint32_t index = 0; index < ShadowCascades * 2; index++)
		{
			const uint32_t cascade = index % ShadowCascades;
			PipelineSpecification spec = index < ShadowCascades ? map[cascade] : cache[cascade];
			FramebufferSpecification target = spec.TargetFramebuffer->GetSpecification();
			target.ClearDepthOnLoad = false; // drawn over the casters already there
			spec.TargetFramebuffer = Framebuffer::Create(target);
			spec.DebugName = "GrassShadow";
			spec.Shader = Renderer::GetShaderLibrary()->Get("GrassShadow");
			spec.Layout = {};
			spec.BackfaceCulling = false;
			RenderPassSpecification passSpec;
			passSpec.DebugName = "GrassShadowPass";
			passSpec.Pipeline = Pipeline::Create(spec);
			Ref<RenderPass> pass = RenderPass::Create(passSpec);
			pass->SetInput("ShadowData", shadowData);
			pass->SetInput("GrassParams", m_Params);
			pass->SetInput("u_GrassHeights", Renderer::GetWhiteTexture());
			pass->SetInput("u_GrassMask", Renderer::GetWhiteTexture());
			pass->SetInput("r_PointSampler", Renderer::GetPointSampler());
			pass->SetInput("r_LinearSampler", Renderer::GetClampSampler());
			LUX_CORE_VERIFY(pass->Validate());
			pass->Bake();
			m_ShadowPasses[index] = pass;
		}
	}

	void GrassRenderer::DrawShadows(const Ref<RenderCommandBuffer>& commandBuffer, uint32_t cascade, bool cache)
	{
		const Ref<RenderPass>& pass = m_ShadowPasses[cascade + (cache ? ShadowCascades : 0)];
		if (!pass || !m_ShadowKey)
			return;

		const glm::ivec4 patch(m_ShadowTile, (int32_t)cascade, (int32_t)ShadowTiles);
		Renderer::BeginRenderPass(commandBuffer, pass, /*explicitClear=*/false);
		Renderer::Submit([commandBuffer = commandBuffer, vertices = m_Vertices, indices = m_ShadowIndices, patch]() mutable
			{
				Renderer::IndexedDraw draw;
				draw.Vertices = vertices.Raw();
				draw.Indices = indices.Raw();
				draw.IndexCount = indices->GetCount();
				draw.InstanceCount = ShadowTiles * ShadowTiles;
				draw.Constants = &patch;
				draw.ConstantsSize = sizeof(patch);
				Renderer::RT_DrawIndexed(*commandBuffer, draw);
			});
		Renderer::EndRenderPass(commandBuffer);
	}

	void GrassRenderer::Draw(const Ref<RenderCommandBuffer>& commandBuffer)
	{
		if (m_TileCount == 0)
			return;

		Renderer::BeginRenderPass(commandBuffer, m_DrawPass);
		Renderer::Submit([commandBuffer = commandBuffer, vertices = m_Vertices, indices = m_Indices, arguments = m_Arguments, tiles = m_TileCount]() mutable
			{
				Renderer::IndexedDraw draw;
				draw.Vertices = vertices.Raw();
				draw.Indices = indices.Raw();
				draw.IndirectArguments = arguments.Raw();
				draw.IndirectCount = tiles;
				Renderer::RT_DrawIndexed(*commandBuffer, draw);
			});
		Renderer::EndRenderPass(commandBuffer);
	}

}

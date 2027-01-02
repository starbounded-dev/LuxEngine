// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "GrassRenderer.h"

#include "Lux/Asset/AssetManager.h"
#include "Lux/Core/Hash.h"
#include "Lux/Renderer/GrassOcclusion.h"
#include "Lux/Renderer/MaterialAsset.h"
#include "Lux/Renderer/Renderer.h"

#include <glm/gtc/matrix_transform.hpp>

namespace Lux {

	namespace {

		// GrassCommon.glslh's GrassParams.
		struct GrassParams
		{
			glm::mat4 Model;
			glm::vec4 Terrain;
			glm::vec4 CameraRange;
			glm::vec4 BladeShape;
			glm::vec4 Trails;
			glm::vec4 View;
			std::array<GrassTypeData, 4> Types;
		};
		static_assert(sizeof(GrassTypeData) == 8 * sizeof(glm::vec4));

		constexpr float TrailTileSize = 64 * 0.125f; // a tile of GrassTracks
		constexpr const char* c_DetailNames[] = { "u_BladeDetail0", "u_BladeDetail1", "u_BladeDetail2", "u_BladeDetail3" };
		constexpr uint32_t c_BladeBytes = 16 * sizeof(float);
		constexpr uint32_t c_BladeIndices = 39; // 15 vertices, 13 triangles
		constexpr uint32_t c_FarBladeIndices = 15; // 7 vertices, 5 triangles, after the near ones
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
		// The first two blade triangles double as the plant card. Its pipeline fetches
		// four 28-byte vertices, even though the shader derives corners from the index.
		const std::array<float, 28> vertices{};
		m_Vertices = VertexBuffer::Create(Buffer(vertices.data(), sizeof(vertices)));

		ComputePassSpecification generateSpec;
		generateSpec.DebugName = "GrassGenerate";
		generateSpec.Pipeline = PipelineCompute::Create(Renderer::GetShaderLibrary()->Get("GrassGenerate"));
		m_GeneratePass = ComputePass::Create(generateSpec);
		m_GeneratePass->SetInput("Camera", camera);
		m_GeneratePass->SetInput("RendererData", rendererData);
		m_GeneratePass->SetInput("GrassParams", m_Params);
		m_GeneratePass->SetInput("GrassBlades", m_Blades);
		{
			const std::vector<uint8_t> empty((size_t)GrassTracks::WindowTiles * GrassTracks::WindowTiles * sizeof(GrassTracks::Tile));
			StorageBufferSpecification trails;
			trails.DebugName = "Grass tracks";
			m_Trails = StorageBuffer::Create((uint32_t)empty.size(), trails, empty.data());
			m_TrailSlots.resize((size_t)GrassTracks::WindowTiles * GrassTracks::WindowTiles);
		}
		m_GeneratePass->SetInput("GrassTrails", m_Trails);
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
		m_Camera = camera;
		m_RendererData = rendererData;

		// Bake a small linear vein and roughness map once. Mips average the fine ribs at distance.
		TextureSpecification detail;
		detail.DebugName = "Blade detail";
		detail.Width = 64;
		detail.Height = 128;
		detail.GenerateMips = true;
		detail.SamplerWrap = TextureWrap::Clamp;
		std::array<uint8_t, 64 * 128 * 4> pixels{};
		for (uint32_t y = 0; y < detail.Height; ++y)
		{
			for (uint32_t x = 0; x < detail.Width; ++x)
			{
				const float side = std::abs((x + 0.5f) / 32.0f - 1.0f);
				const float rib = std::exp(-60.0f * side * side);
				const float vein = std::cos(31.4f * side - 0.05f * y);
				const uint32_t offset = (y * detail.Width + x) * 4;
				pixels[offset] = (uint8_t)(118 + 85 * rib + 20 * vein);
				pixels[offset + 1] = (uint8_t)(126 + 90 * side - 45 * rib - 14 * vein);
				pixels[offset + 3] = 255;
			}
		}
		m_BladeDetail = Texture2D::Create(detail, Buffer(pixels.data(), pixels.size()));
		m_DrawPass->SetInput("Camera", camera);
		m_DrawPass->SetInput("RendererData", rendererData);
		m_DrawPass->SetInput("GrassParams", m_Params);
		m_DrawPass->SetInput("GrassBlades", m_Blades);
		for (const char* name : c_DetailNames)
			m_DrawPass->SetInput(name, m_BladeDetail);
		m_DrawPass->SetInput("r_LinearSampler", Renderer::GetClampSampler());
		LUX_CORE_VERIFY(m_DrawPass->Validate());
		m_DrawPass->Bake();

		// The types' meshes: placed by compute, drawn into the same images.
		bufferSpec.DebugName = "GrassProps";
		bufferSpec.DrawIndirect = false;
		m_Props = StorageBuffer::Create(8 * 8192 * 8 * sizeof(float), bufferSpec);
		bufferSpec.DebugName = "GrassPropArguments";
		bufferSpec.DrawIndirect = true;
		m_PropArguments = StorageBuffer::Create(8 * 4 * sizeof(DrawIndexedIndirectCommand), bufferSpec);

		ComputePassSpecification propSpec;
		propSpec.DebugName = "GrassProps";
		propSpec.Pipeline = PipelineCompute::Create(Renderer::GetShaderLibrary()->Get("GrassProps"));
		m_PropGeneratePass = ComputePass::Create(propSpec);
		m_PropGeneratePass->SetInput("Camera", camera);
		m_PropGeneratePass->SetInput("GrassParams", m_Params);
		m_PropGeneratePass->SetInput("GrassTrails", m_Trails);
		m_PropGeneratePass->SetInput("GrassPropInstances", m_Props);
		m_PropGeneratePass->SetInput("GrassPropArguments", m_PropArguments);
		m_PropGeneratePass->SetInput("u_GrassHeights", Renderer::GetWhiteTexture());
		m_PropGeneratePass->SetInput("u_GrassMask", Renderer::GetWhiteTexture());
		m_PropGeneratePass->SetInput("r_PointSampler", Renderer::GetPointSampler());
		m_PropGeneratePass->SetInput("r_LinearSampler", Renderer::GetClampSampler());
		LUX_CORE_VERIFY(m_PropGeneratePass->Validate());
		m_PropGeneratePass->Bake();

		pipelineSpec.DebugName = "GrassProp";
		pipelineSpec.Shader = Renderer::GetShaderLibrary()->Get("GrassProp");
		pipelineSpec.Layout = {
			{ ShaderDataType::Float3, "a_Position" },
			{ ShaderDataType::Short4N, "a_QTangent" },
			{ ShaderDataType::Float2, "a_TexCoord" }
		};
		passSpec.DebugName = "GrassPropPass";
		passSpec.Pipeline = Pipeline::Create(pipelineSpec);
		m_PropPass = RenderPass::Create(passSpec);
		m_PropPass->SetInput("Camera", camera);
		m_PropPass->SetInput("RendererData", rendererData);
		m_PropPass->SetInput("GrassParams", m_Params);
		m_PropPass->SetInput("GrassPropInstances", m_Props);
		m_PropPass->SetInput("r_LinearSampler", Renderer::GetClampSampler());
		LUX_CORE_VERIFY(m_PropPass->Validate());
		m_PropPass->Bake();
	}

	namespace {
		constexpr uint32_t c_PropsPerType = 8192; // GRASS_PROPS_PER_TYPE
		constexpr uint32_t c_PropParts = 4;       // submeshes a mesh may have
		constexpr float c_PropReach = 96.0f;      // GRASS_PROP_REACH
	}

	void GrassRenderer::GenerateProps(const Ref<RenderCommandBuffer>& commandBuffer, const SceneGrassField& field, const glm::vec2& camera, float scale)
	{
		std::array<DrawIndexedIndirectCommand, 8 * c_PropParts> arguments{};
		std::array<glm::ivec4, 4> spots{};
		std::array<uint32_t, 4> groups{};
		for (uint32_t type = 0; type < 4; type++)
		{
			const Ref<StaticMesh>& mesh = field.Meshes[type];
			const float density = field.Types[type].Shape.w;
			if (!mesh || density <= 0.0f || field.Types[type].Surface.w <= 0.0f)
				continue;
			Ref<MeshSource> source = AssetManager::GetAsset<MeshSource>(mesh->GetMeshSource());
			if (!source || !source->GetVertexBuffer() || !source->GetIndexBuffer())
				continue;

			// The second bank uses one camera-facing cutout per material. Keep the
			// full mesh if a part lacks a texture, including during streaming.
			bool cards = true;
			const size_t firstDraw = m_PropDraws.size();
			uint32_t parts = 0;
			for (uint32_t index : mesh->GetSubmeshes())
			{
				if (parts == c_PropParts || index >= source->GetSubmeshes().size())
					break;
				const Submesh& submesh = source->GetSubmeshes()[index];
				const Ref<MaterialTable> table = mesh->GetMaterials();
				AssetHandle handle = 0;
				if (table && table->HasMaterial(submesh.MaterialIndex))
					handle = table->GetMaterial(submesh.MaterialIndex);
				else if (submesh.MaterialIndex < source->GetMaterials().size())
					handle = source->GetMaterials()[submesh.MaterialIndex];
				Ref<MaterialAsset> look = handle ? AssetManager::GetAsset<MaterialAsset>(handle) : nullptr;

				auto& [material, shadow] = m_PropMaterials[(uint64_t)mesh->Handle * 31 + submesh.MaterialIndex];
				if (!material)
				{
					material = Material::Create(Renderer::GetShaderLibrary()->Get("GrassProp"), "GrassProp");
					shadow = Material::Create(Renderer::GetShaderLibrary()->Get("GrassPropShadow"), "GrassPropShadow");
				}
				const AssetHandle map = look ? look->GetAlbedoMapHandle() : AssetHandle(0); // the material samples through the bindless table, which this pass does not use
				Ref<Texture2D> albedo = map ? AssetManager::GetAsset<Texture2D>(map) : nullptr;
				material->Set("u_PropAlbedo", albedo ? albedo : Renderer::GetWhiteTexture());
				const AssetHandle normalHandle = look && look->IsUsingNormalMap() ? look->GetNormalMapHandle() : AssetHandle(0);
				const AssetHandle roughnessHandle = look ? look->GetRoughnessMapHandle() : AssetHandle(0);
				Ref<Texture2D> normal = normalHandle ? AssetManager::GetAsset<Texture2D>(normalHandle) : nullptr;
				Ref<Texture2D> roughness = roughnessHandle ? AssetManager::GetAsset<Texture2D>(roughnessHandle) : nullptr;
				material->Set("u_PropNormal", normal ? normal : Renderer::GetWhiteTexture());
				material->Set("u_PropRoughness", roughness ? roughness : Renderer::GetWhiteTexture());
				shadow->Set("u_PropAlbedo", albedo ? albedo : Renderer::GetWhiteTexture());

				const uint32_t slot = type * c_PropParts + parts++;
				arguments[slot].IndexCount = submesh.IndexCount;
				arguments[slot].FirstIndex = submesh.BaseIndex;
				arguments[slot].VertexOffset = (int32_t)submesh.BaseVertex;
				arguments[slot].FirstInstance = type * c_PropsPerType;
				m_PropDraws.push_back({ source->GetVertexBuffer(), source->GetIndexBuffer(), material, shadow, submesh.Transform,
					glm::vec4(look ? look->GetAlbedoColor() : glm::vec3(0.8f), (normal ? 1.0f : -1.0f) * (look ? std::max(0.045f, look->GetRoughness()) : 0.7f)), slot });

				const glm::vec3 centre = glm::vec3(submesh.Transform * glm::vec4((submesh.BoundingBox.Min + submesh.BoundingBox.Max) * 0.5f, 1.0f));
				const glm::vec3 extent = (submesh.BoundingBox.Max - submesh.BoundingBox.Min) * 0.5f;
				const glm::vec3 radius = glm::abs(glm::vec3(submesh.Transform[0])) * extent.x
					+ glm::abs(glm::vec3(submesh.Transform[1])) * extent.y + glm::abs(glm::vec3(submesh.Transform[2])) * extent.z;
				const float width = std::max(radius.x, radius.z);
				if (!albedo || width <= 0.0f || radius.y <= 0.0f)
					cards = false;
				const uint32_t card = slot + 4 * c_PropParts;
				arguments[card].IndexCount = 6;
				arguments[card].FirstInstance = (type + 4) * c_PropsPerType;
				// A zero homogeneous component distinguishes the card from an affine mesh transform.
				glm::mat4 bounds(0.0f);
				bounds[0] = glm::vec4(centre, width);
				bounds[1].x = radius.y;
				const glm::vec4 color = m_PropDraws.back().Color;
				m_PropDraws.push_back({ m_Vertices, m_Indices, material, shadow, bounds, color, card });
			}
			if (!parts)
				continue;
			if (!cards)
			{
				for (size_t i = 0; i < parts; ++i)
					m_PropDraws[firstDraw + i] = m_PropDraws[firstDraw + 2 * i];
				m_PropDraws.resize(firstDraw + parts);
			}
			// shortcut: at most 1024 lattice cells a side and 8192 instances a type; denser or farther needs tiles.
			const float spacing = 1.0f / std::sqrt(density);
			const float reach = c_PropReach / scale;
			const uint32_t cells = std::min((uint32_t)std::ceil(2.0f * reach / spacing), 1024u);
			spots[type] = { glm::ivec2(glm::floor((camera - reach) / spacing)), (int)type, cards ? (int)parts : -(int)parts };
			groups[type] = (cells + 7) / 8;
		}
		if (m_PropDraws.empty())
			return;

		m_PropArguments->SetData(commandBuffer, arguments.data(), sizeof(arguments));
		Ref<PipelineCompute> pipeline = m_PropGeneratePass->GetPipeline();
		Renderer::BeginComputePass(commandBuffer, m_PropGeneratePass);
		pipeline->BufferMemoryBarrier(commandBuffer, m_Props, PipelineStage::VertexShader, ResourceAccessFlags::ShaderRead,
			PipelineStage::ComputeShader, ResourceAccessFlags::ShaderWrite);
		for (uint32_t type = 0; type < 4; type++)
		{
			if (groups[type])
				Renderer::DispatchCompute(commandBuffer, m_PropGeneratePass, nullptr, { groups[type], groups[type], 1 }, Buffer(&spots[type], sizeof(glm::ivec4)));
		}
		pipeline->BufferMemoryBarrier(commandBuffer, m_Props, PipelineStage::ComputeShader, ResourceAccessFlags::ShaderWrite,
			PipelineStage::VertexShader, ResourceAccessFlags::ShaderRead);
		pipeline->BufferMemoryBarrier(commandBuffer, m_PropArguments, PipelineStage::ComputeShader, ResourceAccessFlags::ShaderWrite,
			PipelineStage::DrawIndirect, ResourceAccessFlags::IndirectCommandRead);
		Renderer::EndComputePass(commandBuffer, m_PropGeneratePass);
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

		Renderer::Submit([props = m_PropGeneratePass, pass = m_GeneratePass, shadows = m_ShadowPasses, heights = m_Heights, weights]() mutable
			{
				pass->SetInput("u_GrassHeights", heights);
				pass->SetInput("u_GrassMask", weights);
				props->SetInput("u_GrassHeights", heights);
				props->SetInput("u_GrassMask", weights);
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

	void GrassRenderer::Generate(const Ref<RenderCommandBuffer>& commandBuffer, const SceneGrassField& field, const Frustum& frustum, const glm::vec3& cameraPosition,
		uint32_t viewportHeight, bool showTiles)
	{
		m_TileCount = 0;
		m_ShadowTileCount = 0;
		m_ShadowKey = 0;
		m_PropDraws.clear();
		const Ref<Terrain>& terrain = field.Terrain;
		if (!terrain || !UpdateTerrain(terrain))
			return;

		const glm::vec3 local = glm::vec3(glm::inverse(field.Transform) * glm::vec4(cameraPosition, 1.0f));
		// Uploaded even when no tile is in view: the shadows are still drawn then.
		GrassParams params;
		params.Model = field.Transform;
		params.Terrain = { terrain->GetSize(), terrain->GetSpacing(), (float)terrain->GetResolution(), 0.0f };
		params.CameraRange = { cameraPosition, Distance };
		params.BladeShape = { LevelRange, (float)(Levels - 1), TileSize, (float)BladesPerSide };
		params.View = { (float)viewportHeight, showTiles ? 1.0f : 0.0f, local.x, local.z };
		params.Types = field.Types;
		m_BladeDetails = field.BladeDetails;
		const glm::ivec2 trails = glm::ivec2(glm::floor(glm::vec2(local.x, local.z) / TrailTileSize)) - GrassTracks::WindowTiles / 2;
		params.Trails = { (float)trails.x, (float)trails.y, field.Time, field.Tracks ? 1.0f : 0.0f };
		UpdateTrails(commandBuffer, field.Tracks.Raw(), trails);
		Renderer::Submit([commandBuffer = commandBuffer, set = m_Params, params]() mutable { set->RT_Get()->RT_SetData(commandBuffer, &params, sizeof(params)); });

		m_ShadowTile = glm::ivec2(glm::floor(glm::vec2(local.x, local.z) / TileSize + 0.5f)) - (int32_t)ShadowTiles / 2;
		m_ShadowKey = 1;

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
			tallest = std::max(tallest, 1.24f * type.Size.x * (1.0f + type.Size.y) * (1.0f + type.Shape.x));
			pull = std::max(pull, type.Clump.x * type.Clump.y * 1.5f);
		}
		if (tallest <= 0.0f)
			return;
		const float margin = pull + tallest + 2.0f; // 2 m: how far a far level's blade is placed from its lattice point
		std::vector<std::pair<float, glm::ivec4>> tiles;
		// A quadtree around the camera: the widest tiles, split where a finer level reaches (nearer than twice their size).
		auto visit = [&](auto&& self, glm::ivec2 cell, int32_t stride) -> void
			{
				const float tileSize = TileSize * stride;
				const glm::vec2 min = glm::vec2(cell) * TileSize;
				const glm::vec2 nearest = glm::clamp(glm::vec2(local.x, local.z), min, min + tileSize);
				const float distance = glm::distance(nearest, glm::vec2(local.x, local.z));
				if (distance > reach || min.x >= half || min.y >= half || min.x + tileSize <= -half || min.y + tileSize <= -half)
					return;
				if (stride > 1 && distance < 2.0f * tileSize / scale)
				{
					for (int child = 0; child < 4; child++)
						self(self, cell + glm::ivec2(child & 1, child >> 1) * (stride / 2), stride / 2);
					return;
				}

				float low = std::numeric_limits<float>::max(), high = std::numeric_limits<float>::lowest();
				// Wide tiles look at every few samples: their box only has to hold the ground roughly.
				const int32_t skip = std::max(stride / 4, 1);
				const int32_t lastSample = (int32_t)terrain->GetResolution() - 1;
				for (int32_t j = std::max((int32_t)((min.y - margin + half) / spacing), 0); j <= std::min((int32_t)std::ceil((min.y + tileSize + margin + half) / spacing), lastSample); j += skip)
				{
					for (int32_t i = std::max((int32_t)((min.x - margin + half) / spacing), 0); i <= std::min((int32_t)std::ceil((min.x + tileSize + margin + half) / spacing), lastSample); i += skip)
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
				if (!frustum.IsBoxVisible(box))
					return;
				// Hidden when the ground covers every point across its top, 4 m apart.
				const int32_t points = 2 * stride;
				const float step = (tileSize + 2.0f * margin) / points;
				bool seen = stride > 4; // shortcut: hills only hide tiles up to 20 m wide; wider ones cost more to test than to draw
				for (int32_t j = 0; j <= points && !seen; j++)
				{
					for (int32_t i = 0; i <= points && !seen; i++)
					{
						const glm::vec2 at = min - margin + glm::vec2(i, j) * step;
						float ground = high;
						terrain->GetHeight(at.x, at.y, ground);
						seen = !TerrainHides(*terrain, local, { at.x, ground + tallest, at.y });
					}
				}
				if (seen)
					tiles.push_back({ distance, glm::ivec4(cell, 0, stride) });
			};
		constexpr int32_t Widest = 1 << (Levels - 1);
		const glm::ivec2 first = glm::ivec2(glm::floor((glm::vec2(local.x, local.z) - reach) / (Widest * TileSize)));
		const glm::ivec2 last = glm::ivec2(glm::floor((glm::vec2(local.x, local.z) + reach) / (Widest * TileSize)));
		for (int32_t z = first.y; z <= last.y; z++)
		{
			for (int32_t x = first.x; x <= last.x; x++)
				visit(visit, glm::ivec2(x, z) * Widest, Widest);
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
			if (tiles[slot].first * scale < BladeShadowDistance + margin * scale)
				++m_ShadowTileCount;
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

		GenerateProps(commandBuffer, field, glm::vec2(local.x, local.z), scale);
	}

	void GrassRenderer::UpdateTrails(const Ref<RenderCommandBuffer>& commandBuffer, const GrassTracks* tracks, glm::ivec2 first)
	{
		static const GrassTracks::Tile c_Empty{};
		constexpr int32_t window = GrassTracks::WindowTiles;
		for (int32_t y = 0; y < window; y++)
		{
			for (int32_t x = 0; x < window; x++)
			{
				// Each tile has one slot, wherever the window is: only new and changed tiles are written.
				const glm::ivec2 tile = first + glm::ivec2((x - first.x) & (window - 1), (y - first.y) & (window - 1));
				const GrassTracks::Entry* entry = tracks ? tracks->Find(tile) : nullptr;
				TrailSlot& slot = m_TrailSlots[(size_t)y * window + x];
				const uint64_t revision = entry ? entry->Revision : 0;
				if (revision == slot.Revision && (!revision || tile == slot.Tile))
					continue;
				m_Trails->SetData(commandBuffer, entry ? entry->Cells.data() : c_Empty.data(), sizeof(GrassTracks::Tile),
					(uint32_t)((size_t)(y * window + x) * sizeof(GrassTracks::Tile)));
				slot = { tile, revision };
			}
		}
	}

	void GrassRenderer::CreateShadowPasses(const std::array<PipelineSpecification, ShadowCascades>& map,
		const Ref<UniformBufferSet>& shadowData)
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

		for (uint32_t index = 0; index < ShadowCascades; index++)
		{
			const uint32_t cascade = index % ShadowCascades;
			PipelineSpecification spec = map[cascade];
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
			pass->SetInput("Camera", m_Camera);
			pass->SetInput("RendererData", m_RendererData);
			pass->SetInput("GrassParams", m_Params);
			pass->SetInput("GrassBlades", m_Blades);
			pass->SetInput("GrassTrails", m_Trails);
			pass->SetInput("u_GrassHeights", Renderer::GetWhiteTexture());
			pass->SetInput("u_GrassMask", Renderer::GetWhiteTexture());
			pass->SetInput("r_PointSampler", Renderer::GetPointSampler());
			pass->SetInput("r_LinearSampler", Renderer::GetClampSampler());
			LUX_CORE_VERIFY(pass->Validate());
			pass->Bake();
			m_ShadowPasses[index] = pass;

			spec.DebugName = "GrassPropShadow";
			spec.Shader = Renderer::GetShaderLibrary()->Get("GrassPropShadow");
			spec.Layout = {
				{ ShaderDataType::Float3, "a_Position" },
				{ ShaderDataType::Short4N, "a_QTangent" },
				{ ShaderDataType::Float2, "a_TexCoord" }
			};
			passSpec.DebugName = "GrassPropShadowPass";
			passSpec.Pipeline = Pipeline::Create(spec);
			pass = RenderPass::Create(passSpec);
			pass->SetInput("ShadowData", shadowData);
			pass->SetInput("RendererData", m_RendererData);
			pass->SetInput("GrassParams", m_Params);
			pass->SetInput("GrassPropInstances", m_Props);
			pass->SetInput("r_LinearSampler", Renderer::GetClampSampler());
			LUX_CORE_VERIFY(pass->Validate());
			pass->Bake();
			m_PropShadowPasses[index] = pass;
		}
	}

	void GrassRenderer::DrawShadows(const Ref<RenderCommandBuffer>& commandBuffer, uint32_t cascade)
	{
		const Ref<RenderPass>& pass = m_ShadowPasses[cascade];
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
		if (m_ShadowTileCount)
		{
			Renderer::Submit([commandBuffer = commandBuffer, vertices = m_Vertices, indices = m_Indices, arguments = m_Arguments,
				tiles = m_ShadowTileCount, cascade]() mutable
				{
					glm::ivec4 blades(0, 0, (int32_t)cascade, 0);
					Renderer::IndexedDraw draw;
					draw.Vertices = vertices.Raw();
					draw.Indices = indices.Raw();
					draw.IndirectArguments = arguments.Raw();
					draw.IndirectCount = tiles;
					draw.Constants = &blades;
					draw.ConstantsSize = sizeof(blades);
					Renderer::RT_DrawIndexed(*commandBuffer, draw);
				});
		}
		Renderer::EndRenderPass(commandBuffer);

		if (m_PropDraws.empty())
			return;
		const Ref<RenderPass>& props = m_PropShadowPasses[cascade];
		Renderer::BeginRenderPass(commandBuffer, props, /*explicitClear=*/false);
		SubmitProps(commandBuffer, props, (int32_t)cascade);
		Renderer::EndRenderPass(commandBuffer);
	}

	void GrassRenderer::SubmitProps(const Ref<RenderCommandBuffer>& commandBuffer, const Ref<RenderPass>& pass, int32_t cascade)
	{
		// Both depth passes only bind the albedo cutout, with the same set 0 and push constants.
		const bool depthOnly = pass != m_PropPass;
		Renderer::Submit([commandBuffer = commandBuffer, pass = pass, cascade, depthOnly, arguments = m_PropArguments, draws = m_PropDraws]() mutable
			{
				for (PropDraw& prop : draws)
				{
					struct { glm::mat4 Local; glm::vec4 Color; } constants{ prop.Local, cascade < 0 ? prop.Color : glm::vec4((float)cascade) };
					Renderer::IndexedDraw draw;
					draw.MaterialSet = Renderer::RT_GetMaterialDescriptorSet(pass->GetPipeline()->GetShader(),
						(depthOnly ? prop.ShadowMaterial : prop.Material).Raw());
					draw.Vertices = prop.Vertices.Raw();
					draw.Indices = prop.Indices.Raw();
					draw.Constants = &constants;
					draw.ConstantsSize = sizeof(constants);
					draw.IndirectArguments = arguments.Raw();
					draw.IndirectOffset = prop.Argument * sizeof(DrawIndexedIndirectCommand);
					draw.IndirectCount = 1;
					Renderer::RT_DrawIndexed(*commandBuffer, draw);
				}
			});
	}

	void GrassRenderer::DrawBlades(const Ref<RenderCommandBuffer>& commandBuffer, const Ref<RenderPass>& pass)
	{
		if (pass == m_DrawPass)
		{
			Renderer::Submit([pass = pass, details = m_BladeDetails, fallback = m_BladeDetail]() mutable
				{
					for (size_t i = 0; i < details.size(); ++i)
						pass->SetInput(c_DetailNames[i], details[i] ? details[i] : fallback);
				});
		}
		Renderer::BeginRenderPass(commandBuffer, pass);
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

	void GrassRenderer::Draw(const Ref<RenderCommandBuffer>& commandBuffer)
	{
		if (m_TileCount == 0)
			return;

		DrawBlades(commandBuffer, m_DrawPass);
		if (m_PropDraws.empty())
			return;
		Renderer::BeginRenderPass(commandBuffer, m_PropPass);
		SubmitProps(commandBuffer, m_PropPass, -1);
		Renderer::EndRenderPass(commandBuffer);
	}

	void GrassRenderer::DrawDepth(const Ref<RenderCommandBuffer>& commandBuffer, const Ref<Framebuffer>& visibility,
		Ref<RenderPass>& blades, Ref<RenderPass>& props, std::tuple<const void*, uint32_t, uint32_t, uint32_t>& key, const char* debugName)
	{
		if (m_TileCount == 0)
			return;

		const FramebufferSpecification& source = visibility->GetSpecification();
		const Ref<Image2D> depth = visibility->GetDepthImage();
		const std::tuple next{ (const void*)depth.Raw(), source.Width, source.Height, source.Samples };
		if (next != key)
		{
			key = next;
			FramebufferSpecification target = source;
			target.ExistingImages[0] = depth;
			target.ClearDepthOnLoad = false;
			for (auto& attachment : target.Attachments.Attachments)
				attachment.LoadOp = AttachmentLoadOp::Load;
			target.DebugName = debugName;
			const Ref<Framebuffer> framebuffer = Framebuffer::Create(target);

			const auto create = [&](const Ref<RenderPass>& like, const char* name)
				{
					PipelineSpecification spec = like->GetPipeline()->GetSpecification();
					spec.DebugName = name;
					spec.Shader = Renderer::GetShaderLibrary()->Get(name);
					spec.TargetFramebuffer = framebuffer;
					RenderPassSpecification passSpec;
					passSpec.DebugName = name;
					passSpec.Pipeline = Pipeline::Create(spec);
					Ref<RenderPass> pass = RenderPass::Create(passSpec);
					pass->SetInput("Camera", m_Camera);
					pass->SetInput("RendererData", m_RendererData);
					pass->SetInput("GrassParams", m_Params);
					return pass;
				};
			blades = create(m_DrawPass, "GrassVisibility");
			blades->SetInput("GrassBlades", m_Blades);
			props = create(m_PropPass, "GrassPropVisibility");
			props->SetInput("GrassPropInstances", m_Props);
			props->SetInput("r_LinearSampler", Renderer::GetClampSampler());
			for (Ref<RenderPass> pass : { blades, props })
			{
				LUX_CORE_VERIFY(pass->Validate());
				pass->Bake();
			}
		}

		DrawBlades(commandBuffer, blades);
		if (m_PropDraws.empty())
			return;
		Renderer::BeginRenderPass(commandBuffer, props);
		SubmitProps(commandBuffer, props, -1);
		Renderer::EndRenderPass(commandBuffer);
	}

	void GrassRenderer::DrawVisibility(const Ref<RenderCommandBuffer>& commandBuffer, const Ref<Framebuffer>& visibility)
	{
		DrawDepth(commandBuffer, visibility, m_VisibilityPass, m_PropVisibilityPass, m_VisibilityKey, "GrassVisibility");
	}

	void GrassRenderer::DrawPreDepth(const Ref<RenderCommandBuffer>& commandBuffer, const Ref<Framebuffer>& preDepth)
	{
		DrawDepth(commandBuffer, preDepth, m_PreDepthPass, m_PropPreDepthPass, m_PreDepthKey, "GrassPreDepth");
	}

	void GrassRenderer::PrepareRayTracing(const SceneGrassField& field, const glm::vec3& cameraPosition)
	{
		const Ref<Terrain>& terrain = field.Terrain;
		if (!terrain || m_TileCount == 0)
		{
			m_RayTracingBlades = nullptr;
			m_RayTracingPlants.clear();
			m_RayTracingKey = 0;
			return;
		}

		const glm::vec3 local = glm::vec3(glm::inverse(field.Transform) * glm::vec4(cameraPosition, 1.0f));
		WordHasher64 hasher;
		hasher.AddValue(glm::ivec2(glm::floor(glm::vec2(local.x, local.z) / 2.0f)));
		hasher.AddValue(terrain->GetHeightRevision());
		hasher.AddValue(terrain->GetWeightRevision());
		hasher.AddValue(m_TileCount);
		for (uint32_t type = 0; type < 4; type++)
		{
			hasher.AddValue(field.Types[type].Surface.w);
			hasher.AddValue(field.Meshes[type] ? field.Meshes[type]->Handle : AssetHandle(0));
		}
		const uint64_t key = hasher.Get();
		if (key == m_RayTracingKey && m_RayTracingBlades)
			return;
		m_RayTracingKey = key;
		m_RayTracingPlants.clear();

		glm::vec3 albedo{ 0.0f };
		float albedoWeight = 0.0f;
		for (const GrassTypeData& type : field.Types)
		{
			if (type.Surface.w <= 0.0f)
				continue;
			albedo += glm::vec3(type.TipColor);
			albedoWeight += 1.0f;
		}
		if (albedoWeight > 0.0f)
			m_RayTracingAlbedo = albedo / albedoWeight;

		constexpr float c_BladeReach = 48.0f;
		constexpr float c_BladeSpacing = 0.28f;
		constexpr uint32_t c_MaxBlades = 12000;
		struct BladeSite
		{
			float Dist2 = 0.0f;
			glm::vec2 At{ 0.0f };
			uint32_t Hash = 0;
			uint32_t Kind = 0;
			float Ground = 0.0f;
		};
		std::vector<BladeSite> bladeSites;
		const float half = 0.5f * terrain->GetSize();
		const int32_t last = (int32_t)terrain->GetResolution() - 1;
		const glm::vec2 localXZ(local.x, local.z);
		const glm::ivec2 first = glm::ivec2(glm::floor((localXZ - c_BladeReach) / c_BladeSpacing));
		const glm::ivec2 end = glm::ivec2(glm::ceil((localXZ + c_BladeReach) / c_BladeSpacing));
		for (int32_t z = first.y; z <= end.y; z++)
		{
			for (int32_t x = first.x; x <= end.x; x++)
			{
				const uint32_t hash = (uint32_t)x * 747796405u + (uint32_t)z * 2891336453u;
				const float jx = ((hash >> 8) & 255) / 255.0f;
				const float jz = ((hash >> 16) & 255) / 255.0f;
				const glm::vec2 at = (glm::vec2(x, z) + glm::vec2(jx, jz)) * c_BladeSpacing;
				const glm::vec2 delta = at - localXZ;
				const float dist2 = glm::dot(delta, delta);
				if (dist2 > c_BladeReach * c_BladeReach)
					continue;
				if (at.x < -half || at.y < -half || at.x > half || at.y > half)
					continue;
				const int32_t sx = glm::clamp((int32_t)std::lround((at.x + half) / terrain->GetSpacing()), 0, last);
				const int32_t sz = glm::clamp((int32_t)std::lround((at.y + half) / terrain->GetSpacing()), 0, last);
				const uint32_t weights = terrain->GetSampleWeights(sx, sz);
				uint32_t kind = 0;
				uint32_t best = 0;
				for (uint32_t type = 0; type < 4; type++)
				{
					const uint32_t weight = (weights >> (8 * type)) & 255u;
					if (field.Types[type].Surface.w > 0.0f && weight > best)
					{
						best = weight;
						kind = type;
					}
				}
				if (best < 40)
					continue;
				float ground = 0.0f;
				if (!terrain->GetHeight(at.x, at.y, ground))
					continue;
				bladeSites.push_back({ dist2, at, hash, kind, ground });
			}
		}
		if (bladeSites.size() > c_MaxBlades)
		{
			std::nth_element(bladeSites.begin(), bladeSites.begin() + c_MaxBlades, bladeSites.end(),
				[](const BladeSite& a, const BladeSite& b) { return a.Dist2 < b.Dist2; });
			bladeSites.resize(c_MaxBlades);
		}

		std::vector<Vertex> vertices;
		std::vector<Index> indices;
		vertices.reserve(bladeSites.size() * 4);
		indices.reserve(bladeSites.size() * 2);
		for (const BladeSite& site : bladeSites)
		{
			const GrassTypeData& type = field.Types[site.Kind];
			const float height = type.Size.x * (0.85f + 0.3f * ((site.Hash >> 24) & 255) / 255.0f);
			const float width = std::max(type.Size.z, 0.02f);
			const float yaw = ((site.Hash >> 4) & 255) / 255.0f * 6.2831853f;
			const glm::vec3 across = glm::vec3(std::cos(yaw), 0.0f, std::sin(yaw)) * width;
			const glm::vec3 root = glm::vec3(field.Transform * glm::vec4(site.At.x, site.Ground, site.At.y, 1.0f));
			const glm::vec3 tip = root + glm::vec3(field.Transform * glm::vec4(0.0f, height, 0.0f, 0.0f));
			const uint32_t base = (uint32_t)vertices.size();
			for (const glm::vec3& point : { root - across, root + across, tip + across, tip - across })
			{
				Vertex& vertex = vertices.emplace_back();
				vertex.Position = point;
				vertex.Normal = glm::vec3(0.0f, 1.0f, 0.0f);
				vertex.Tangent = glm::vec3(1.0f, 0.0f, 0.0f);
				vertex.Binormal = glm::vec3(0.0f, 0.0f, 1.0f);
				vertex.Texcoord = glm::vec2(0.0f);
			}
			indices.push_back({ base, base + 1, base + 2 });
			indices.push_back({ base, base + 2, base + 3 });
		}
		m_RayTracingBlades = vertices.empty() ? nullptr : Ref<MeshSource>::Create(vertices, indices, glm::mat4(1.0f), false);

		const float scale = std::max(glm::length(glm::vec3(field.Transform[0])), 1e-4f);
		constexpr uint32_t c_MaxPlants = 2048;
		for (uint32_t type = 0; type < 4; type++)
		{
			const Ref<StaticMesh>& mesh = field.Meshes[type];
			const float density = field.Types[type].Shape.w;
			if (!mesh || density <= 0.0f || field.Types[type].Surface.w <= 0.0f)
				continue;
			Ref<MeshSource> source = AssetManager::GetAsset<MeshSource>(mesh->GetMeshSource());
			if (!source)
				continue;
			const float spacing = 1.0f / std::sqrt(density);
			const float reach = c_PropReach / scale;
			const glm::ivec2 cell0 = glm::ivec2(glm::floor((localXZ - reach) / spacing));
			const glm::ivec2 cell1 = glm::ivec2(glm::ceil((localXZ + reach) / spacing));
			struct PlantSite
			{
				float Dist2 = 0.0f;
				glm::mat4 Object{ 1.0f };
			};
			std::vector<PlantSite> plantSites;
			for (int32_t z = cell0.y; z <= cell1.y; z++)
			{
				for (int32_t x = cell0.x; x <= cell1.x; x++)
				{
					const uint32_t hash = (uint32_t)x * 1664525u + (uint32_t)z * 1013904223u + type * 747796405u;
					const glm::vec2 at = (glm::vec2(x, z) + glm::vec2(((hash >> 8) & 255) / 255.0f, ((hash >> 16) & 255) / 255.0f)) * spacing;
					if (at.x < -half || at.y < -half || at.x > half || at.y > half)
						continue;
					const int32_t sx = glm::clamp((int32_t)std::lround((at.x + half) / terrain->GetSpacing()), 0, last);
					const int32_t sz = glm::clamp((int32_t)std::lround((at.y + half) / terrain->GetSpacing()), 0, last);
					const uint32_t weight = (terrain->GetSampleWeights(sx, sz) >> (8 * type)) & 255u;
					if (weight < 40)
						continue;
					float ground = 0.0f;
					if (!terrain->GetHeight(at.x, at.y, ground))
						continue;
					const glm::vec3 world = glm::vec3(field.Transform * glm::vec4(at.x, ground, at.y, 1.0f));
					const glm::vec3 delta = world - cameraPosition;
					const float dist2 = glm::dot(delta, delta);
					if (dist2 > reach * reach)
						continue;
					const float yaw = ((hash >> 3) & 255) / 255.0f * 6.2831853f;
					const float plantScale = 0.75f + 0.5f * ((hash >> 20) & 255) / 255.0f;
					const glm::mat4 object = glm::translate(glm::mat4(1.0f), world) * glm::rotate(glm::mat4(1.0f), yaw, glm::vec3(0.0f, 1.0f, 0.0f))
						* glm::scale(glm::mat4(1.0f), glm::vec3(plantScale));
					plantSites.push_back({ dist2, object });
				}
			}
			if (plantSites.size() > c_MaxPlants)
			{
				std::nth_element(plantSites.begin(), plantSites.begin() + c_MaxPlants, plantSites.end(),
					[](const PlantSite& a, const PlantSite& b) { return a.Dist2 < b.Dist2; });
				plantSites.resize(c_MaxPlants);
			}
			for (const PlantSite& site : plantSites)
			{
				for (uint32_t submeshIndex : mesh->GetSubmeshes())
				{
					if (submeshIndex >= source->GetSubmeshes().size())
						continue;
					const Submesh& submesh = source->GetSubmeshes()[submeshIndex];
					if (submesh.IndexCount == 0 || submesh.VertexCount == 0)
						continue;
					RayTracingScene::InstanceInput& input = m_RayTracingPlants.emplace_back();
					input.Source = source;
					input.Submesh = submeshIndex;
					input.ObjectToWorld = site.Object * submesh.Transform;
					input.Albedo = glm::vec3(0.35f, 0.45f, 0.16f);
					input.Roughness = 0.65f;
					input.AlphaTested = true;
				}
			}
		}
	}

	void GrassRenderer::AppendRayTracingInstances(std::vector<RayTracingScene::InstanceInput>& instances, bool collectCutouts) const
	{
		if (m_RayTracingBlades)
		{
			RayTracingScene::InstanceInput& input = instances.emplace_back();
			input.Source = m_RayTracingBlades;
			input.Submesh = 0;
			input.ObjectToWorld = glm::mat4(1.0f);
			input.Albedo = m_RayTracingAlbedo;
			input.Roughness = 0.7f;
			input.AlphaTested = false;
		}
		for (RayTracingScene::InstanceInput input : m_RayTracingPlants)
		{
			input.AlphaTested = collectCutouts;
			instances.push_back(std::move(input));
		}
	}

}

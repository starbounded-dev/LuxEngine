// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "GrassRenderer.h"

#include "Lux/Asset/AssetManager.h"
#include "Lux/Core/Hash.h"
#include "Lux/Renderer/GrassOcclusion.h"
#include "Lux/Renderer/MaterialAsset.h"
#include "Lux/Renderer/Mesh.h"
#include "Lux/Renderer/Renderer.h"
#include "Lux/Terrain/Terrain.h"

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
		constexpr float c_PropReach = 64.0f;      // GRASS_PROP_REACH

		uint64_t DrawnHeightKey(const Terrain& terrain)
		{
			uint64_t key = terrain.GetHeightRevision();
			key = key * 16777619ull ^ terrain.GetWeightRevision();
			for (AssetHandle handle : terrain.GetChunkMeshes())
				key = key * 16777619ull ^ (uint64_t)handle;
			return key;
		}

		void PaintDrawnTriangle(std::vector<float>& heights, std::vector<uint8_t>& covered, uint32_t resolution,
			float half, float spacing, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c)
		{
			const glm::vec2 ga((a.x + half) / spacing, (a.z + half) / spacing);
			const glm::vec2 gb((b.x + half) / spacing, (b.z + half) / spacing);
			const glm::vec2 gc((c.x + half) / spacing, (c.z + half) / spacing);
			const float area = (gb.x - ga.x) * (gc.y - ga.y) - (gb.y - ga.y) * (gc.x - ga.x);
			if (std::abs(area) < 1e-8f)
				return;

			const int32_t last = (int32_t)resolution - 1;
			const int32_t minX = std::max(0, (int32_t)std::floor(std::min(ga.x, std::min(gb.x, gc.x))));
			const int32_t maxX = std::min(last, (int32_t)std::ceil(std::max(ga.x, std::max(gb.x, gc.x))));
			const int32_t minZ = std::max(0, (int32_t)std::floor(std::min(ga.y, std::min(gb.y, gc.y))));
			const int32_t maxZ = std::min(last, (int32_t)std::ceil(std::max(ga.y, std::max(gb.y, gc.y))));
			for (int32_t z = minZ; z <= maxZ; z++)
			{
				for (int32_t x = minX; x <= maxX; x++)
				{
					const glm::vec2 p((float)x, (float)z);
					const float w0 = ((gb.x - p.x) * (gc.y - p.y) - (gb.y - p.y) * (gc.x - p.x)) / area;
					const float w1 = ((gc.x - p.x) * (ga.y - p.y) - (gc.y - p.y) * (ga.x - p.x)) / area;
					const float w2 = 1.0f - w0 - w1;
					if (w0 < -1e-4f || w1 < -1e-4f || w2 < -1e-4f)
						continue;

					const float y = w0 * a.y + w1 * b.y + w2 * c.y;
					const size_t index = (size_t)z * resolution + (size_t)x;
					if (!covered[index] || y > heights[index])
						heights[index] = y;
					covered[index] = 1;
				}
			}
		}

		// Reads the chunk meshes the camera sees, including painted relief and cliff displacement.
		// Returns false while a drawn chunk is still loading, so the next frame retries.
		bool UploadDrawnHeights(const Terrain& terrain, std::vector<float>& heights)
		{
			const uint32_t resolution = terrain.GetResolution();
			const float half = 0.5f * terrain.GetSize();
			const float spacing = terrain.GetSpacing();
			std::vector<uint8_t> covered(heights.size(), 0);
			bool pending = false;
			for (AssetHandle handle : terrain.GetChunkMeshes())
			{
				if (!handle)
					continue;
				Ref<StaticMesh> mesh = AssetManager::GetAsset<StaticMesh>(handle);
				if (!mesh)
				{
					pending = true;
					continue;
				}
				Ref<MeshSource> source = AssetManager::GetAsset<MeshSource>(mesh->GetMeshSource());
				if (!source)
				{
					pending = true;
					continue;
				}

				const std::vector<Vertex>& vertices = source->GetVertices();
				const std::vector<Index>& indices = source->GetIndices();
				for (const Index& triangle : indices)
				{
					if (triangle.V1 >= vertices.size() || triangle.V2 >= vertices.size() || triangle.V3 >= vertices.size())
						continue;
					PaintDrawnTriangle(heights, covered, resolution, half, spacing,
						vertices[triangle.V1].Position, vertices[triangle.V2].Position, vertices[triangle.V3].Position);
				}
			}
			return !pending;
		}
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

		const uint64_t drawnKey = DrawnHeightKey(*terrain);
		if (terrain.Raw() != m_Terrain || drawnKey != m_HeightRevision)
		{
			const uint32_t resolution = terrain->GetResolution();
			std::vector<float> heights((size_t)resolution * resolution);
			for (uint32_t z = 0; z < resolution; z++)
				for (uint32_t x = 0; x < resolution; x++)
					heights[(size_t)z * resolution + x] = terrain->GetSampleHeight((int32_t)x, (int32_t)z);
			const bool complete = UploadDrawnHeights(*terrain, heights);

			TextureSpecification spec;
			spec.Format = ImageFormat::RED32F;
			spec.Width = resolution;
			spec.Height = resolution;
			spec.SamplerWrap = TextureWrap::Clamp;
			spec.GenerateMips = false;
			spec.DebugName = "Grass heights";
			m_Heights = Texture2D::Create(spec, Buffer(heights.data(), heights.size() * sizeof(float)));
			m_Terrain = complete ? terrain.Raw() : nullptr;
			m_HeightRevision = complete ? drawnKey : 0;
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
			if (tiles[slot].first * scale < 13.0f + margin * scale)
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

	void GrassRenderer::DrawVisibility(const Ref<RenderCommandBuffer>& commandBuffer, const Ref<Framebuffer>& visibility)
	{
		if (m_TileCount == 0)
			return;

		const FramebufferSpecification& source = visibility->GetSpecification();
		const Ref<Image2D> depth = visibility->GetDepthImage();
		const std::tuple key{ (const void*)depth.Raw(), source.Width, source.Height, source.Samples };
		if (key != m_VisibilityKey)
		{
			m_VisibilityKey = key;
			FramebufferSpecification target = source;
			target.ExistingImages[0] = depth;
			target.ClearDepthOnLoad = false;
			for (auto& attachment : target.Attachments.Attachments)
				attachment.LoadOp = AttachmentLoadOp::Load;
			target.DebugName = "GrassVisibility";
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
			m_VisibilityPass = create(m_DrawPass, "GrassVisibility");
			m_VisibilityPass->SetInput("GrassBlades", m_Blades);
			m_PropVisibilityPass = create(m_PropPass, "GrassPropVisibility");
			m_PropVisibilityPass->SetInput("GrassPropInstances", m_Props);
			m_PropVisibilityPass->SetInput("r_LinearSampler", Renderer::GetClampSampler());
			for (Ref<RenderPass> pass : { m_VisibilityPass, m_PropVisibilityPass })
			{
				LUX_CORE_VERIFY(pass->Validate());
				pass->Bake();
			}
		}

		DrawBlades(commandBuffer, m_VisibilityPass);
		if (m_PropDraws.empty())
			return;
		Renderer::BeginRenderPass(commandBuffer, m_PropVisibilityPass);
		SubmitProps(commandBuffer, m_PropVisibilityPass, -1);
		Renderer::EndRenderPass(commandBuffer);
	}

}

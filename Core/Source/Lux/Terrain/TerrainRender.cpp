// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "Terrain.h"
#include <glm/gtc/packing.hpp>

#include "Lux/Asset/AssetManager.h"
#include "Lux/Core/Application.h"
#include "Lux/Project/Project.h"
#include "Lux/Renderer/MaterialAsset.h"
#include "Lux/Renderer/Mesh.h"
#include "Lux/Renderer/Texture.h"

namespace Lux {

	namespace
	{
		constexpr float k_FullRelief = 2.0f;
		constexpr float k_EndRelief = 8.0f;

		// Match the broad, world-anchored UV bends in GBufferStaticFragment.
		float MeadowOffset(glm::vec2 at)
		{
			const glm::ivec2 cell(glm::floor(at));
			const glm::vec2 f = glm::smoothstep(glm::vec2(0), glm::vec2(1), glm::fract(at));
			auto corner = [](int x, int z)
			{
				const uint32_t h = uint32_t(x) * 1597334673u ^ uint32_t(z) * 3812015801u;
				return float((h * (h ^ (h >> 15u))) >> 8u) / 16777216.0f;
			};
			return glm::mix(glm::mix(corner(cell.x, cell.y), corner(cell.x + 1, cell.y), f.x),
				glm::mix(corner(cell.x, cell.y + 1), corner(cell.x + 1, cell.y + 1), f.x), f.y) - 0.5f;
		}

		void RemoveMemoryAsset(AssetHandle handle)
		{
			if (handle && Project::GetActive())
				Project::GetAssetManager()->RemoveAsset(handle);
		}
	}

	// Not ReleaseRenderData: a terrain dies inside the asset manager's own containers, which must not be
	// changed from there.
	Terrain::~Terrain()
	{
		std::vector<AssetHandle> owned = m_ChunkMeshes;
		owned.insert(owned.end(), m_ChunkMeshSources.begin(), m_ChunkMeshSources.end());
		if (m_Material)
			owned.push_back(m_Material->Handle);
		if (m_WeightTexture)
			owned.push_back(m_WeightTexture->Handle);
		if (owned.empty())
			return;
		Application::Get().QueueEvent([owned]()
		{
			for (AssetHandle handle : owned)
				RemoveMemoryAsset(handle);
		});
	}

	void Terrain::ReleaseRenderData()
	{
		for (AssetHandle handle : m_ChunkMeshes)
			RemoveMemoryAsset(handle);
		for (AssetHandle handle : m_ChunkMeshSources)
			RemoveMemoryAsset(handle);
		m_ChunkMeshes.clear();
		m_ChunkMeshSources.clear();
		m_ChunkDirty.clear();
		m_Refined.clear();
		m_ReliefDirty = true;
		if (m_Material)
			RemoveMemoryAsset(m_Material->Handle);
		if (m_WeightTexture)
			RemoveMemoryAsset(m_WeightTexture->Handle);
		m_Material = nullptr;
		m_WeightTexture = nullptr;
		m_MaterialTable = nullptr;
		m_WeightsDirty = true;
		m_LayersDirty = true;
	}

	void Terrain::SetFarGrass(const std::array<glm::vec3, LayerCount>& colors)
	{
		if (colors == m_FarGrass)
			return;
		m_FarGrass = colors;
		m_ReliefDirty = true;
		m_LayersDirty = true;
	}

	float Terrain::SampleRelief(glm::vec2 uv, glm::vec3 world, glm::vec4 weights) const
	{
		const float fade = 1.0f - glm::smoothstep(k_FullRelief, k_EndRelief, glm::distance(world, m_ReliefCamera));
		if (fade <= 0.0f)
			return 0.0f;
		const glm::vec2 point(world.x, world.z);
		const glm::vec2 offset(0.28f * MeadowOffset(point / 3.7f), 0.74f * MeadowOffset(point / 17.0f));
		float relief = 0.0f;
		for (uint32_t layer = 0; layer < LayerCount; layer++)
		{
			const auto& map = m_Relief[layer];
			if (map.empty() || weights[layer] <= 0.0f)
				continue;
			const auto& surface = m_Layers[layer];
			glm::vec2 p = uv * (m_Size / std::max(surface.TileSize, 0.1f));
			if (surface.Albedo && glm::dot(m_FarGrass[layer], m_FarGrass[layer]) > 0.0f)
				p = 1.0f - glm::abs(2.0f * glm::fract((p + offset) * 0.5f) - 1.0f);
			p = glm::fract(p) * float(ReliefSide) - 0.5f;
			const glm::ivec2 base(glm::floor(p));
			const glm::vec2 f = glm::fract(p);
			auto sample = [&](int x, int y)
			{
				return float(map[(uint32_t(y) % ReliefSide) * ReliefSide + uint32_t(x) % ReliefSide]);
			};
			const float value = glm::mix(glm::mix(sample(base.x, base.y), sample(base.x + 1, base.y), f.x),
				glm::mix(sample(base.x, base.y + 1), sample(base.x + 1, base.y + 1), f.x), f.y);
			relief += weights[layer] * (value / 255.0f - 0.5f);
		}
		return glm::clamp(0.12f * relief, -0.025f, 0.025f) * fade;
	}

	void Terrain::UpdateRenderData(const glm::vec3& cameraPosition, const glm::mat4& transform)
	{
		const bool hasRelief = std::any_of(m_Relief.begin(), m_Relief.end(), [](const auto& map) { return !map.empty(); });
		const bool refresh = m_ReliefDirty || m_WeightsDirty || transform != m_ReliefTransform
			|| glm::distance(cameraPosition, m_ReliefCamera) >= 0.75f;
		if (refresh)
		{
			m_ReliefCamera = cameraPosition;
			m_ReliefTransform = transform;
			m_ReliefDirty = false;
		}
		const Buffer weights(m_Weights.data(), (uint64_t)m_Weights.size() * sizeof(uint32_t));
		if (!m_WeightTexture)
		{
			TextureSpecification spec;
			spec.Format = ImageFormat::RGBA;
			spec.Width = m_Resolution;
			spec.Height = m_Resolution;
			spec.SamplerWrap = TextureWrap::Clamp;
			spec.DebugName = "Terrain weights";
			m_WeightTexture = Texture2D::Create(spec, weights);
			m_WeightTexture->Handle = {};
			AssetManager::AddMemoryOnlyAsset(m_WeightTexture);
			m_WeightsDirty = false;
			m_LayersDirty = true;
		}
		else if (m_WeightsDirty)
		{
			// shortcut: uploads the whole map (4 MB at 1025) per painted frame; upload the rect if that shows.
			m_WeightTexture->SetData(weights);
			m_WeightsDirty = false;
		}

		if (!m_Material)
		{
			m_Material = Ref<MaterialAsset>::Create(false);
			AssetManager::AddMemoryOnlyAsset(m_Material);
			m_MaterialTable = Ref<MaterialTable>::Create(1);
			m_MaterialTable->SetMaterial(0, m_Material->Handle);
			m_LayersDirty = true;
		}
		if (m_LayersDirty)
		{
			MaterialTerrainSurface surface;
			surface.Weights = m_WeightTexture->Handle;
			for (uint32_t i = 0; i < LayerCount; i++)
			{
				const TerrainLayer& layer = m_Layers[i];
				surface.Albedo[i] = layer.Albedo;
				surface.Normal[i] = layer.Normal;
				surface.SurfaceMap[i] = layer.SurfaceMap;
				surface.Tint[i] = layer.Tint;
				surface.Roughness[i] = std::clamp(layer.Roughness, 0.05f, 1.0f);
				surface.Tiling[i] = m_Size / std::max(layer.TileSize, 0.1f);
				surface.FarGrass[i] = m_FarGrass[i];
			}
			m_Material->SetTerrainSurface(surface);
			m_LayersDirty = false;
		}

		const uint32_t chunks = GetChunksPerSide();
		if (m_ChunkMeshes.empty())
		{
			m_ChunkMeshes.assign((size_t)chunks * chunks, 0);
			m_ChunkMeshSources.assign((size_t)chunks * chunks, 0);
			m_ChunkDirty.assign((size_t)chunks * chunks, 1);
			m_Refined.assign(m_ChunkDirty.size(), 0);
		}
		const float extent = GetSpacing() * ChunkQuads;
		const bool invertible = hasRelief && std::abs(glm::determinant(transform)) > 1e-8f;
		const glm::mat4 inverse = invertible ? glm::inverse(transform) : glm::mat4(1.0f);
		const glm::vec3 local = glm::vec3(inverse * glm::vec4(m_ReliefCamera, 1.0f));
		const glm::vec2 center = glm::vec2(local.x, local.z) + m_Size * 0.5f;
		const glm::mat3 rows = glm::transpose(glm::mat3(inverse));
		const float radius = k_EndRelief * std::max(glm::length(rows[0]), glm::length(rows[2]));
		const bool nearTerrain = invertible && local.y >= GetMinLocalHeight() - k_EndRelief * glm::length(rows[1])
			&& local.y <= GetMinLocalHeight() + m_MaxHeight + k_EndRelief * glm::length(rows[1]);
		for (uint32_t z = 0; z < chunks; z++)
		{
			for (uint32_t x = 0; x < chunks; x++)
			{
				const size_t chunk = (size_t)z * chunks + x;
				if (refresh || m_ChunkDirty[chunk])
				{
					const glm::vec2 start = glm::vec2(x, z) * extent;
					bool refine = nearTerrain && glm::distance(center, glm::clamp(center, start, start + extent)) <= radius;
					if (refine)
					{
						// Test only samples bounding the candidate cells. An overhead camera or an
						// unpainted patch must not keep rebuilding a whole chunk on every move.
						const glm::ivec2 origin = glm::ivec2(x, z) * int(ChunkQuads);
						const glm::vec2 limit{ float(ChunkQuads) };
						const glm::ivec2 first = origin + glm::ivec2(glm::floor(glm::clamp((center - radius - start) / GetSpacing(), glm::vec2(0), limit)));
						const glm::ivec2 last = origin + glm::ivec2(glm::ceil(glm::clamp((center + radius - start) / GetSpacing(), glm::vec2(0), limit)));
						float low = GetMinLocalHeight() + m_MaxHeight, high = GetMinLocalHeight();
						uint32_t paint = 0;
						for (int j = first.y; j <= last.y; j++)
							for (int i = first.x; i <= last.x; i++)
							{
								const float height = GetSampleHeight(i, j);
								low = std::min(low, height);
								high = std::max(high, height);
								paint |= GetSampleWeights(i, j);
							}
						uint32_t mask = 0;
						for (uint32_t layer = 0; layer < LayerCount; layer++)
							if (!m_Relief[layer].empty())
								mask |= 255u << (8 * layer);
						refine = (paint & mask) != 0 && std::abs(local.y - std::clamp(local.y, low, high)) <= k_EndRelief * glm::length(rows[1]);
					}
					if (refresh && (refine || m_Refined[chunk]))
						m_ChunkDirty[chunk] = 1;
					m_Refined[chunk] = refine;
				}
				// 1: heights changed. 2: built during a stroke, still without LODs and meshlets.
				// shortcut: releasing a very large stroke builds them all in one frame.
				if (!m_ChunkDirty[chunk] || (m_Sculpting && m_ChunkDirty[chunk] == 2))
					continue;
				BuildChunk(x, z, m_Refined[chunk] != 0);
				m_ChunkDirty[chunk] = m_Sculpting ? 2 : 0;
			}
		}
	}

	void Terrain::BuildChunk(uint32_t chunkX, uint32_t chunkZ, bool refine)
	{
		constexpr uint32_t side = ChunkQuads + 1;
		const float spacing = GetSpacing();
		const float half = 0.5f * m_Size;
		const float uvScale = 1.0f / float(m_Resolution - 1);

		std::vector<Vertex> vertices(side * side);
		for (uint32_t j = 0; j < side; j++)
		{
			for (uint32_t i = 0; i < side; i++)
			{
				const int32_t x = int32_t(chunkX * ChunkQuads + i);
				const int32_t z = int32_t(chunkZ * ChunkQuads + j);
				Vertex& vertex = vertices[j * side + i];
				vertex.Position = { x * spacing - half, GetSampleHeight(x, z), z * spacing - half };
				vertex.Normal = GetSampleNormal(x, z);
				vertex.Tangent = glm::normalize(glm::vec3(1.0f, 0.0f, 0.0f) - vertex.Normal * vertex.Normal.x);
				vertex.Binormal = glm::normalize(glm::vec3(0.0f, 0.0f, 1.0f) - vertex.Normal * vertex.Normal.z);
				vertex.Texcoord = { x * uvScale, z * uvScale };
			}
		}

		std::vector<Lux::Index> indices;
		indices.reserve(ChunkQuads * ChunkQuads * 2);
		for (uint32_t j = 0; j < ChunkQuads; j++)
		{
			for (uint32_t i = 0; i < ChunkQuads; i++)
			{
				const uint32_t v00 = j * side + i;
				const uint32_t v10 = v00 + 1;
				const uint32_t v01 = v00 + side;
				const uint32_t v11 = v01 + 1;
				if (refine)
				{
					const Vertex a = vertices[v00], b = vertices[v10], c = vertices[v01], d = vertices[v11];
					// Exclude cells whose world-space bounds miss the fade sphere, including on steep slopes.
					const auto world = [&](glm::vec3 p) { return glm::vec3(m_ReliefTransform * glm::vec4(p, 1.0f)); };
					const glm::vec3 wa = world(a.Position), wb = world(b.Position), wc = world(c.Position), wd = world(d.Position);
					const glm::vec3 lo = glm::min(glm::min(wa, wb), glm::min(wc, wd));
					const glm::vec3 hi = glm::max(glm::max(wa, wb), glm::max(wc, wd));
					if (glm::distance(m_ReliefCamera, glm::clamp(m_ReliefCamera, lo, hi)) < k_EndRelief)
					{
						const int x = int(chunkX * ChunkQuads + i), z = int(chunkZ * ChunkQuads + j);
						auto paint = [&](int u, int v) { return glm::unpackUnorm4x8(GetSampleWeights(u, v)); };
						const auto w00 = paint(x, z), w01 = paint(x, z + 1), w10 = paint(x + 1, z), w11 = paint(x + 1, z + 1);
						const float worldSpacing = spacing * std::max(glm::length(glm::vec3(m_ReliefTransform[0])), glm::length(glm::vec3(m_ReliefTransform[2])));
						const uint32_t divisions = uint32_t(std::clamp(std::ceil(worldSpacing * 12.0f), 1.0f, 24.0f));
						const uint32_t first = uint32_t(vertices.size());
						for (uint32_t row = 0; row <= divisions; row++)
						{
							for (uint32_t col = 0; col <= divisions; col++)
							{
								const float u = float(col) / divisions, v = float(row) / divisions;
								// Preserve the original diagonal and interpolate the original shading frame.
								const Vertex& middle = row >= col ? c : b;
								const float m = std::abs(u - v), t = std::min(u, v), s = 1.0f - std::max(u, v);
								Vertex vertex;
								vertex.Position = a.Position * s + middle.Position * m + d.Position * t;
								vertex.Texcoord = glm::vec2(float(x) + u, float(z) + v) * uvScale;
								vertex.Normal = glm::normalize(a.Normal * s + middle.Normal * m + d.Normal * t);
								vertex.Tangent = glm::normalize(glm::vec3(1, 0, 0) - vertex.Normal * vertex.Normal.x);
								vertex.Binormal = glm::normalize(glm::vec3(0, 0, 1) - vertex.Normal * vertex.Normal.z);
								const glm::vec4 weights = glm::mix(glm::mix(w00, w10, u), glm::mix(w01, w11, u), v);
								const glm::vec2 uv(vertex.Texcoord.x, 1.0f - vertex.Texcoord.y);
								vertex.Position.y += SampleRelief(uv, world(vertex.Position), weights) / glm::length(glm::vec3(m_ReliefTransform[1]));
								vertices.push_back(vertex);
								if (row && col)
								{
									const uint32_t end = first + row * (divisions + 1) + col;
									indices.push_back({ end - divisions - 2, end - 1, end });
									indices.push_back({ end - divisions - 2, end, end - divisions - 1 });
								}
							}
						}
						continue;
					}
				}
				indices.push_back({ v00, v01, v11 });
				indices.push_back({ v00, v11, v10 });
			}
		}

		auto meshSource = Ref<MeshSource>::Create(vertices, indices, glm::mat4(1.0f), !m_Sculpting && !refine);
		meshSource->GetMaterials().push_back(m_Material->Handle);
		meshSource->ScaleLODDistances(0.125f); // LOD 1 from about 3 chunk radii instead of 24
		meshSource->SetIgnoresGlobalDrawDistance();
		AssetManager::AddMemoryOnlyAsset(meshSource);
		auto staticMesh = Ref<StaticMesh>::Create(meshSource->Handle, false);
		AssetManager::AddMemoryOnlyAsset(staticMesh);

		const size_t chunk = (size_t)chunkZ * GetChunksPerSide() + chunkX;
		RemoveMemoryAsset(m_ChunkMeshes[chunk]);
		RemoveMemoryAsset(m_ChunkMeshSources[chunk]);
		m_ChunkMeshes[chunk] = staticMesh->Handle;
		m_ChunkMeshSources[chunk] = meshSource->Handle;
	}

}

// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "Terrain.h"

#include "Lux/Asset/AssetManager.h"
#include "Lux/Core/Application.h"
#include "Lux/Core/Timer.h"
#include "Lux/Project/Project.h"
#include "Lux/Renderer/MaterialAsset.h"
#include "Lux/Renderer/Mesh.h"
#include "Lux/Renderer/Texture.h"

namespace Lux {

	namespace
	{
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
		owned.insert(owned.end(), m_PlantAssets.begin(), m_PlantAssets.end());
		owned.insert(owned.end(), m_FeatureAssets.begin(), m_FeatureAssets.end());
		if (m_TrackMesh)
			owned.insert(owned.end(), std::begin(m_TrackAssets), std::end(m_TrackAssets));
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
		for (AssetHandle handle : m_PlantAssets)
			RemoveMemoryAsset(handle);
		m_PlantAssets.clear();
		for (AssetHandle handle : m_FeatureAssets)
			RemoveMemoryAsset(handle);
		m_FeatureAssets.clear();
		m_FeatureMeshes.clear();
		m_FarTiles.clear();
		for (AssetHandle& handle : m_TrackAssets)
		{
			RemoveMemoryAsset(handle);
			handle = 0;
		}
		m_TrackMesh = 0;
		m_TracksDirty = true;
		m_PlantMeshes.clear();
		m_ChunkMeshes.clear();
		m_ChunkMeshSources.clear();
		m_ChunkDirty.clear();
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

	void Terrain::UpdateRenderData()
	{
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
				surface.Tint[i] = layer.Tint;
				surface.Roughness[i] = std::clamp(layer.Roughness, 0.05f, 1.0f);
				surface.Tiling[i] = m_Size / std::max(layer.TileSize, 0.1f);
			}
			m_Material->SetTerrainSurface(surface);
			m_LayersDirty = false;
		}

		if (m_HasPlants && m_FeatureMeshes.empty())
		{
			Timer timer;
			BuildRoadMeshes();
			BuildCaveMeshes();
			if (m_PlantMeshes.empty())
				BuildPlantMeshes();
			BuildFarForest();
			LUX_CORE_INFO_TAG("Terrain", "Roads, caves and forest built in {:.1f} s", timer.ElapsedMillis() * 0.001f);
		}

		if (m_HasPlants && m_TracksDirty)
			BuildTracks();

		const uint32_t chunks = GetChunksPerSide();
		if (m_ChunkMeshes.empty())
		{
			m_ChunkMeshes.assign((size_t)chunks * chunks, 0);
			m_ChunkMeshSources.assign((size_t)chunks * chunks, 0);
			m_ChunkDirty.assign((size_t)chunks * chunks, 1);
		}
		Timer chunkTimer;
		uint32_t built = 0;
		// A new generated world starts on quick chunks, without LODs, and one is finished each frame: building
		// them all properly takes many seconds.
		uint32_t finish = 1;
		for (uint32_t z = 0; z < chunks; z++)
		{
			for (uint32_t x = 0; x < chunks; x++)
			{
				const size_t chunk = (size_t)z * chunks + x;
				// 1: heights changed. 2: built during a stroke, still without LODs and meshlets.
				// shortcut: releasing a very large stroke builds them all in one frame.
				if (!m_ChunkDirty[chunk] || (m_Sculpting && m_ChunkDirty[chunk] == 2))
					continue;
				bool quick = m_Sculpting;
				if (m_HasPlants && !m_Sculpting)
				{
					if (m_ChunkDirty[chunk] == 1)
						quick = true;
					else if (!finish)
						continue;
					else
						finish--;
				}
				BuildChunk(x, z, !quick);
				built++;
				m_ChunkDirty[chunk] = quick ? 2 : 0;
			}
		}
		if (built > 64)
			LUX_CORE_INFO_TAG("Terrain", "{} chunks built in {:.1f} s", built, chunkTimer.ElapsedMillis() * 0.001f);
	}

	void Terrain::BuildChunk(uint32_t chunkX, uint32_t chunkZ, bool full)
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
				// A triangle that climbs from a cave's floor to the hill above it is left out.
				auto open = [&](uint32_t v) { return IsHole(vertices[v].Position.x, vertices[v].Position.z); };
				if (!open(v00) && !open(v01) && !open(v11))
					indices.push_back({ v00, v01, v11 });
				if (!open(v00) && !open(v11) && !open(v10))
					indices.push_back({ v00, v11, v10 });
			}
		}

		auto meshSource = Ref<MeshSource>::Create(vertices, indices, glm::mat4(1.0f), full);
		meshSource->GetMaterials().push_back(m_Material->Handle);
		meshSource->ScaleLODDistances(0.125f); // LOD 1 from about 3 chunk radii instead of 24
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

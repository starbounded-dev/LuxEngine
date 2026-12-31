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
		std::vector<AssetHandle> owned;
		for (const Node& node : m_Nodes)
			owned.insert(owned.end(), { node.Mesh, node.Source });
		owned.insert(owned.end(), m_PlantAssets.begin(), m_PlantAssets.end());
		owned.insert(owned.end(), m_FeatureAssets.begin(), m_FeatureAssets.end());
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
		for (const Node& node : m_Nodes)
		{
			RemoveMemoryAsset(node.Mesh);
			RemoveMemoryAsset(node.Source);
		}
		for (AssetHandle handle : m_PlantAssets)
			RemoveMemoryAsset(handle);
		// Ground scans loaded here went with them.
		for (TerrainLayer& layer : m_Layers)
		{
			if (std::find(m_PlantAssets.begin(), m_PlantAssets.end(), layer.Albedo) != m_PlantAssets.end())
				layer.Albedo = layer.Normal = 0;
		}
		m_PlantAssets.clear();
		for (AssetHandle handle : m_FeatureAssets)
			RemoveMemoryAsset(handle);
		m_FeatureAssets.clear();
		m_FeatureMeshes.clear();
		m_FarTiles.clear();
		m_PlantMeshes.clear();
		m_ChunkMeshes.clear();
		m_Nodes.clear();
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
		FinishPlanting(); // placement reads whether there are blades
		m_FarGrass = colors;
		m_LayersDirty = true;
	}

	void Terrain::UpdateRenderData(const glm::vec3& viewer)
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

		// A generated world takes its ground from the project's scans, where no texture was set.
		if (m_HasPlants && m_LayersDirty)
		{
			constexpr const char* names[LayerCount] = { "ground", "cliff", "floor", "snow" };
			const std::filesystem::path folder = Project::GetActiveAssetDirectory() / "World";
			for (uint32_t i = 0; i < LayerCount; i++)
			{
				TerrainLayer& layer = m_Layers[i];
				if (layer.Albedo || !std::filesystem::exists(folder / (std::string(names[i]) + ".jpg")))
					continue;
				auto load = [&](const std::string& file)
				{
					TextureSpecification spec;
					spec.DebugName = file;
					Ref<Texture2D> texture = Texture2D::Create(spec, folder / file);
					texture->Handle = {};
					AssetManager::AddMemoryOnlyAsset(texture);
					m_PlantAssets.push_back(texture->Handle);
					return texture->Handle;
				};
				layer.Albedo = load(std::string(names[i]) + ".jpg");
				if (std::filesystem::exists(folder / (std::string(names[i]) + "_n.jpg")))
					layer.Normal = load(std::string(names[i]) + "_n.jpg");
				// The scan brings its own colour.
				layer.Tint = i == 0 ? glm::vec3(0.75f, 0.9f, 0.6f) : glm::vec3(0.9f);
				layer.TileSize = i == 1 ? 12.0f : 4.0f;
			}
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
			surface.Size = m_Size;
			for (uint32_t i = 0; i < LayerCount; i++)
			{
				const TerrainLayer& layer = m_Layers[i];
				surface.Albedo[i] = layer.Albedo;
				surface.Normal[i] = layer.Normal;
				surface.Tint[i] = layer.Tint;
				surface.Roughness[i] = std::clamp(layer.Roughness, 0.05f, 1.0f);
				surface.Tiling[i] = m_Size / std::max(layer.TileSize, 0.1f);
				surface.FarGrass[i] = m_FarGrass[i];
			}
			m_Material->SetTerrainSurface(surface);
			m_LayersDirty = false;
		}

		if (m_HasPlants && m_FarTiles.empty())
		{
			Timer timer;
			BuildRoadMeshes();
			BuildCaveMeshes();
			if (m_PlantMeshes.empty())
				BuildPlantMeshes();
			BuildFarForest();
			LUX_CORE_INFO_TAG("Terrain", "Roads and caves built in {:.1f} s", timer.ElapsedMillis() * 0.001f);
		}

		if (m_Nodes.empty())
		{
			const uint32_t chunks = GetChunksPerSide();
			m_LevelStart.clear();
			for (uint32_t level = 0; level < (m_HasPlants ? 4u : 1u) && chunks % (1u << level) == 0; level++)
			{
				m_LevelStart.push_back((uint32_t)m_Nodes.size());
				for (uint32_t z = 0; z < chunks >> level; z++)
					for (uint32_t x = 0; x < chunks >> level; x++)
						m_Nodes.push_back({ level, x, z });
			}
			m_ChunkMeshes.assign(m_Nodes.size(), 0);
		}

		// What is left to build, nearest first: ground nodes, then (negative) far forest meshes.
		std::vector<std::pair<float, int32_t>> pieces;
		UpdateGround(viewer, pieces);
		UpdateFarForest(viewer, pieces);
		if (m_HasPlants)
			std::sort(pieces.begin(), pieces.end());

		Timer timer;
		for (const auto& [away, piece] : pieces)
		{
			// A generated world streams what is not underfoot, a few milliseconds a frame.
			if (m_HasPlants && timer.ElapsedMillis() > 8.0f)
				break;
			if (piece < 0)
			{
				BuildFarTile(-1 - piece);
				continue;
			}
			// shortcut: a generated world keeps meshes without LODs or meshlets, which would add many seconds to
			// creating it; its quadtree already coarsens the distance.
			BuildNode((uint32_t)piece, !m_Sculpting && !m_HasPlants);
		}
	}

	// Walks the quadtree from its coarsest nodes: a node near the viewer is replaced by its four children once
	// they are all built.
	void Terrain::UpdateGround(const glm::vec3& viewer, std::vector<std::pair<float, int32_t>>& pieces)
	{
		const uint32_t chunks = GetChunksPerSide();
		const float chunkSize = ChunkQuads * GetSpacing();
		const glm::vec2 eye = glm::vec2(viewer.x, viewer.z) + 0.5f * m_Size;
		auto index = [&](uint32_t level, uint32_t x, uint32_t z) { return m_LevelStart[level] + z * (chunks >> level) + x; };
		auto distance = [&](uint32_t level, uint32_t x, uint32_t z)
		{
			const float side = chunkSize * float(1u << level);
			const glm::vec2 low = glm::vec2(x, z) * side;
			return glm::length(glm::max(glm::max(low - eye, eye - low - side), glm::vec2(0.0f)));
		};
		auto splitWithin = [&](uint32_t level) { return 1.5f * chunkSize * float(1u << level); };
		auto wanted = [&](uint32_t node, float away)
		{
			// Built during a stroke: left alone until it ends.
			if (m_Nodes[node].Dirty && !(m_Sculpting && m_Nodes[node].Dirty == 2))
				pieces.emplace_back(away, (int32_t)node);
		};

		std::fill(m_ChunkMeshes.begin(), m_ChunkMeshes.end(), AssetHandle(0));
		auto visit = [&](auto&& self, uint32_t level, uint32_t x, uint32_t z) -> void
		{
			const uint32_t node = index(level, x, z);
			const float away = distance(level, x, z);
			if (level > 0 && away < splitWithin(level))
			{
				bool ready = true;
				for (uint32_t i = 0; i < 4; i++)
				{
					const uint32_t cx = x * 2 + (i & 1), cz = z * 2 + i / 2, child = index(level - 1, cx, cz);
					const float closeness = distance(level - 1, cx, cz);
					// What is close is put up at once.
					if (!m_Nodes[child].Mesh && closeness < 700.0f)
						BuildNode(child, false);
					if (!m_Nodes[child].Mesh)
					{
						ready = false;
						wanted(child, closeness);
					}
				}
				if (ready)
				{
					for (uint32_t i = 0; i < 4; i++)
						self(self, level - 1, x * 2 + (i & 1), z * 2 + i / 2);
					return;
				}
			}
			wanted(node, away);
			m_ChunkMeshes[node] = m_Nodes[node].Mesh;
		};
		const uint32_t top = (uint32_t)m_LevelStart.size() - 1;
		for (uint32_t z = 0; z < chunks >> top; z++)
			for (uint32_t x = 0; x < chunks >> top; x++)
				visit(visit, top, x, z);

		// Meshes well behind the viewer go.
		for (Node& node : m_Nodes)
		{
			if (node.Level < top && node.Mesh && distance(node.Level + 1, node.X / 2, node.Z / 2) > 1.5f * splitWithin(node.Level + 1))
			{
				RemoveMemoryAsset(node.Mesh);
				RemoveMemoryAsset(node.Source);
				node.Mesh = node.Source = 0;
				node.Dirty = 1;
			}
		}
	}

	void Terrain::BuildNode(uint32_t index, bool full)
	{
		constexpr uint32_t side = ChunkQuads + 1;
		Node& node = m_Nodes[index];
		const uint32_t step = 1u << node.Level;
		const float spacing = GetSpacing();
		const float half = 0.5f * m_Size;
		const float uvScale = 1.0f / float(m_Resolution - 1);

		std::vector<Vertex> vertices(side * side);
		for (uint32_t j = 0; j < side; j++)
		{
			for (uint32_t i = 0; i < side; i++)
			{
				const int32_t x = int32_t((node.X * ChunkQuads + i) * step);
				const int32_t z = int32_t((node.Z * ChunkQuads + j) * step);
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

		// A skirt hangs from each edge, so that neighbours of another level show no gap between them.
		if (m_LevelStart.size() > 1)
		{
			const glm::vec3 drop(0.0f, spacing * step * 1.5f, 0.0f);
			for (uint32_t edge = 0; edge < 4; edge++)
			{
				auto along = [&](uint32_t i) { return edge == 0 ? i : edge == 1 ? i + (side - 1) * side : edge == 2 ? i * side : i * side + side - 1; };
				const uint32_t first = (uint32_t)vertices.size();
				for (uint32_t i = 0; i < side; i++)
				{
					Vertex low = vertices[along(i)];
					low.Position -= drop;
					vertices.push_back(low);
				}
				for (uint32_t i = 0; i < ChunkQuads; i++)
				{
					const uint32_t a = along(i), b = along(i + 1), c = first + i, d = c + 1;
					const bool outward = edge == 0 || edge == 3;
					indices.push_back(outward ? Lux::Index{ a, b, d } : Lux::Index{ a, d, b });
					indices.push_back(outward ? Lux::Index{ a, d, c } : Lux::Index{ a, c, d });
				}
			}
		}

		auto meshSource = Ref<MeshSource>::Create(vertices, indices, glm::mat4(1.0f), full);
		meshSource->GetMaterials().push_back(m_Material->Handle);
		meshSource->ScaleLODDistances(0.125f); // LOD 1 from about 3 chunk radii instead of 24
		meshSource->SetIgnoresGlobalDrawDistance();
		AssetManager::AddMemoryOnlyAsset(meshSource);
		auto staticMesh = Ref<StaticMesh>::Create(meshSource->Handle, false);
		AssetManager::AddMemoryOnlyAsset(staticMesh);

		RemoveMemoryAsset(node.Mesh);
		RemoveMemoryAsset(node.Source);
		node.Mesh = staticMesh->Handle;
		node.Source = meshSource->Handle;
		node.Dirty = m_Sculpting ? 2 : 0;
		m_ChunkMeshes[index] = m_ChunkMeshes[index] ? node.Mesh : AssetHandle(0);
	}

}

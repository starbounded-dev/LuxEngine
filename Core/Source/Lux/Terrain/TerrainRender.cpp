// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include <stb_image.h>
#include "Terrain.h"
#include "FastNoise.h"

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

	namespace
	{
		// The colour picture with the height picture, stretched to the full range, as its alpha. 0 if either is missing.
		AssetHandle LoadWithHeight(const std::filesystem::path& colourPath, const std::filesystem::path& heightPath)
		{
			int width = 0, height = 0, channels = 0, heightWidth = 0, heightHeight = 0;
			if (!std::filesystem::exists(heightPath))
				return 0;
			stbi_uc* colour = stbi_load(colourPath.string().c_str(), &width, &height, &channels, 4);
			stbi_uc* depth = stbi_load(heightPath.string().c_str(), &heightWidth, &heightHeight, &channels, 1);
			AssetHandle handle = 0;
			if (colour && depth && width == heightWidth && height == heightHeight)
			{
				const size_t count = (size_t)width * height;
				const auto [low, high] = std::minmax_element(depth, depth + count);
				const float scale = 255.0f / float(std::max(*high - *low, 1));
				// Rows bottom first, as textures loaded from files are.
				std::vector<uint8_t> pixels(count * 4);
				for (int y = 0; y < height; y++)
				{
					const size_t from = (size_t)(height - 1 - y) * width;
					std::memcpy(&pixels[(size_t)y * width * 4], colour + from * 4, (size_t)width * 4);
					for (int x = 0; x < width; x++)
						pixels[((size_t)y * width + x) * 4 + 3] = (uint8_t)((depth[from + x] - *low) * scale);
				}
				TextureSpecification spec;
				spec.Format = ImageFormat::RGBA;
				spec.Width = width;
				spec.Height = height;
				spec.DebugName = colourPath.filename().string();
				Ref<Texture2D> texture = Texture2D::Create(spec, Buffer(pixels.data(), (uint64_t)pixels.size()));
				texture->Handle = {};
				AssetManager::AddMemoryOnlyAsset(texture);
				handle = texture->Handle;
			}
			stbi_image_free(colour);
			stbi_image_free(depth);
			return handle;
		}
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
				// With a height picture (<name>_h.jpg) the albedo carries it in its alpha.
				if (const AssetHandle deep = LoadWithHeight(folder / (std::string(names[i]) + ".jpg"), folder / (std::string(names[i]) + "_h.jpg")))
				{
					layer.Albedo = m_HeightAlbedo[i] = deep;
					m_PlantAssets.push_back(deep);
				}
				else
					layer.Albedo = load(std::string(names[i]) + ".jpg");
				if (std::filesystem::exists(folder / (std::string(names[i]) + "_n.jpg")))
					layer.Normal = load(std::string(names[i]) + "_n.jpg");
				// The scan brings its own colour.
				// The forest floor scan is bare brown litter; tinted towards moss so woods do not read as dirt from above.
				layer.Tint = i == 0 ? glm::vec3(0.75f, 0.9f, 0.6f) : i == 2 ? glm::vec3(0.68f, 0.98f, 0.62f) : i == 1 ? glm::vec3(0.8f, 0.85f, 0.92f) : glm::vec3(0.9f);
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
				surface.Relief[i] = m_GroundDepth && layer.Albedo && layer.Albedo == m_HeightAlbedo[i];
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
			BuildSurrounds();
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

	// Land past the edge of a generated world, so that it does not end in a wall over an empty sky: it starts at
	// the edge's own heights and rises into hills and far mountains. Only drawn; nothing walks or grows there.
	void Terrain::BuildSurrounds()
	{
		constexpr float offsets[] = { 0.0f, 40.0f, 110.0f, 220.0f, 380.0f, 600.0f, 900.0f, 1300.0f, 1800.0f, 2400.0f, 3100.0f, 3900.0f, 4800.0f, 5900.0f, 7200.0f, 9000.0f };
		constexpr int rings = (int)std::size(offsets);
		const int32_t last = (int32_t)m_Resolution - 1, step = 4;
		const int side = last / step, around = side * 4;
		const float half = 0.5f * m_Size, spacing = GetSpacing();

		FastNoise ridge(97), hill(131);
		ridge.SetNoiseType(FastNoise::PerlinFractal);
		ridge.SetFractalType(FastNoise::RigidMulti);
		ridge.SetFractalOctaves(3); // finer ones are smaller than the rings are apart, and read as rubble
		ridge.SetFrequency(1.0f / 4500.0f);
		hill.SetNoiseType(FastNoise::PerlinFractal);
		hill.SetFractalOctaves(4);
		hill.SetFrequency(1.0f / 800.0f);

		// Once round the border, counter-clockwise seen from above.
		std::vector<glm::ivec2> border(around);
		std::vector<float> edge(around), smooth(around);
		for (int i = 0; i < around; i++)
		{
			const int k = (i % side) * step;
			border[i] = i < side ? glm::ivec2(0, k) : i < 2 * side ? glm::ivec2(k, last) : i < 3 * side ? glm::ivec2(last, last - k) : glm::ivec2(last - k, 0);
			edge[i] = GetSampleHeight(border[i].x, border[i].y);
		}
		// Farther out the edge's small ups and downs would draw long stripes, so they are evened out.
		for (int i = 0; i < around; i++)
		{
			float sum = 0.0f;
			for (int k = -24; k <= 24; k++)
				sum += edge[(i + k + around) % around];
			smooth[i] = sum / 49.0f;
		}

		std::vector<Vertex> vertices((size_t)rings * around);
		for (int r = 0; r < rings; r++)
		{
			const float away = offsets[r], grow = (half + away) / half;
			for (int i = 0; i < around; i++)
			{
				const glm::vec2 at = (glm::vec2(border[i]) * spacing - half) * grow;
				const float soft = glm::smoothstep(0.0f, 900.0f, away);
				const float height = glm::mix(edge[i], smooth[i], soft)
					+ soft * hill.GetNoise(at.x, at.y) * 70.0f
					+ glm::smoothstep(500.0f, 4500.0f, away) * glm::max(ridge.GetNoise(at.x, at.y) * 0.5f + 0.6f, 0.0f) * 550.0f;
				Vertex& vertex = vertices[(size_t)r * around + i];
				vertex.Position = { at.x, height, at.y };
				vertex.Texcoord = (at + half) / m_Size;
			}
		}
		for (int r = 0; r < rings; r++)
		{
			for (int i = 0; i < around; i++)
			{
				auto position = [&](int ring, int k) { return vertices[(size_t)glm::clamp(ring, 0, rings - 1) * around + (k + around) % around].Position; };
				const glm::vec3 round = position(r, i + 1) - position(r, i - 1), out = position(r + 1, i) - position(r - 1, i);
				glm::vec3 normal = glm::normalize(glm::cross(out, round) + glm::vec3(0.0f, 1.0e-4f, 0.0f));
				if (normal.y < 0.0f)
					normal = -normal;
				Vertex& vertex = vertices[(size_t)r * around + i];
				vertex.Normal = normal;
				vertex.Tangent = glm::normalize(glm::vec3(1.0f, 0.0f, 0.0f) - normal * normal.x);
				vertex.Binormal = glm::normalize(glm::vec3(0.0f, 0.0f, 1.0f) - normal * normal.z);
			}
		}
		std::vector<Lux::Index> indices;
		auto triangle = [&](uint32_t a, uint32_t b, uint32_t c)
		{
			// Upwards, whichever side of the map this is.
			const glm::vec3 normal = glm::cross(vertices[b].Position - vertices[a].Position, vertices[c].Position - vertices[a].Position);
			indices.push_back(normal.y >= 0.0f ? Lux::Index{ a, b, c } : Lux::Index{ a, c, b });
		};
		for (int r = 0; r + 1 < rings; r++)
		{
			for (int i = 0; i < around; i++)
			{
				const int next = (i + 1) % around;
				const uint32_t inner = (uint32_t)(r * around), outer = (uint32_t)((r + 1) * around);
				triangle(inner + i, outer + i, outer + next);
				triangle(inner + i, outer + next, inner + next);
			}
		}

		// The ground at the border is finer than this first ring, so a skirt hangs from it to close the slivers between.
		const uint32_t hem = (uint32_t)vertices.size();
		for (int i = 0; i < around; i++)
		{
			Vertex low = vertices[i];
			low.Position.y -= 12.0f;
			vertices.push_back(low);
		}
		for (uint32_t i = 0; i < (uint32_t)around; i++)
		{
			const uint32_t next = (i + 1) % around;
			indices.push_back({ i, hem + i, hem + next });
			indices.push_back({ i, hem + next, next });
			indices.push_back({ i, hem + next, hem + i });
			indices.push_back({ i, next, hem + next });
		}

		auto source = Ref<MeshSource>::Create(vertices, indices, glm::mat4(1.0f), false);
		source->GetMaterials().push_back(m_Material->Handle);
		source->SetIgnoresGlobalDrawDistance();
		AssetManager::AddMemoryOnlyAsset(source);
		auto mesh = Ref<StaticMesh>::Create(source->Handle, false);
		AssetManager::AddMemoryOnlyAsset(mesh);
		m_SurroundsFeature = m_FeatureMeshes.size();
		m_FeatureMeshes.push_back(mesh->Handle);
		m_FeatureAssets.insert(m_FeatureAssets.end(), { source->Handle, mesh->Handle });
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
		auto splitWithin = [&](uint32_t level) { return 2.5f * chunkSize * float(1u << level); }; // far enough that the change to finer ground is hard to see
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

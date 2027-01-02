// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include <stb_image.h>
#include "Terrain.h"
#include <glm/gtc/packing.hpp>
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
		constexpr float k_FullRelief = 4.0f;
		constexpr float k_EndRelief = 18.0f;
		constexpr float k_HeightBlend = 0.18f;
		constexpr float k_GroundRelief = 0.08f;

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
		m_GroundHeight.clear();
		m_GroundSide = 0;
		m_FarTiles.clear();
		m_PlantMeshes.clear();
		m_ChunkMeshes.clear();
		m_Nodes.clear();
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
		FinishPlanting(); // placement reads whether there are blades
		m_FarGrass = colors;
		m_ReliefDirty = true;
		m_LayersDirty = true;
	}

	glm::vec4 Terrain::BlendLayerWeights(glm::vec2 uv, glm::vec3 world, glm::vec4 weights) const
	{
		float heights[LayerCount];
		bool anyHeight = false;
		const glm::vec2 point(world.x, world.z);
		const glm::vec2 offset(0.28f * MeadowOffset(point / 3.7f), 0.74f * MeadowOffset(point / 17.0f));
		for (uint32_t layer = 0; layer < LayerCount; layer++)
		{
			heights[layer] = 0.5f;
			const auto& map = m_Relief[layer];
			if (map.empty())
				continue;
			anyHeight = true;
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
			heights[layer] = glm::mix(glm::mix(sample(base.x, base.y), sample(base.x + 1, base.y), f.x),
				glm::mix(sample(base.x, base.y + 1), sample(base.x + 1, base.y + 1), f.x), f.y) / 255.0f;
		}
		if (!anyHeight)
			return weights;
		float scores[LayerCount];
		float maxScore = 0.0f;
		for (uint32_t layer = 0; layer < LayerCount; layer++)
		{
			scores[layer] = weights[layer] > 1.0e-4f ? weights[layer] + heights[layer] : 0.0f;
			maxScore = std::max(maxScore, scores[layer]);
		}
		glm::vec4 blend(0.0f);
		float sum = 0.0f;
		for (uint32_t layer = 0; layer < LayerCount; layer++)
		{
			blend[layer] = weights[layer] > 1.0e-4f ? std::max(scores[layer] - maxScore + k_HeightBlend, 0.0f) : 0.0f;
			sum += blend[layer];
		}
		return blend / std::max(sum, 1.0e-4f);
	}

	float Terrain::SampleRelief(glm::vec2 uv, glm::vec3 world, glm::vec4 weights) const
	{
		const float fade = 1.0f - glm::smoothstep(k_FullRelief, k_EndRelief, glm::distance(world, m_ReliefCamera));
		if (fade <= 0.0f)
			return 0.0f;
		weights = BlendLayerWeights(uv, world, weights);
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

	float Terrain::SampleDrawnOffset(float x, float z, glm::vec3 world, glm::vec4 weights) const
	{
		const float fade = 1.0f - glm::smoothstep(k_FullRelief, k_EndRelief, glm::distance(world, m_ReliefCamera));
		if (fade <= 0.0f)
			return 0.0f;
		if (!m_HasPlants)
		{
			const glm::vec2 uv((x + 0.5f * m_Size) / m_Size, 1.0f - (z + 0.5f * m_Size) / m_Size);
			return SampleRelief(uv, world, weights);
		}
		weights = BlendLayerWeights(glm::vec2((x + 0.5f * m_Size) / m_Size, 1.0f - (z + 0.5f * m_Size) / m_Size), world, weights);
		const float up = GetSampleNormal(int32_t(std::round((x + 0.5f * m_Size) / GetSpacing())),
			int32_t(std::round((z + 0.5f * m_Size) / GetSpacing()))).y;
		const float gentle = glm::smoothstep(0.52f, 0.72f, up);
		float height = 0.0f;
		if (m_GroundSide > 0 && !m_GroundHeight.empty())
		{
			const float tile = 4.0f;
			float u = x / tile, v = z / tile;
			u = (u - std::floor(u)) * float(m_GroundSide);
			v = (v - std::floor(v)) * float(m_GroundSide);
			const int a = int(std::floor(u)), b = int(std::floor(v));
			auto texel = [&](int i, int j)
			{
				return float(m_GroundHeight[(size_t)((j % m_GroundSide + m_GroundSide) % m_GroundSide) * m_GroundSide
					+ (i % m_GroundSide + m_GroundSide) % m_GroundSide]) / 255.0f;
			};
			height = glm::mix(glm::mix(texel(a, b), texel(a + 1, b), u - float(a)),
				glm::mix(texel(a, b + 1), texel(a + 1, b + 1), u - float(a)), v - float(b)) - 0.5f;
		}
		else
		{
			height = 0.55f * MeadowOffset(glm::vec2(x, z) / 1.7f) + 0.45f * MeadowOffset(glm::vec2(x, z) / 0.55f);
		}
		return k_GroundRelief * height * gentle * fade * (weights.x + weights.z + weights.w);
	}

	bool Terrain::GetDrawnHeight(float x, float z, float& outHeight) const
	{
		if (!GetHeight(x, z, outHeight))
			return false;
		const float gridX = (x + 0.5f * m_Size) / GetSpacing();
		const float gridZ = (z + 0.5f * m_Size) / GetSpacing();
		const int32_t cellX = std::min((int32_t)gridX, (int32_t)m_Resolution - 2);
		const int32_t cellZ = std::min((int32_t)gridZ, (int32_t)m_Resolution - 2);
		const float fx = gridX - float(cellX);
		const float fz = gridZ - float(cellZ);
		const glm::vec4 w00 = glm::unpackUnorm4x8(GetSampleWeights(cellX, cellZ));
		const glm::vec4 w10 = glm::unpackUnorm4x8(GetSampleWeights(cellX + 1, cellZ));
		const glm::vec4 w01 = glm::unpackUnorm4x8(GetSampleWeights(cellX, cellZ + 1));
		const glm::vec4 w11 = glm::unpackUnorm4x8(GetSampleWeights(cellX + 1, cellZ + 1));
		const glm::vec4 weights = glm::mix(glm::mix(w00, w10, fx), glm::mix(w01, w11, fx), fz);
		const glm::vec3 local(x, outHeight, z);
		const glm::vec3 world = glm::vec3(m_ReliefTransform * glm::vec4(local, 1.0f));
		outHeight += SampleDrawnOffset(x, z, world, weights);
		if (m_HasPlants && m_RockSide > 0 && !m_RockHeight.empty())
		{
			const glm::vec3 normal = GetSampleNormal(cellX, cellZ);
			const float steep = glm::smoothstep(0.68f, 0.52f, normal.y);
			const float away = glm::distance(glm::vec2(world.x, world.z), glm::vec2(m_ReliefCamera.x, m_ReliefCamera.z));
			if (steep > 0.0f && away < 160.0f)
			{
				auto rock = [&](float u, float v)
				{
					const auto texel = [&](int a, int b)
					{
						return float(m_RockHeight[(size_t)((b % m_RockSide + m_RockSide) % m_RockSide) * m_RockSide
							+ (a % m_RockSide + m_RockSide) % m_RockSide]) / 255.0f;
					};
					const float px = u * float(m_RockSide), py = v * float(m_RockSide);
					const int a = int(std::floor(px)), b = int(std::floor(py));
					return glm::mix(glm::mix(texel(a, b), texel(a + 1, b), px - float(a)),
						glm::mix(texel(a, b + 1), texel(a + 1, b + 1), px - float(a)), py - float(b));
				};
				const float fromX = normal.x * normal.x / std::max(normal.x * normal.x + normal.z * normal.z, 1.0e-4f);
				auto side = [&](float across) { return 0.7f * rock(across / 28.0f, outHeight / 28.0f) + 0.3f * rock(across / 12.0f, outHeight / 12.0f); };
				outHeight += normal.y * (glm::mix(side(x), side(z), fromX) - 0.5f) * 6.0f * steep;
			}
		}
		return true;
	}

	glm::vec3 Terrain::UpdateRenderData(const glm::vec3& cameraPosition, const glm::mat4& transform)
	{
		const bool hasRelief = m_HasPlants || std::any_of(m_Relief.begin(), m_Relief.end(), [](const auto& map) { return !map.empty(); });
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
			surface.GeneratedWorldSize = m_HasPlants ? m_Size : 0.0f;
			for (uint32_t i = 0; i < LayerCount; i++)
			{
				const TerrainLayer& layer = m_Layers[i];
				surface.Albedo[i] = layer.Albedo;
				surface.Relief[i] = m_GroundDepth && layer.Albedo && layer.Albedo == m_HeightAlbedo[i];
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

		if (m_HasPlants && m_Nodes.empty())
		{
			int width = 0, height = 0, channels = 0;
			const std::string file = (Project::GetActiveAssetDirectory() / "World" / "cliff_h.jpg").string();
			stbi_uc* pixels = stbi_load(file.c_str(), &width, &height, &channels, 1);
			// Averaged down to about what the cut mesh can hold (vertices 0.8 m apart), or each one would take a single
			// texel and the face would be noise; then stretched back over the whole range.
			m_RockSide = pixels && width == height && width >= 64 ? 64 : 0;
			std::vector<float> averaged((size_t)m_RockSide * m_RockSide, 0.0f);
			const int block = m_RockSide ? width / m_RockSide : 0;
			for (int y = 0; y < m_RockSide * block; y++)
				for (int x = 0; x < m_RockSide * block; x++)
					averaged[(size_t)(y / block) * m_RockSide + x / block] += pixels[(size_t)y * width + x];
			stbi_image_free(pixels);
			m_RockHeight.clear();
			if (m_RockSide)
			{
				const auto [low, high] = std::minmax_element(averaged.begin(), averaged.end());
				for (const float value : averaged)
					m_RockHeight.push_back((uint8_t)(255.0f * (value - *low) / std::max(*high - *low, 1.0f)));
			}
			int groundWidth = 0, groundHeight = 0, groundChannels = 0;
			const std::string groundFile = (Project::GetActiveAssetDirectory() / "World" / "ground_h.jpg").string();
			stbi_uc* groundPixels = stbi_load(groundFile.c_str(), &groundWidth, &groundHeight, &groundChannels, 1);
			m_GroundSide = groundPixels && groundWidth == groundHeight && groundWidth >= 64 ? 64 : 0;
			m_GroundHeight.clear();
			if (m_GroundSide)
			{
				std::vector<float> groundAveraged((size_t)m_GroundSide * m_GroundSide, 0.0f);
				const int groundBlock = groundWidth / m_GroundSide;
				for (int y = 0; y < m_GroundSide * groundBlock; y++)
					for (int x = 0; x < m_GroundSide * groundBlock; x++)
						groundAveraged[(size_t)(y / groundBlock) * m_GroundSide + x / groundBlock] += groundPixels[(size_t)y * groundWidth + x];
				const auto [low, high] = std::minmax_element(groundAveraged.begin(), groundAveraged.end());
				for (const float value : groundAveraged)
					m_GroundHeight.push_back((uint8_t)(255.0f * (value - *low) / std::max(*high - *low, 1.0f)));
			}
			stbi_image_free(groundPixels);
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
			m_Refined.assign(m_Nodes.size(), 0);
		}

		const uint32_t chunks = GetChunksPerSide();
		const float extent = GetSpacing() * ChunkQuads;
		const bool invertible = std::abs(glm::determinant(transform)) > 1e-8f;
		const glm::mat4 inverse = invertible ? glm::inverse(transform) : glm::mat4(1.0f);
		const glm::vec3 local = glm::vec3(inverse * glm::vec4(m_ReliefCamera, 1.0f));
		const glm::vec2 center = glm::vec2(local.x, local.z) + m_Size * 0.5f;
		const glm::mat3 rows = glm::transpose(glm::mat3(inverse));
		const float radius = k_EndRelief * std::max(glm::length(rows[0]), glm::length(rows[2]));
		const bool nearTerrain = hasRelief && invertible && local.y >= GetMinLocalHeight() - k_EndRelief * glm::length(rows[1])
			&& local.y <= GetMinLocalHeight() + m_MaxHeight + k_EndRelief * glm::length(rows[1]);
		for (uint32_t z = 0; z < chunks; z++)
		{
			for (uint32_t x = 0; x < chunks; x++)
			{
				const size_t chunk = (size_t)z * chunks + x;
				if (refresh || m_Nodes[chunk].Dirty)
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
						if (m_HasPlants)
							refine = std::abs(local.y - std::clamp(local.y, low, high)) <= k_EndRelief * glm::length(rows[1]);
						else
							refine = (paint & mask) != 0 && std::abs(local.y - std::clamp(local.y, low, high)) <= k_EndRelief * glm::length(rows[1]);
					}
					if (refresh && (refine || m_Refined[chunk]))
						m_Nodes[chunk].Dirty = 1;
					m_Refined[chunk] = refine;
				}
			}
		}
		const glm::vec3 viewer = glm::vec3(inverse * glm::vec4(cameraPosition, 1.0f));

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
		return viewer;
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
			// Rock depth comes on within 90 m and goes past 160, so walking along the edge does not rebuild each step.
			if (level == 0 && m_HasPlants && !m_RockHeight.empty() && (m_Nodes[node].Detailed ? away > 160.0f : away < 90.0f))
			{
				m_Nodes[node].Detailed = !m_Nodes[node].Detailed;
				m_Nodes[node].Dirty = 1;
			}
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

	namespace
	{
		constexpr uint32_t RockCuts = 6; // pieces along a 4.9 m quad: a vertex every 0.8 m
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

		// Rock up close: steep quads are cut finer and pushed in and out by the cliff scan's own height, projected
		// from the side (triplanar displacement mapping: Weiss, Bayer and Westermann, Eurographics 2020). The push
		// fades to nothing on gentle ground and at the node's border, so no gap can open beside an uncut quad.
		const bool detail = node.Detailed && node.Level == 0 && !m_RockHeight.empty();
		auto steepness = [&](int32_t x, int32_t z)
		{
			const int32_t i = x - int32_t(node.X * ChunkQuads), j = z - int32_t(node.Z * ChunkQuads);
			if (i <= 0 || j <= 0 || i >= (int32_t)ChunkQuads || j >= (int32_t)ChunkQuads)
				return 0.0f;
			return glm::smoothstep(0.68f, 0.52f, GetSampleNormal(x, z).y);
		};
		auto rock = [&](float u, float v)
		{
			const auto texel = [&](int a, int b) { return (float)m_RockHeight[(size_t)((b % m_RockSide + m_RockSide) % m_RockSide) * m_RockSide + (a % m_RockSide + m_RockSide) % m_RockSide] / 255.0f; };
			const float x = u * m_RockSide, y = v * m_RockSide;
			const int a = (int)std::floor(x), b = (int)std::floor(y);
			return glm::mix(glm::mix(texel(a, b), texel(a + 1, b), x - a), glm::mix(texel(a, b + 1), texel(a + 1, b + 1), x - a), y - b);
		};
		// The ground at a point between samples (in samples), as the two triangles of its quad have it, plus the rock.
		auto surface = [&](float x, float z)
		{
			const int32_t i = (int32_t)std::floor(x), j = (int32_t)std::floor(z);
			const float a = x - i, b = z - j;
			auto at = [&](auto&& value)
			{
				return a > b ? value(i, j) * (1.0f - a) + value(i + 1, j) * (a - b) + value(i + 1, j + 1) * b
					: value(i, j) * (1.0f - b) + value(i, j + 1) * (b - a) + value(i + 1, j + 1) * a;
			};
			glm::vec3 position(x * spacing - half, at([&](int32_t p, int32_t q) { return GetSampleHeight(p, q); }), z * spacing - half);
			const float weight = at(steepness);
			if (weight > 0.0f)
			{
				const glm::vec3 normal = glm::normalize(at([&](int32_t p, int32_t q) { return GetSampleNormal(p, q); }));
				const float fromX = normal.x * normal.x / std::max(normal.x * normal.x + normal.z * normal.z, 1e-4f);
				// The scan once over 28 m for ledges and blocks, and again at the size it is painted (12 m).
				auto side = [&](float across) { return 0.7f * rock(across / 28.0f, position.y / 28.0f) + 0.3f * rock(across / 12.0f, position.y / 12.0f); };
				position += normal * (glm::mix(side(position.x), side(position.z), fromX) - 0.5f) * 6.0f * weight;
			}
			return position;
		};
		auto cut = [&](int32_t x, int32_t z)
		{
			return steepness(x, z) > 0.0f || steepness(x + 1, z) > 0.0f || steepness(x, z + 1) > 0.0f || steepness(x + 1, z + 1) > 0.0f;
		};
		auto refine = [&](int32_t x, int32_t z)
		{
			const uint32_t first = (uint32_t)vertices.size();
			constexpr float part = 1.0f / RockCuts;
			for (uint32_t j = 0; j <= RockCuts; j++)
			{
				for (uint32_t i = 0; i <= RockCuts; i++)
				{
					const float u = x + i * part, v = z + j * part;
					Vertex vertex;
					vertex.Position = surface(u, v);
					vertex.Normal = glm::normalize(glm::cross(surface(u, v + part) - surface(u, v - part), surface(u + part, v) - surface(u - part, v)));
					vertex.Tangent = glm::normalize(glm::vec3(1.0f, 0.0f, 0.0f) - vertex.Normal * vertex.Normal.x);
					vertex.Binormal = glm::normalize(glm::vec3(0.0f, 0.0f, 1.0f) - vertex.Normal * vertex.Normal.z);
					vertex.Texcoord = { u * uvScale, v * uvScale };
					vertices.push_back(vertex);
				}
			}
			for (uint32_t j = 0; j < RockCuts; j++)
			{
				for (uint32_t i = 0; i < RockCuts; i++)
				{
					const uint32_t a = first + j * (RockCuts + 1) + i, b = a + 1, c = a + RockCuts + 1, d = c + 1;
					indices.push_back({ a, c, d });
					indices.push_back({ a, d, b });
				}
			}
		};

		for (uint32_t j = 0; j < ChunkQuads; j++)
		{
			for (uint32_t i = 0; i < ChunkQuads; i++)
			{
				const uint32_t v00 = j * side + i;
				const uint32_t v10 = v00 + 1;
				const uint32_t v01 = v00 + side;
				const uint32_t v11 = v01 + 1;
				const int32_t nearX = int32_t(node.X * ChunkQuads + i), nearZ = int32_t(node.Z * ChunkQuads + j);
				const bool cliffCell = m_HasPlants && detail && cut(nearX, nearZ);
				if (m_Refined[index] && !cliffCell)
				{
					const Vertex a = vertices[v00], b = vertices[v10], c = vertices[v01], d = vertices[v11];
					// Exclude cells whose world-space bounds miss the fade sphere, including on steep slopes.
					const auto world = [&](glm::vec3 p) { return glm::vec3(m_ReliefTransform * glm::vec4(p, 1.0f)); };
					const glm::vec3 wa = world(a.Position), wb = world(b.Position), wc = world(c.Position), wd = world(d.Position);
					const glm::vec3 lo = glm::min(glm::min(wa, wb), glm::min(wc, wd));
					const glm::vec3 hi = glm::max(glm::max(wa, wb), glm::max(wc, wd));
					if (glm::distance(m_ReliefCamera, glm::clamp(m_ReliefCamera, lo, hi)) < k_EndRelief)
					{
						const int x = int(node.X * ChunkQuads + i), z = int(node.Z * ChunkQuads + j);
						auto paint = [&](int u, int v) { return glm::unpackUnorm4x8(GetSampleWeights(u, v)); };
						const auto w00 = paint(x, z), w01 = paint(x, z + 1), w10 = paint(x + 1, z), w11 = paint(x + 1, z + 1);
						const float worldSpacing = spacing * std::max(glm::length(glm::vec3(m_ReliefTransform[0])), glm::length(glm::vec3(m_ReliefTransform[2])));
						const uint32_t divisions = uint32_t(std::clamp(std::ceil(worldSpacing * (m_HasPlants ? 4.0f : 12.0f)), 1.0f, m_HasPlants ? 12.0f : 24.0f));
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
								vertex.Position.y += SampleDrawnOffset(vertex.Position.x, vertex.Position.z, world(vertex.Position), weights) / glm::length(glm::vec3(m_ReliefTransform[1]));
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
				const int32_t x = int32_t(node.X * ChunkQuads + i), z = int32_t(node.Z * ChunkQuads + j);
				if (detail && cut(x, z) && !IsHole(vertices[v00].Position.x, vertices[v00].Position.z) && !IsHole(vertices[v10].Position.x, vertices[v10].Position.z)
					&& !IsHole(vertices[v01].Position.x, vertices[v01].Position.z) && !IsHole(vertices[v11].Position.x, vertices[v11].Position.z))
				{
					refine(x, z);
					continue;
				}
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

		auto meshSource = Ref<MeshSource>::Create(vertices, indices, glm::mat4(1.0f), full && !m_Refined[index]);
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
		// Painted chunks are always selected, even on their first build. Streamed children
		// must wait for their siblings before replacing the parent.
		if (!m_HasPlants || m_ChunkMeshes[index])
			m_ChunkMeshes[index] = node.Mesh;
	}

}

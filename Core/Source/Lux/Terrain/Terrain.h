// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Asset/Asset.h"
#include "Lux/Core/Ref.h"
#include "Lux/Renderer/MaterialAsset.h"
#include "Lux/Renderer/Texture.h"

#include <glm/glm.hpp>

#include <array>
#include <filesystem>
#include <vector>

namespace Lux {

	class StreamReader;
	class StreamWriter;

	// One painted ground layer. Without an albedo map the tint is the colour.
	struct TerrainLayer
	{
		AssetHandle Albedo = 0;
		AssetHandle Normal = 0;
		AssetHandle SurfaceMap = 0; // Linear RGB roughness, height, ambient occlusion
		glm::vec3 Tint{ 1.0f }; // sRGB, multiplies the albedo map
		float Roughness = 0.9f;
		float TileSize = 4.0f;  // metres one texture repeat covers
	};

	enum class TerrainBrushMode : uint8_t { Raise = 0, Lower, Smooth, Flatten, Paint };

	struct TerrainBrush
	{
		TerrainBrushMode Mode = TerrainBrushMode::Raise;
		float Radius = 10.0f;   // metres
		float Strength = 0.5f;  // 0..1
		uint32_t Layer = 0;     // Paint
		float FlattenHeight = 0.0f; // local metres, Flatten
	};

	// Sample range, Max excluded. Empty when Max <= Min.
	struct TerrainRect
	{
		glm::ivec2 Min{ 0 };
		glm::ivec2 Max{ 0 };
		bool IsEmpty() const { return Max.x <= Min.x || Max.y <= Min.y; }
		void Include(const TerrainRect& other);
	};

	// The samples of one rect, for undo.
	struct TerrainPatch
	{
		TerrainRect Rect;
		std::vector<uint16_t> Heights;
		std::vector<uint32_t> Weights;
		size_t GetBytes() const { return Heights.size() * sizeof(uint16_t) + Weights.size() * sizeof(uint32_t); }
	};

	// A square heightmap with four painted layers (.lterrain). In local space it is centred on the
	// origin in X and Z, sample (i, j) at (-Size/2 + i * spacing, -Size/2 + j * spacing), and heights run
	// from -MaxHeight/4 to 3 MaxHeight/4, so a new terrain is flat at y = 0 and can be dug into.
	class Terrain : public Asset
	{
	public:
		static constexpr uint32_t ChunkQuads = 64;
		static constexpr uint32_t MaxResolution = 2049;
		static constexpr uint32_t LayerCount = 4;

		// Resolution is samples per side: 64 n + 1, rounded and clamped to that.
		explicit Terrain(uint32_t resolution = 1025, float size = 1024.0f, float maxHeight = 200.0f);
		~Terrain() override;

		static AssetType GetStaticType() { return AssetType::Terrain; }
		AssetType GetAssetType() const override { return GetStaticType(); }

		uint32_t GetResolution() const { return m_Resolution; }
		float GetSize() const { return m_Size; }
		float GetMaxHeight() const { return m_MaxHeight; }
		float GetSpacing() const { return m_Size / float(m_Resolution - 1); }
		float GetMinLocalHeight() const { return -0.25f * m_MaxHeight; }
		uint32_t GetChunksPerSide() const { return (m_Resolution - 1) / ChunkQuads; }

		float GetSampleHeight(int32_t x, int32_t z) const; // local metres; clamped to the edge
		glm::vec3 GetSampleNormal(int32_t x, int32_t z) const;
		// Height on the rendered and collided triangles at a local position. False outside the terrain.
		bool GetHeight(float x, float z, float& outHeight) const;
		// First hit of a local-space ray; `direction` need not be normalized (outDistance is in its units).
		bool Raycast(const glm::vec3& origin, const glm::vec3& direction, float& outDistance) const;
		uint32_t GetSampleWeights(int32_t x, int32_t z) const; // RGBA8, one byte per layer, sum 255

		// One brush step at a local position over `deltaTime` seconds. Returns the samples it changed.
		TerrainRect ApplyBrush(const TerrainBrush& brush, float x, float z, float deltaTime);

		TerrainPatch CopyPatch(const TerrainRect& rect) const;
		// The patch `source` held over `rect` (a whole-terrain copy taken before a stroke).
		TerrainPatch CropPatch(const TerrainPatch& source, const TerrainRect& rect) const;
		void ApplyPatch(const TerrainPatch& patch);
		TerrainRect GetFullRect() const { return { { 0, 0 }, { (int32_t)m_Resolution, (int32_t)m_Resolution } }; }

		const std::array<TerrainLayer, LayerCount>& GetLayers() const { return m_Layers; }
		void SetLayer(uint32_t index, const TerrainLayer& layer);

		bool IsDirty() const { return m_Dirty; }
		void SetDirty(bool dirty) { m_Dirty = dirty; }
		// Bumped when a height changes (collision and picking caches).
		uint64_t GetHeightRevision() const { return m_HeightRevision; }
		uint64_t GetWeightRevision() const { return m_WeightRevision; }

		void Serialize(StreamWriter& stream) const;
		// False, leaving the terrain unchanged, when the data is not a terrain this build can read.
		bool Deserialize(StreamReader& stream, uint64_t size);

		// While true, rebuilt chunks have no LODs or meshlets; clearing it builds them.
		void SetSculpting(bool sculpting) { m_Sculpting = sculpting; }

		// -- Render data (main thread, TerrainRender.cpp) ---------------------------------------
		// Builds or rebuilds what changed: a static mesh per chunk, the weight texture and the material.
		// The blade grass on each layer, seen from too far for blades (linear; 0 for none).
		void SetFarGrass(const std::array<glm::vec3, LayerCount>& colors);
		void UpdateRenderData(const glm::vec3& cameraPosition, const glm::mat4& transform);
		void BakeDisplacement(uint32_t index, const std::filesystem::path& path);
		void ReleaseRenderData();
		const std::vector<AssetHandle>& GetChunkMeshes() const { return m_ChunkMeshes; }
		const Ref<MaterialTable>& GetMaterialTable() const { return m_MaterialTable; }
		// The paint weights as a texture, one byte per layer.
		const Ref<Texture2D>& GetWeightTexture() const { return m_WeightTexture; }

	private:
		size_t Index(int32_t x, int32_t z) const;
		void MarkRect(const TerrainRect& rect, bool heights, bool weights);
		void BuildChunk(uint32_t chunkX, uint32_t chunkZ, bool refine);
		float SampleRelief(glm::vec2 uv, glm::vec3 world, glm::vec4 weights) const;
		static constexpr uint32_t ReliefSide = 32;
		std::array<std::vector<uint8_t>, LayerCount> m_Relief;
		std::vector<uint8_t> m_Refined;
		glm::vec3 m_ReliefCamera{ 0.0f };
		glm::mat4 m_ReliefTransform{ 1.0f };
		bool m_ReliefDirty = true;

		uint32_t m_Resolution;
		float m_Size;
		float m_MaxHeight;
		std::vector<uint16_t> m_Heights;
		std::vector<uint32_t> m_Weights;
		std::array<TerrainLayer, LayerCount> m_Layers;
		bool m_Dirty = false;
		uint64_t m_HeightRevision = 1;
		uint64_t m_WeightRevision = 0;

		std::vector<AssetHandle> m_ChunkMeshes;       // static mesh per chunk, memory only
		std::vector<AssetHandle> m_ChunkMeshSources;
		std::vector<uint8_t> m_ChunkDirty;
		Ref<Texture2D> m_WeightTexture;
		Ref<MaterialAsset> m_Material;
		Ref<MaterialTable> m_MaterialTable;
		bool m_Sculpting = false;
		bool m_WeightsDirty = true;
		bool m_LayersDirty = true;
		std::array<glm::vec3, LayerCount> m_FarGrass{};
	};

}

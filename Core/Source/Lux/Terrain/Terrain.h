// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include <unordered_set>
#include "Lux/Asset/Asset.h"
#include "Lux/Core/Ref.h"
#include "Lux/Renderer/MaterialAsset.h"
#include "Lux/Renderer/Mesh.h"
#include "Lux/Renderer/Texture.h"

#include <glm/glm.hpp>

#include <array>
#include <filesystem>
#include <functional>
#include <memory>
#include <future>
#include <vector>

namespace Lux {


	class StreamReader;
	class StreamWriter;
	struct WorldMap;
	struct WorldTuning;
	class RenderScene;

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
		// Height of the drawn ground at a local position, including painted relief and generated-world
		// near displacement at the last camera UpdateRenderData used. Physics, picking and GetHeight stay
		// on the sculpted field. Blade grass still samples that field until its placement reads this.
		bool GetDrawnHeight(float x, float z, float& outHeight) const;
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

		// Takes the shape of a generated world, resampled to this terrain's resolution and size, and paints
		// grass, rock, woods and snow by height and slope. Full-size lake beds stay under the water surface.
		// `heightScale` shrinks the heights and `terrace` rounds them to steps of that many metres, both for a
		// small model of the world, such as a map screen.
		void ImportWorldMap(const WorldMap& map, float heightScale = 1.0f, float terrace = 0.0f);

		const std::array<TerrainLayer, LayerCount>& GetLayers() const { return m_Layers; }
		void SetLayer(uint32_t index, const TerrainLayer& layer);
		// What has been sculpted and painted on a generated world since it was built, as text for the scene file;
		// empty when nothing has. Applied to another build, of any seed, it raises and lowers the same places.
		std::string EncodeEdits() const;
		void ApplyEdits(const std::string& edits);

		// The world this terrain was built from, when BuildGeneratedTerrain made it.
		const WorldMap* GetSourceWorld() const { return m_SourceWorld.get(); }
		void SetSourceWorld(std::shared_ptr<const WorldMap> world) { m_SourceWorld = std::move(world); }

		// Depth up close on layers that have a height (TerrainComponent::GroundDepth).
		void SetGroundDepth(bool enabled) { m_LayersDirty |= enabled != m_GroundDepth; m_GroundDepth = enabled; }

		// Trees, rocks and grass around `camera` (world), on a generated world. TerrainPlants.cpp.
		void SyncPlants(RenderScene& renderScene, const glm::mat4& transform, const glm::vec3& camera, uint64_t owner, bool visible);
		// How wooded a spot is, 0 to 1. Local position; `up` is the ground normal's y.
		static float ForestDensity(uint32_t seed, float x, float z, float height, float up);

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
		// The blade grass on each layer, seen from too far for blades (linear; 0 for none).
		void SetFarGrass(const std::array<glm::vec3, LayerCount>& colors);
		// Builds or rebuilds what changed: the ground meshes, the weight texture and the material. A generated world
		// draws distant ground as a quadtree of coarser meshes and drops the meshes it has moved away from.
		// A generated world builds its meshes around it first, over several frames.
		glm::vec3 UpdateRenderData(const glm::vec3& cameraPosition, const glm::mat4& transform);
		void BakeDisplacement(uint32_t index, const std::filesystem::path& path);
		void ReleaseRenderData();
		// One entry per quadtree node, 0 when that node is not drawn.
		const std::vector<AssetHandle>& GetChunkMeshes() const { return m_ChunkMeshes; }
		const std::vector<AssetHandle>& GetFeatureMeshes() const { return m_FeatureMeshes; }
		// Ray tracing only holds the ground near the viewer (local), and none of the far forest: they would fill video memory.
		bool IsChunkRayTraced(size_t chunk, const glm::vec3& viewer) const;
		std::vector<uint8_t> GetFarForestFeatures() const; // one per feature mesh, 1: far forest
		// A far-forest tile that real trees stand in for right now.
		bool IsFeatureHidden(size_t index) const { return m_HiddenFeatures.contains(index); }
		// Marks left on a generated world (local coordinates): a footprint or a piece of tyre track.
		void AddTrack(float x, float z, float yaw, bool tyre);
		// Fells the tree nearest the point, within 4 m; false if none stands there.
		bool CutTree(float x, float z);
		const Ref<MaterialTable>& GetMaterialTable() const { return m_MaterialTable; }
		// The paint weights as a texture, one byte per layer.
		const Ref<Texture2D>& GetWeightTexture() const { return m_WeightTexture; }

	private:
		size_t Index(int32_t x, int32_t z) const;
		void BuildPlantMeshes();
		void BuildRoadMeshes();
		void BuildCaveMeshes();
		void BuildFarForest();
		void BuildSurrounds();
		void BuildFarTile(int32_t tile);
		void AppendFarTrees(int32_t tx, int32_t tz, std::vector<Vertex>& vertices, std::vector<Lux::Index>& indices) const;
		// Which far-forest meshes are wanted around `viewer` (local), and which are shown. Frees distant ones.
		void UpdateFarForest(const glm::vec3& viewer, std::vector<std::pair<float, int32_t>>& pieces);
		void FreeFarTile(int32_t tile);
		bool PlantSpot(uint32_t layer, float cell, int32_t cx, int32_t cz, uint32_t& random, glm::vec3& at, float& up) const;
		bool IsOpenGround(const glm::vec3& at) const;
		float TreeChance(const glm::vec3& at, float up) const;
		// Adds a plain one-colour memory mesh to the feature meshes.
		void AddFeatureMesh(const std::vector<Vertex>& vertices, const std::vector<Lux::Index>& indices, const glm::vec3& colour, AssetHandle texture = 0, bool cutout = true, AssetHandle normal = 0);
		AssetHandle m_ImpostorTexture = 0;
		bool IsUnderWater(float x, float z, float height) const;
		bool IsRoad(float x, float z) const;
		// The floor of the cave passage under or over this point.
	public:
		bool GetCaveFloor(float x, float z, float& outFloor, float margin = 0.0f, float* roof = nullptr) const;
		// Is the ground here inside a cave passage, so it must be left open?
		bool IsHole(float x, float z) const;
		// Surfaces that are not the height field but can be stood on: cave floors and walls, and roads where they
		// ride above the ground, as bridges. Three corners a triangle, local coordinates.
		std::vector<glm::vec3> GetSolidTriangles() const;

	private:
		void MarkRect(const TerrainRect& rect, bool heights, bool weights);
		float SampleRelief(glm::vec2 uv, glm::vec3 world, glm::vec4 weights) const;
		float SampleDrawnOffset(float x, float z, glm::vec3 world, glm::vec4 weights) const;
		glm::vec4 BlendLayerWeights(glm::vec2 uv, glm::vec3 world, glm::vec4 weights) const;
		static constexpr uint32_t ReliefSide = 32;
		std::array<std::vector<uint8_t>, LayerCount> m_Relief;
		std::vector<uint8_t> m_Refined;
		glm::vec3 m_ReliefCamera{ 0.0f };
		glm::mat4 m_ReliefTransform{ 1.0f };
		bool m_ReliefDirty = true;
		void BuildNode(uint32_t node, bool full);
		void UpdateGround(const glm::vec3& viewer, std::vector<std::pair<float, int32_t>>& pieces);

		uint32_t m_Resolution;
		float m_Size;
		float m_MaxHeight;
		std::vector<uint16_t> m_Heights;
		std::vector<uint32_t> m_Weights;
		std::array<TerrainLayer, LayerCount> m_Layers;
		std::array<AssetHandle, LayerCount> m_HeightAlbedo{}; // albedos loaded with a height in their alpha
		bool m_GroundDepth = true;
		std::shared_ptr<const WorldMap> m_SourceWorld;
		// shortcut: a second copy of a generated world's ground (25 MB), to tell what was edited since.
		std::vector<uint16_t> m_BuiltHeights;
		std::vector<uint32_t> m_BuiltWeights;
		bool m_Dirty = false;
		uint64_t m_HeightRevision = 1;
		uint64_t m_WeightRevision = 0;

		struct PlantInstance
		{
			uint64_t ID;
			uint32_t Mesh;
			glm::mat4 Transform; // local
		};
		// Waits for plants being placed on another thread; call before changing what they are placed from.
		void FinishPlanting();
		bool m_HasPlants = false;
		uint32_t m_PlantSeed = 0;
		std::vector<glm::vec3> m_LakeRects; // pairs: (min x, surface, min z), (max x, surface, max z), local
		std::vector<glm::vec3> m_RiverPieces; // pairs: the two ends of a straight piece, y the surface, local
		std::vector<float> m_RiverHalves;     // half the width of each piece
		std::vector<AssetHandle> m_PlantMeshes, m_PlantAssets; // memory only
		std::vector<uint8_t> m_RoadAt; // the world map's, m_RoadSide samples per side
		uint32_t m_RoadSide = 0;
		std::vector<std::vector<glm::vec3>> m_Roads; // local centre lines
		std::vector<float> m_RoadWidths;
		std::vector<glm::vec3> m_Arches; // rock arches: the middle of each at ground level, local
		std::vector<glm::vec4> m_Falls; // two per waterfall: its top and foot, local, w the width
		// The mesh of rock arch `index`, drawn and stood on alike.
		void ShapeArch(size_t index, std::vector<struct Vertex>& vertices, std::vector<struct Index>& indices) const;

		std::vector<std::vector<glm::vec3>> m_Tunnels; // where roads run under the ground: local floor lines
		std::vector<float> m_TunnelHalves;            // half the width of each
		std::vector<std::vector<glm::vec3>> m_Caves; // local floor lines
		std::vector<glm::vec4> m_CaveBounds;         // min x, min z, max x, max z of each
		struct FarTile
		{
			size_t Feature = SIZE_MAX; // its place in m_FeatureMeshes
			bool Pending = true; // not built yet
			AssetHandle Assets[3]{};
			// A group's mesh is gathered one tile a step.
			int32_t Gathered = 0;
			std::vector<Vertex> Vertices;
			std::vector<Lux::Index> Indices;
		};
		// The 250 m tiles, row by row, then the 1 km groups of them that stand for the distance.
		std::vector<FarTile> m_FarTiles;
		size_t m_SurroundsFeature = SIZE_MAX; // the land drawn past the map, in m_FeatureMeshes
		std::unordered_set<size_t> m_HiddenFeatures;
		std::unordered_set<uint64_t> m_CutTrees; // tree cells
		std::vector<PlantInstance> m_Tracks; // footprints and tyre marks
		uint64_t m_NextTrack = 0;
		std::vector<AssetHandle> m_FeatureMeshes, m_FeatureAssets; // roads and caves, memory only
		std::vector<PlantInstance> m_Plants;
		glm::vec3 m_PlantCentre{ 1.0e9f };

		// A ground mesh of 64 x 64 quads covering 2^Level chunks each way.
		struct Node
		{
			uint32_t Level, X, Z;
			AssetHandle Mesh = 0, Source = 0; // memory only
			uint8_t Dirty = 1; // 1: build it. 2: built during a stroke, without LODs and meshlets.
			bool Detailed = false; // its steep ground is cut finer and given the rock's depth
		};
		std::vector<uint8_t> m_RockHeight;       // the cliff scan's height picture, square; empty without one
		int m_RockSide = 0;
		std::vector<uint8_t> m_GroundHeight;     // generated-world ground height, square; empty without one
		int m_GroundSide = 0;
		std::vector<Node> m_Nodes;               // level 0 first
		std::vector<uint32_t> m_LevelStart;      // where each level begins in m_Nodes
		std::vector<AssetHandle> m_ChunkMeshes;  // drawn this frame, one per node
		Ref<Texture2D> m_WeightTexture;
		Ref<MaterialAsset> m_Material;
		Ref<MaterialTable> m_MaterialTable;
		bool m_Sculpting = false;
		bool m_WeightsDirty = true;
		bool m_LayersDirty = true;
		std::array<glm::vec3, LayerCount> m_FarGrass{};

		std::vector<PlantInstance> PlacePlants(const glm::vec3& camera) const;
		// Last, so that it is waited for before anything it reads is destroyed.
		std::future<std::vector<PlantInstance>> m_PlantJob;
	};


	// The 10 km world of `seed` as the editor shows it, `shape` being a recipe's. Takes about 15 s and
	// touches no scene, so it can run on any thread.
	std::pair<Ref<Terrain>, std::shared_ptr<const WorldMap>> BuildGeneratedTerrain(uint32_t seed, const std::function<float(float, float, float)>& shape, const WorldTuning& tuning);

}

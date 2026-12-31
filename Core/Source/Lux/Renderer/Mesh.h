// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Asset/Asset.h"

#include "Lux/Core/Math/AABB.h"

#include "Lux/Renderer/IndexBuffer.h"
#include "Lux/Renderer/MaterialAsset.h"
#include "Lux/Renderer/StorageBuffer.h"
#include "Lux/Renderer/UniformBuffer.h"
#include "Lux/Renderer/VertexBuffer.h"
#include "Lux/Renderer/RHI/DescriptorSetGroup.h"

#include <atomic>
#include <vector>
#include <glm/glm.hpp>

namespace Lux {

	class RHIShader;

	struct Vertex
	{
		glm::vec3 Position;
		glm::vec3 Normal;
		glm::vec3 Tangent;
		glm::vec3 Binormal;
		glm::vec2 Texcoord;
	};

	// What the GPU vertex buffer holds, half a Vertex (after Lucky Engine's PackedVertex): the tangent
	// frame as a unit quaternion in four snorm16 values ("QTangent"), its handedness in the sign of w.
	// Include/GLSL/QTangent.glslh decodes it; the full Vertex stays on the CPU.
	struct PackedVertex
	{
		glm::vec3 Position;
		int16_t QTangent[4]; // x, y, z, w
		glm::vec2 Texcoord;

		PackedVertex() = default;
		// Orthonormalizes the frame (Gram-Schmidt on the tangent), keeps the binormal's handedness,
		// and builds a tangent from the normal alone when the vertex has none.
		explicit PackedVertex(const Vertex& vertex);
		glm::vec3 GetNormal() const;
	};
	static_assert(sizeof(PackedVertex) == 28, "PackedVertex must match the mesh vertex layout and MESH_VERTEX_STRIDE");

	// What a vertex has beyond PackedVertex, in its own GPU stream (the surface pipelines'
	// AttributeLayout): its colour (RGBA8, as authored) and a second UV set (two float16). A mesh
	// imported without them gets white and its first UV set.
	struct VertexAttributes
	{
		// Trivial (written raw to asset packs): make one with Default.
		uint32_t Color;
		uint32_t UV1;

		static VertexAttributes Default(const glm::vec2& uv0);
	};
	static_assert(sizeof(VertexAttributes) == 8, "VertexAttributes must match the attribute stream layout");
	// One bone a mesh is skinned to: its name, which a Skeleton resolves to a bone index, and the
	// transform from mesh space into that bone's rest space (Assimp's offset matrix, a glTF inverse
	// bind matrix). Skinning is boneModelTransform * InverseBindPose.
	struct BoneInfo
	{
		std::string Name;
		glm::mat4 InverseBindPose = glm::mat4(1.0f);
	};

	struct BoneInfluence
	{
		uint32_t BoneInfoIndices[4] = { 0, 0, 0, 0 };
		float Weights[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

		void AddBoneData(uint32_t boneInfoIndex, float weight)
		{
			if (weight < 0.0f || weight > 1.0f)
			{
				LUX_CORE_WARN("Vertex bone weight is out of range. We will clamp it to [0, 1] (BoneID={0}, Weight={1})", boneInfoIndex, weight);
				weight = std::clamp(weight, 0.0f, 1.0f);
			}
			if (weight > 0.0f)
			{
				for (size_t i = 0; i < 4; i++)
				{
					if (Weights[i] == 0.0f)
					{
						BoneInfoIndices[i] = boneInfoIndex;
						Weights[i] = weight;
						return;
					}
				}

				// Note: when importing from assimp we are passing aiProcess_LimitBoneWeights which automatically keeps only the top N (where N defaults to 4)
				//       bone weights (and normalizes the sum to 1), which is exactly what we want.
				//       So, we should never get here.
				LUX_CORE_WARN("Vertex has more than four bones affecting it, extra bone influences will be discarded (BoneID={0}, Weight={1})", boneInfoIndex, weight);
			}
		}

		void NormalizeWeights()
		{
			float sumWeights = 0.0f;
			for (size_t i = 0; i < 4; i++)
			{
				sumWeights += Weights[i];
			}
			if (sumWeights > 0.0f)
			{
				for (size_t i = 0; i < 4; i++)
				{
					Weights[i] /= sumWeights;
				}
			}
		}

		static void Serialize(StreamWriter* serializer, const BoneInfluence& instance)
		{
			serializer->WriteRaw(instance);
		}

		static void Deserialize(StreamReader* deserializer, BoneInfluence& instance)
		{
			deserializer->ReadRaw(instance);
		}
	};

	static const int NumAttributes = 5;

	struct Index
	{
		uint32_t V1, V2, V3;
	};

	static_assert(sizeof(Index) == 3 * sizeof(uint32_t));

	struct Triangle
	{
		Vertex V0, V1, V2;

		Triangle(const Vertex& v0, const Vertex& v1, const Vertex& v2)
			: V0(v0), V1(v1), V2(v2) {
		}
	};

	class Submesh
	{
	public:
		uint32_t BaseVertex = 0;
		uint32_t BaseIndex = 0;
		uint32_t MaterialIndex = 0;
		uint32_t IndexCount = 0;
		uint32_t VertexCount = 0;

		glm::mat4 Transform{ 1.0f }; // World transform
		glm::mat4 LocalTransform{ 1.0f };
		AABB BoundingBox;

		std::string NodeName, MeshName;
		bool IsRigged = false;

		static void Serialize(StreamWriter* serializer, const Submesh& instance)
		{
			serializer->WriteRaw(instance.BaseVertex);
			serializer->WriteRaw(instance.BaseIndex);
			serializer->WriteRaw(instance.MaterialIndex);
			serializer->WriteRaw(instance.IndexCount);
			serializer->WriteRaw(instance.VertexCount);
			serializer->WriteRaw(instance.Transform);
			serializer->WriteRaw(instance.LocalTransform);
			serializer->WriteRaw(instance.BoundingBox);
			serializer->WriteString(instance.NodeName);
			serializer->WriteString(instance.MeshName);
			serializer->WriteRaw(instance.IsRigged);
		}

		static void Deserialize(StreamReader* deserializer, Submesh& instance)
		{
			deserializer->ReadRaw(instance.BaseVertex);
			deserializer->ReadRaw(instance.BaseIndex);
			deserializer->ReadRaw(instance.MaterialIndex);
			deserializer->ReadRaw(instance.IndexCount);
			deserializer->ReadRaw(instance.VertexCount);
			deserializer->ReadRaw(instance.Transform);
			deserializer->ReadRaw(instance.LocalTransform);
			deserializer->ReadRaw(instance.BoundingBox);
			deserializer->ReadString(instance.NodeName);
			deserializer->ReadString(instance.MeshName);
			deserializer->ReadRaw(instance.IsRigged);
		}
	};

	struct SubmeshLOD
	{
		uint32_t BaseVertex = 0;
		uint32_t BaseIndex = 0;
		uint32_t IndexCount = 0;
		uint32_t VertexCount = 0;
		float DistanceMultiplier = 0.0f;
		// Range into the MeshSource meshlet buffers (mesh-shader path).
		uint32_t MeshletOffset = 0;
		uint32_t MeshletCount = 0;
	};

	// GPU meshlet descriptor (std430; mirrored by the meshlet shaders as
	// { vec4 BoundsSphere; vec4 Cone; uvec4 Counts; }).
	struct MeshletDesc
	{
		glm::vec4 BoundsSphere{ 0.0f };              // xyz = mesh-local center, w = radius
		glm::vec4 Cone{ 0.0f, 0.0f, 0.0f, 1.0f };    // xyz = axis, w = cutoff (>= 1 disables cone culling)
		uint32_t VertexOffset = 0;                   // into the meshlet-vertex buffer
		uint32_t TriangleOffset = 0;                 // into the meshlet-triangle buffer
		uint32_t VertexCount = 0;
		uint32_t TriangleCount = 0;
	};

	struct MeshNode
	{
		uint32_t Parent = 0xffffffff;
		std::vector<uint32_t> Children;
		std::vector<uint32_t> Submeshes;

		std::string Name;
		glm::mat4 LocalTransform;

		inline bool IsRoot() const { return Parent == 0xffffffff; }

		static void Serialize(StreamWriter* serializer, const MeshNode& instance)
		{
			serializer->WriteRaw(instance.Parent);
			serializer->WriteArray(instance.Children);
			serializer->WriteArray(instance.Submeshes);
			serializer->WriteString(instance.Name);
			serializer->WriteRaw(instance.LocalTransform);
		}

		static void Deserialize(StreamReader* deserializer, MeshNode& instance)
		{
			deserializer->ReadRaw(instance.Parent);
			deserializer->ReadArray(instance.Children);
			deserializer->ReadArray(instance.Submeshes);
			deserializer->ReadString(instance.Name);
			deserializer->ReadRaw(instance.LocalTransform);
		}
	};

	//
	// MeshSource is a representation of an actual asset file on disk
	// Meshes are created from MeshSource
	//
	class MeshSource : public Asset
	{
	public:
		MeshSource() = default;
		MeshSource(const std::vector<Vertex>& vertices, const std::vector<Index>& indices, const glm::mat4& transform,
			// False skips generating LODs and meshlets, for geometry rebuilt every frame (a terrain stroke).
			bool deriveGeometry = true);
		MeshSource(const std::vector<Vertex>& vertices, const std::vector<Index>& indices, const std::vector<Submesh>& submeshes);
		// For meshes that make their own coarser levels (trees, where simplifying strips the leaves): `lods`
		// holds up to 4 levels per submesh, the first being the submesh itself. Each may use its own vertices.
		MeshSource(const std::vector<Vertex>& vertices, const std::vector<Index>& indices, const std::vector<Submesh>& submeshes,
			std::vector<std::vector<SubmeshLOD>> lods, std::vector<VertexAttributes> attributes = {});
		virtual ~MeshSource();

		void DumpVertexBuffer();

		std::vector<Submesh>& GetSubmeshes() { return m_Submeshes; }
		const std::vector<Submesh>& GetSubmeshes() const { return m_Submeshes; }

		const std::vector<Vertex>& GetVertices() const { return m_Vertices; }
		const std::vector<PackedVertex>& GetPackedCPUVertices() const { return m_PackedCPUVertices; }
		const std::vector<Index>& GetIndices() const { return m_Indices; }
		uint32_t GetSubmeshLODCount(uint32_t submeshIndex) const;
		// Moves every generated LOD's switch distance (terrain chunks are much larger than most meshes).
		// Terrain: the global max draw distance must not remove the ground.
		void SetIgnoresGlobalDrawDistance() { m_IgnoresGlobalDrawDistance = true; }
		bool IgnoresGlobalDrawDistance() const { return m_IgnoresGlobalDrawDistance; }
		void ScaleLODDistances(float scale)
		{
			for (auto& lods : m_SubmeshLODs)
				for (SubmeshLOD& lod : lods)
					lod.DistanceMultiplier *= scale;
		}
		SubmeshLOD GetSubmeshLOD(uint32_t submeshIndex, uint32_t lodIndex) const;

		// Meshlet data for the mesh-shader path. Built by BuildRenderGeometry when
		// meshlet building is enabled (set once at startup from GPU support).
		// The project's 16-bit index option: set on the main thread, read by asset loader threads.
		static void SetCompactIndices(bool compact) { s_CompactIndices = compact; }
		// The project's skinned LOD option, the same way. Skinned draws index the skinning output with the
		// mesh's own vertex numbers, so a level needs only its indices.
		static void SetSkinnedLODs(bool enabled) { s_SkinnedLODs = enabled; }
		static void SetBuildMeshlets(bool build) { s_BuildMeshlets = build; }
		bool HasMeshlets() const { return static_cast<bool>(m_MeshletBuffer); }
		// Render-thread only: the set of the meshlet SSBOs (set 0 of the meshlet shader), created on
		// first draw against the shader's NRI layout, which the mesh does not own. Empty when it cannot
		// be built (logged once per layout) or the buffers are not there yet.
		BoundDescriptorSet RT_GetOrCreateMeshletSet(const RHIShader& shader);

		// Physics cooking and acoustic queries use positions regardless of the CPU representation.
		size_t GetVertexCount() const;
		glm::vec3 GetVertexPosition(size_t index) const;

		enum class CPUGeometryRetention { Full, Packed, PositionsOnly };
		// The standalone player chooses a representation before loading project assets.
		static void SetCPUGeometryRetention(CPUGeometryRetention mode) { s_CPUGeometryRetention = mode; }
		// Capture override for repairing overlapping UVs on source imports. Authored import settings are per mesh source.
		static void SetAutoUnwrapLightmapUVs(bool enable) { s_AutoUnwrapLightmapUVs.store(enable, std::memory_order_relaxed); }
		static bool GetAutoUnwrapLightmapUVs() { return s_AutoUnwrapLightmapUVs.load(std::memory_order_relaxed); }
		// Where BuildRenderGeometry keeps generated LODs between loads, keyed by the geometry's contents
		// (the editor sets the open project's Cache/Geometry); empty, the default, means no cache. Any thread.
		static void SetGeometryCacheDirectory(const std::filesystem::path& directory);
		// The geometry cache's bytes for this mesh, when they are valid for its geometry (editor, for the
		// asset pack); empty otherwise.
		std::vector<uint8_t> ReadBakedLODs() const;
		// LODs from an asset pack, read by the next BuildRenderGeometry instead of generating them.
		void SetBakedLODs(std::vector<uint8_t> bakedLODs) { m_BakedLODs = std::move(bakedLODs); }
		void CompactCPUGeometry();
		void BuildRenderGeometry();

		// Skin data: one BoneInfluence per vertex (parallel to the vertices, indexing GetBoneInfo()), and the
		// bones themselves. Both are empty for an unrigged mesh. Not uploaded to the GPU yet.
		bool HasSkin() const { return !m_BoneInfo.empty(); }
		const std::vector<BoneInfluence>& GetBoneInfluences() const { return m_BoneInfluences; }
		const std::vector<BoneInfo>& GetBoneInfo() const { return m_BoneInfo; }
		// GPU copies for the skinning pass, built with the render geometry of a skinned mesh (null for
		// others): the PackedVertex array and the BoneInfluence array, one entry per vertex.
		Ref<StorageBuffer> GetSkinSourceBuffer() const { return m_SkinSourceBuffer; }
		Ref<StorageBuffer> GetSkinInfluenceBuffer() const { return m_SkinInfluenceBuffer; }
		uint32_t GetSkinVertexCount() const { return m_SkinVertexCount; }

		//bool HasSkeleton() const { return (bool)m_Skeleton; }
		//bool IsSubmeshRigged(uint32_t submeshIndex) const { return m_Submeshes[submeshIndex].IsRigged; }
		//const Skeleton* GetSkeleton() const { return m_Skeleton.get(); }
		//bool IsCompatibleSkeleton(const std::string_view animationName, const Skeleton& skeleton) const;

	//	std::vector<std::string> GetAnimationNames() const;
		// note: can return nullptr (e.g. if named animation does not exist, or something goes wrong retrieving the animation)
		//const Animation* GetAnimation(const std::string& animationName, const Skeleton& skeleton, bool extractRootMotion, uint32_t rootBoneIndex, const glm::bvec3& rootTranslationMask, const glm::bvec3& rootRotationMask, bool discardRootMotion) const;

		std::vector<AssetHandle>& GetMaterials() { return m_Materials; }
		const std::vector<AssetHandle>& GetMaterials() const { return m_Materials; }
		const std::string& GetFilePath() const { return m_FilePath; }

		Ref<VertexBuffer> GetVertexBuffer() { return m_VertexBuffer; }
		Ref<VertexBuffer> GetAttributeBuffer() { return m_AttributeBuffer; }
		// Empty when the mesh has no colours or second UVs of its own.
		const std::vector<VertexAttributes>& GetVertexAttributes() const { return m_VertexAttributes; }
		Ref<VertexBuffer> GetBoneInfluenceBuffer() { return m_BoneInfluenceBuffer; }
		Ref<IndexBuffer> GetIndexBuffer() { return m_IndexBuffer; }

		static AssetType GetStaticType() { return AssetType::MeshSource; }
		virtual AssetType GetAssetType() const override { return GetStaticType(); }

		const AABB& GetBoundingBox() const { return m_BoundingBox; }

		const std::vector<MeshNode>& GetNodes() const { return m_Nodes; }

	private:
		std::vector<Submesh> m_Submeshes;

		Ref<VertexBuffer> m_VertexBuffer;
		Ref<VertexBuffer> m_AttributeBuffer;
		Ref<VertexBuffer> m_BoneInfluenceBuffer;
		Ref<StorageBuffer> m_SkinSourceBuffer;
		Ref<StorageBuffer> m_SkinInfluenceBuffer;
		uint32_t m_SkinVertexCount = 0;
		Ref<IndexBuffer> m_IndexBuffer;

		std::vector<Vertex> m_Vertices;
		std::vector<VertexAttributes> m_VertexAttributes; // empty, or one per vertex
		std::vector<Index> m_Indices;
		std::vector<std::vector<SubmeshLOD>> m_SubmeshLODs;
		bool m_IgnoresGlobalDrawDistance = false;
		bool m_DeriveGeometry = true;
		std::vector<std::vector<SubmeshLOD>> m_AuthoredLODs;
		std::vector<uint8_t> m_BakedLODs;

		// Meshlet SSBOs (mesh-shader path); null when meshlets were not built.
		NRIBuffer m_MeshletBuffer;
		NRIBuffer m_MeshletVertexBuffer;
		NRIBuffer m_MeshletTriangleBuffer;
		// The meshlet set and the layout it was built for. The layout is kept when the build failed
		// too, so the failure is logged once.
		// One set per meshlet pipeline layout: the prepass, G-buffer and shadow shaders each have their own.
		std::vector<std::pair<const nri::PipelineLayout*, Ref<DescriptorSetGroup>>> m_MeshletSets;

		inline static bool s_BuildMeshlets = false;
		inline static std::atomic<bool> s_CompactIndices = false;
		inline static std::atomic<bool> s_SkinnedLODs = false;

		// A player that can trace rays retains the packed render vertices for BLAS inputs.
		// Other players keep only positions for physics and acoustic queries.
		std::vector<PackedVertex> m_PackedCPUVertices;
		std::vector<glm::vec3> m_CollisionPositions;
		static CPUGeometryRetention s_CPUGeometryRetention;
		static std::atomic_bool s_AutoUnwrapLightmapUVs;
		void UnwrapLightmapUVs(bool onlyOverlapping);

		std::vector<BoneInfluence> m_BoneInfluences; // empty, or one per vertex
		std::vector<BoneInfo> m_BoneInfo;
		//mutable Scope<Skeleton> m_Skeleton;
		//std::vector<std::string> m_AnimationNames;
		//mutable std::unordered_map<size_t, Scope<Animation>> m_Animations;

		std::vector<AssetHandle> m_Materials;

		AABB m_BoundingBox;

		std::string m_FilePath;

		std::vector<MeshNode> m_Nodes;

		// TEMP
		bool m_Runtime = false;

		friend class Scene;
		friend class SceneRenderer;
		friend class Renderer;
		friend class SceneHierarchyPanel;
		friend class MeshViewerPanel;
		friend class Mesh;
		friend class AssimpMeshImporter;
		friend class MeshRuntimeSerializer;
	};

	// Dynamic Mesh - supports skeletal animation and retains hierarchy
	class Mesh : public Asset
	{
	public:
		explicit Mesh(AssetHandle meshSource, bool generateColliders);
		Mesh(AssetHandle meshSource, const std::vector<uint32_t>& submeshes, bool generateColliders);
		virtual ~Mesh() = default;

		virtual void OnDependencyUpdated(AssetHandle handle) override;

		const std::vector<uint32_t>& GetSubmeshes() const { return m_Submeshes; }

		// Pass in an empty vector to set ALL submeshes for MeshSource
		void SetSubmeshes(const std::vector<uint32_t>& submeshes, Ref<MeshSource> meshSource);

		AssetHandle GetMeshSource() const { return m_MeshSource; }
		void SetMeshAsset(AssetHandle meshSource) { m_MeshSource = meshSource; }

		Ref<MaterialTable> GetMaterials() const { return m_Materials; }

		bool ShouldGenerateColliders() const { return m_GenerateColliders; }

		static AssetType GetStaticType() { return AssetType::Mesh; }
		virtual AssetType GetAssetType() const override { return GetStaticType(); }

	private:
		AssetHandle m_MeshSource;
		std::vector<uint32_t> m_Submeshes; // TODO(Yan): physics/render masks

		// Materials
		Ref<MaterialTable> m_Materials;

		bool m_GenerateColliders = false; // should we generate physics colliders when (re)loading this mesh?

		friend class Scene;
		friend class Renderer;
		friend class SceneHierarchyPanel;
		friend class MeshViewerPanel;
	};

	// Static Mesh - no skeletal animation, flattened hierarchy
	class StaticMesh : public Asset
	{
	public:
		explicit StaticMesh(AssetHandle meshSource, bool generateColliders);
		StaticMesh(AssetHandle meshSource, const std::vector<uint32_t>& submeshes, bool generateColliders);
		virtual ~StaticMesh() = default;

		virtual void OnDependencyUpdated(AssetHandle handle) override;

		const std::vector<uint32_t>& GetSubmeshes() const { return m_Submeshes; }

		// Pass in an empty vector to set ALL submeshes for MeshSource
		void SetSubmeshes(const std::vector<uint32_t>& submeshes, Ref<MeshSource> meshSourceAsset);

		AssetHandle GetMeshSource() const { return m_MeshSource; }
		void SetMeshAsset(AssetHandle meshSource) { m_MeshSource = meshSource; }

		Ref<MaterialTable> GetMaterials() const { return m_Materials; }

		bool ShouldGenerateColliders() const { return m_GenerateColliders; }

		static Ref<StaticMesh> GetOrCreateRuntime(AssetHandle staticMeshOrMeshSource);

		static AssetType GetStaticType() { return AssetType::StaticMesh; }
		virtual AssetType GetAssetType() const override { return GetStaticType(); }
	private:
		AssetHandle m_MeshSource;
		std::vector<uint32_t> m_Submeshes; // TODO(Yan): physics/render masks

		// Materials
		Ref<MaterialTable> m_Materials;

		bool m_GenerateColliders = false; // should we generate physics colliders when (re)loading this static mesh?

		friend class Scene;
		friend class Renderer;
		friend class SceneHierarchyPanel;
		friend class MeshViewerPanel;
	};

	// The material a static mesh submesh draws with: the entity's material table override (a lone
	// slot-0 override applies to every submesh), then the mesh's own table, then the source's
	// imported material. 0 when none. The renderer and the scene both resolve through this.
	AssetHandle ResolveStaticMeshMaterialHandle(const Ref<MaterialTable>& materialTable, const Ref<StaticMesh>& staticMesh,
		const Ref<MeshSource>& meshSource, uint32_t materialIndex);

}

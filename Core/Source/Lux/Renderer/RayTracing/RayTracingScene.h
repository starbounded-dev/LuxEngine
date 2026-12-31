// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Renderer/RHI/RHIAccelerationStructure.h"
#include "Lux/Renderer/Mesh.h"
#include "Lux/Renderer/StorageBuffer.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <functional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Lux {

	struct PackedRTVertex;

	// What the shared kernel needs to read the scene's environment map (PathTraceCommon.glslh Environment()).
	struct PathTraceEnvParams
	{
		uint32_t Flags = 0; // 2: sample the environment map
		float Intensity = 1.0f;
		float Rotation = 0.0f; // degrees about +Y
		uint64_t RadianceIdentity = 0;
		// Global fog, the same for every ray-traced pass (PathTraceCommon.glslh: Medium, MediumAlbedo, MediumCenter).
		glm::vec4 FogMedium = glm::vec4(0.0f);
		glm::vec4 FogAlbedo = glm::vec4(0.0f);
		glm::vec4 FogCenter = glm::vec4(0.0f);
	};

	class RenderScene;


	// The scene as ray-tracing geometry: one BLAS per (mesh source, submesh), one TLAS instance per
	// drawn submesh, plus the SSBOs a ray-query shader needs to shade a hit (vertices, indices,
	// per-instance material and normal matrix). Opt-in (path tracer, ray-traced GI); never built while
	// no ray-traced feature is on, and only when RHIDevice::SupportsRayQuery().
	//
	// Geometry and instance updates run in RT_Update on the render thread. A TLAS update follows changes
	// to instance descriptors or BLAS bounds. Shading-only edits update the shader instance table.
	// Each skinned instance has its own BLAS. Memory the GPU may still read is freed through
	// Renderer::SubmitResourceFree.
	class RayTracingScene : public RHIAccelerationStructure
	{
	public:
		// std430 mirror of RTInstance in PathTrace.glsl.
		struct GPUInstance
		{
			glm::vec4 NormalRow0;
			glm::vec4 NormalRow1;
			glm::vec4 NormalRow2;
			glm::vec4 WorldRow0;
			glm::vec4 WorldRow1;
			glm::vec4 WorldRow2;
			glm::uvec4 Info; // first BLAS vertex, first BLAS index, material row, emissive instance ordinal
			glm::vec4 AlbedoMetal;
			glm::vec4 EmissionRough;
		};
		static_assert(sizeof(GPUInstance) == 144);

		struct SubmeshKey
		{
			const MeshSource* Source = nullptr;
			uint32_t Submesh = 0;
			uint64_t Variant = 0; // 0 for a static mesh; for a skinned instance a hash of its entity (its own skinned copy; stable across poses)
			bool operator==(const SubmeshKey& other) const { return Source == other.Source && Submesh == other.Submesh && Variant == other.Variant; }
		};

		struct SkinPaletteSnapshot : RefCounted
		{
			explicit SkinPaletteSnapshot(const std::vector<glm::mat4>& matrices)
				: Matrices(matrices)
			{
			}

			const std::vector<glm::mat4> Matrices; // bone model pose * inverse bind
		};

		// One drawn submesh, resolved on the main thread (materials and meshes are asset-system objects).
		struct InstanceInput
		{
			Ref<MeshSource> Source; // keeps the mesh alive until the render thread has built it
			uint32_t Submesh = 0;
			glm::mat4 ObjectToWorld{ 1.0f };
			glm::vec3 Albedo{ 0.8f };
			float Metalness = 0.0f;
			glm::vec3 Emission{ 0.0f };
			float Roughness = 0.5f;
			bool Refractive = false;
			bool Glass = false; // refracts, so the raster G-buffer has no trace of it
			bool AlphaTested = false; // ordinary cutout coverage from the same GPU row as raster
			uint32_t MaterialID = 0xffffffffu; // the raster renderer's GPU material row (textures), or none
			uint64_t Variant = 0;              // nonzero: a skinned instance, with its own CPU-skinned geometry (stable per entity)
			uint64_t PoseHash = 0;             // hash of the skin palette: a changed pose refits the BLAS instead of rebuilding it
			Ref<SkinPaletteSnapshot> SkinPalette;

			// Cutout emitters contribute on traced hits. Their covered area needs a separate direct-light proposal.
			bool IsSampleableEmitter() const { return !AlphaTested && glm::any(glm::greaterThan(Emission, glm::vec3(0.0f))); }
		};

		struct PathTraceInstanceLists
		{
			std::vector<uint32_t> MeshEmitterIndices;
			bool HasCutouts = false;
		};

		// Built on the main thread and retained by every queued ray-traced pass for this frame.
		class InstanceSnapshot final : public RefCounted
		{
		public:
			const std::vector<InstanceInput>& GetInstances() const { return m_Instances; }
			const PathTraceInstanceLists& GetPathTraceLists() const { return m_PathTrace; }
			// Whether any traced instance has a transmissive material row. Without one, shadow rays can stop at the first hit.
			bool HasGlass() const { return m_HasGlass; }

		private:
			friend class RayTracingScene;
			friend class SceneRenderer;

			void Clear()
			{
				m_Instances.clear();
				m_PathTrace.MeshEmitterIndices.clear();
				m_PathTrace.HasCutouts = false;
				m_HasUntrackedMaterial = false;
				m_HasGlass = false;
				m_ContentID = 0;
			}

			std::vector<InstanceInput> m_Instances;
			PathTraceInstanceLists m_PathTrace;
			bool m_HasUntrackedMaterial = false;
			bool m_HasGlass = false;
			uint64_t m_ContentID = 0;
		};

		// One submesh of a GPU particle system's mesh. Only the GPU knows where its particles are, so it writes their instances.
		struct ParticleInput
		{
			InstanceInput Geometry; // Source, Submesh and AlphaTested
			uint32_t Count = 0;     // ring slots alive: instances written this frame
			uint32_t Capacity = 0;  // ring size: what the TLAS is sized for
		};

		// What one ParticleInput's instances share, known only once the BLASes are built.
		struct ParticleGeometry
		{
			uint64_t BLASAddress = 0;
			uint32_t VertexBase = 0, IndexBase = 0;
			uint32_t InstanceWord = 0, FlagsWord = 0; // words 12 and 13 of nri::TopLevelInstance; OR the instance id into the first
		};

		struct ParticleSet
		{
			std::vector<ParticleInput> Inputs;
			uint64_t Signature = 0; // of everything that decides where the particles are and how they look
			// Render thread: writes Inputs[i].Count instances each, in order, from `firstInstance`: a GPUInstance row at that index
			// of `instances`, and a 64-byte TopLevelInstance from the start of `tlasRows`.
			std::function<void(std::span<const ParticleGeometry>, uint32_t firstInstance, const Ref<StorageBuffer>& instances,
				const Ref<StorageBuffer>& tlasRows)> Write;
		};

		// Render thread, before this frame's RT_Update. A frame without a call has no particles.
		void RT_SetParticles(ParticleSet&& particles);

		// Acceleration-structure tuning, process-wide (set from SceneRendererOptions; render thread reads it in RT_Update).
		struct Tuning
		{
			bool CompactBLAS = true;   // static BLASes are built compactable and later copied into right-sized structures
			bool RefitSkinned = true;  // a changed skin pose updates the BLAS in place instead of rebuilding every BLAS
			bool UpdateTLAS = true;    // a transform-only change refits the TLAS instead of rebuilding it
		};
		static void SetTuning(const Tuning& tuning);

		RayTracingScene();
		~RayTracingScene() override;

		// Main thread. One input per visible submesh, using the raster material row for cutout coverage.
		static void GatherInstances(const RenderScene* scene, InstanceSnapshot& snapshot,
			bool collectCutouts, bool collectMeshEmitters);

		// All passes sharing this scene submit instances from the same frame render packet.
		// Record builds once per frame and return the image-affecting revision to each consumer.
		uint64_t RT_Update(Ref<RenderCommandBuffer> cb, const InstanceSnapshot& snapshot);

		bool IsValid() const { return HasTLAS() && m_InstanceCount + m_ParticleCount > 0; }
		// A scene with no geometry still has a TLAS, with nothing to hit: enough to path trace a sky with clouds.
		bool HasTLAS() const { return m_TLASBuilt && m_TLASDescriptor; }
		uint32_t GetInstanceCount() const { return m_InstanceCount; }
		uint32_t GetBLASCount() const { return static_cast<uint32_t>(m_BLASes.size()); }
		uint64_t GetTriangleCount() const { return m_TriangleCount; }
		// Render-thread counters (logged by the checks): how many BLAS refits / TLAS updates / TLAS rebuilds / compactions ran.
		uint32_t GetBLASRefitCount() const { return m_BLASRefits; }
		uint32_t GetTLASUpdateCount() const { return m_TLASUpdates; }
		uint32_t GetTLASRebuildCount() const { return m_TLASRebuilds; }
		uint32_t GetCompactedBLASCount() const { return m_CompactedBLASes; }

		const Ref<StorageBuffer>& GetVertexBuffer() const { return m_VertexBuffer; }
		const Ref<StorageBuffer>& GetIndexBuffer() const { return m_IndexBuffer; }
		const Ref<StorageBuffer>& GetInstanceBuffer() const { return m_InstanceBuffer; }

		nri::Descriptor* GetDescriptor() const override { return m_TLASDescriptor; }
		const void* GetIdentity() const override { return m_TLAS; }

	private:
		struct SubmeshKeyHash
		{
			size_t operator()(const SubmeshKey& key) const { return (std::hash<const void*>()(key.Source) * 31u + key.Submesh) * 1099511628211ull ^ key.Variant; }
		};
		struct SkinnedPoseKey
		{
			SubmeshKey Geometry;
			uint64_t PoseHash;
		};

		struct BLASRecord
		{
			nri::AccelerationStructure* Structure = nullptr;
			uint64_t DeviceAddress = 0;
			uint64_t RefitScratchBytes = 0;
			uint32_t VertexBase = 0;
			uint32_t IndexBase = 0;
			uint32_t VertexCount = 0;
			uint32_t IndexCount = 0;
			bool Updatable = false;   // built with ALLOW_UPDATE (skinned)
			uint32_t RefitOrdinal = 0; // vertex-buffer order among updatable BLASes
			uint32_t RefitIndex = 0;  // slot hint, validated against the current refit batch
			uint64_t PoseHash = 0;    // pose the BLAS currently holds
			Ref<MeshSource> Source;   // held so that no other mesh takes its address, and with it its key
		};
		using BLASMap = std::unordered_map<SubmeshKey, BLASRecord, SubmeshKeyHash>;
		struct BLASRefit
		{
			BLASRecord* Record;
			const InstanceInput* Input;
			uint64_t ScratchOffset;
		};
		struct BLASRefitScratch
		{
			std::vector<BLASRefit> Entries;
			std::vector<uint32_t> OrderedIndices;
			std::vector<nri::BottomLevelGeometryDesc> Geometries;
			std::vector<nri::BuildBottomLevelAccelerationStructureDesc> Builds;
			std::vector<PackedRTVertex> Vertices;
		};
		// Static BLASes whose compacted sizes are being read back (a few frames after the build, never stalling).
		struct CompactionBatch
		{
			nri::QueryPool* Pool = nullptr;
			nri::Buffer* Readback = nullptr;
			std::vector<SubmeshKey> Keys;
			std::vector<nri::AccelerationStructure*> Sources;
			uint64_t IssuedAt = 0;
		};
		static SubmeshKey KeyOf(const InstanceInput& input) { return { input.Source.Raw(), input.Submesh, input.Variant }; }
		void RT_ObserveGeometry(const std::vector<InstanceInput>& instances);
		bool RT_InstancesMatch(const std::vector<InstanceInput>& instances);
		void EnsureCapacity(Ref<StorageBuffer> buffer, uint32_t bytes);
		nri::Buffer* EnsureBLASScratch(uint64_t bytes);
		bool BuildGeometry(Ref<RenderCommandBuffer> cb, const std::vector<InstanceInput>& instances);
		bool BuildTLAS(Ref<RenderCommandBuffer> cb, const std::vector<InstanceInput>& instances, bool geometryRebuilt, bool forceRebuild,
			bool sameGeometryOrder, bool blasRefit, const Tuning& tuning);
		bool WriteParticleInstances(Ref<RenderCommandBuffer> cb, uint32_t firstInstance);
		bool RefitSkinned(Ref<RenderCommandBuffer> cb, const std::vector<InstanceInput>& instances);
		bool ProcessCompaction(Ref<RenderCommandBuffer> cb); // true when a BLAS was swapped (the TLAS must be rebuilt)
		void ReleaseGeometry();
		static void ReleaseStructures(BLASMap& records);
		template<typename Pending>
		void LimitToMemory(std::vector<Pending>& pending);
		void ReleaseTLAS();

		BLASMap m_BLASes;
		uint64_t m_VertexEnd = 0, m_IndexEnd = 0; // how far the vertex and index buffers are filled
		bool m_WarnedMemory = false;
		bool m_LeftOut = false; // some mesh has no BLAS for lack of memory
		uint32_t m_Retries = 0;
		uint64_t m_BuildFrame = 0;
		// The last input sequence may describe geometry whose BLAS build failed.
		std::vector<SubmeshKey> m_ObservedGeometryKeys;
		std::vector<size_t> m_ObservedGeometryFirstInstances;
		std::vector<size_t> m_ObservedSkinnedInstances;
		std::unordered_map<SubmeshKey, uint64_t, SubmeshKeyHash> m_ObservedGeometryVisits;
		uint64_t m_GeometryVisit = 0;
		uint64_t m_ObservedGeometryRevision = 1;
		uint64_t m_BuiltGeometryRevision = 0;
		uint64_t m_BuiltSnapshotID = 0;
		size_t m_LastChangedInstance = 0;
		std::vector<SkinnedPoseKey> m_BuiltSkinPoses;
		uint64_t m_LastUpdateFrame = ~uint64_t{ 0 };
		uint64_t m_Revision = 0;
		uint32_t m_BLASRefits = 0, m_TLASUpdates = 0, m_TLASRebuilds = 0, m_CompactedBLASes = 0;
		bool m_TLASBuilt = false;
		std::vector<CompactionBatch> m_Compactions;
		uint64_t m_TriangleCount = 0;
		uint32_t m_InstanceCount = 0;
		uint32_t m_TLASCapacity = 0;

		ParticleSet m_Particles;
		uint64_t m_ParticleFrame = ~uint64_t{ 0 };
		uint64_t m_BuiltParticleSignature = 0;
		uint32_t m_ParticleCount = 0;    // particle instances in the built TLAS, after the m_InstanceCount others
		std::vector<InstanceInput> m_GeometryInputs; // the snapshot plus one per particle submesh, so their BLASes exist
		Ref<StorageBuffer> m_ParticleTLASRows;

		Ref<StorageBuffer> m_VertexBuffer;
		Ref<StorageBuffer> m_IndexBuffer;
		Ref<StorageBuffer> m_InstanceBuffer;
		nri::Buffer* m_BLASScratch = nullptr;
		uint64_t m_BLASScratchCapacity = 0;
		BLASRefitScratch m_RefitScratch;
		uint32_t m_SkinnedBLASCount = 0;

		nri::AccelerationStructure* m_TLAS = nullptr;
		nri::Descriptor* m_TLASDescriptor = nullptr;
		NRIBuffer m_TLASInstanceBuffer; // TopLevelInstance entries
		std::vector<GPUInstance> m_TLASGPUInstances;
		std::vector<nri::TopLevelInstance> m_TLASBuildInstances;
		nri::Buffer* m_TLASScratch = nullptr;
	};

}

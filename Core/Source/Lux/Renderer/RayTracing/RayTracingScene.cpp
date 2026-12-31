// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "RayTracingScene.h"

#include "Lux/Asset/AssetManager.h"
#include "Lux/Renderer/BindlessTextureTable.h"
#include "Lux/Renderer/MaterialAsset.h"
#include "Lux/Renderer/Mesh.h"
#include "Lux/Renderer/RHI/RHIDevice.h"
#include "Lux/Renderer/RenderCommandBuffer.h"
#include "Lux/Renderer/RenderScene.h"
#include "Lux/Renderer/Renderer.h"
#include "Lux/Utilities/FileSystem.h"

#include <glm/gtc/matrix_inverse.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <bitset>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <span>

namespace Lux {

	struct PackedRTVertex
	{
		glm::vec4 Position;
		glm::vec4 Normal;
	};

	namespace {

		template<typename Row>
		class TLASUploadRanges
		{
		public:
			explicit TLASUploadRanges(uint32_t fullCount)
			{
				if (fullCount != 0)
					m_Ranges[m_Count++] = { 0, fullCount };
			}

			// Rows arrive in increasing order. Small gaps are cheaper to copy than to record separately.
			void Include(uint32_t row)
			{
				constexpr uint32_t maxGapRows = 4096 / sizeof(Row);
				if (m_Count != 0 && (m_Collapsed || row - m_Ranges[m_Count - 1].End <= maxGapRows))
				{
					m_Ranges[m_Count - 1].End = row + 1;
					return;
				}
				if (m_Count == m_Ranges.size())
				{
					// A heavily fragmented update falls back to its bounding range.
					m_Count = 1;
					m_Ranges[0].End = row + 1;
					m_Collapsed = true;
					return;
				}
				m_Ranges[m_Count++] = { row, row + 1 };
			}

			bool Empty() const { return m_Count == 0; }

			bool Upload(RenderCommandBuffer& cb, const NRIBuffer& buffer, const std::vector<Row>& rows) const
			{
				for (size_t i = 0; i < m_Count; ++i)
				{
					const auto [first, end] = m_Ranges[i];
					if (!cb.RT_WriteBuffer(buffer, rows.data() + first, (end - first) * sizeof(Row), first * sizeof(Row)))
						return false;
				}
				return true;
			}

		private:
			struct Range { uint32_t First, End; };
			std::array<Range, 8> m_Ranges;
			size_t m_Count = 0;
			bool m_Collapsed = false;
		};

		uint64_t AlignUp(uint64_t value, uint64_t alignment) { return (value + alignment - 1) / alignment * alignment; }

		std::atomic<uint32_t> s_TuningBits{ 7u }; // bit 0 compaction, 1 skinned refit, 2 TLAS update

		std::array<glm::vec4, 3> GetWorldRows(const glm::mat4& transform)
		{
			return {
				glm::vec4(transform[0][0], transform[1][0], transform[2][0], transform[3][0]),
				glm::vec4(transform[0][1], transform[1][1], transform[2][1], transform[3][1]),
				glm::vec4(transform[0][2], transform[1][2], transform[2][2], transform[3][2])
			};
		}

		nri::TopLevelInstanceBits GetInstanceFlags(bool alphaTested)
		{
			const auto flags = nri::TopLevelInstanceBits::TRIANGLE_CULL_DISABLE;
			return alphaTested ? flags | nri::TopLevelInstanceBits::FORCE_NON_OPAQUE : flags;
		}

		// Every ray sees every instance (0xFF); bit 1 lets the fast path tracer look for refractive glass alone (PTF_GLASS_MASK).
		uint32_t GetInstanceMask(bool glass)
		{
			return glass ? 0xFFu : 0xFDu;
		}

		class NormalBasisCache
		{
		public:
			const glm::mat3& GetInverse(const glm::mat4& transform)
			{
				// Only the linear basis feeds the normal matrix. Compare its bits to preserve signed zeros.
				constexpr size_t columnBytes = 3 * sizeof(float);
				if (!m_LastTransform ||
					std::memcmp(&transform[0][0], &(*m_LastTransform)[0][0], columnBytes) != 0 ||
					std::memcmp(&transform[1][0], &(*m_LastTransform)[1][0], columnBytes) != 0 ||
					std::memcmp(&transform[2][0], &(*m_LastTransform)[2][0], columnBytes) != 0)
				{
					m_LastTransform = &transform;
					m_Inverse = glm::inverse(glm::mat3(transform));
				}
				return m_Inverse;
			}

		private:
			const glm::mat4* m_LastTransform = nullptr;
			glm::mat3 m_Inverse;
		};

		nri::Buffer* CreateRawBuffer(uint64_t size, nri::BufferUsageBits usage, nri::MemoryLocation location, const char* name)
		{
			nri::BufferDesc desc = {};
			desc.size = std::max<uint64_t>(size, 256);
			desc.usage = usage;
			nri::Buffer* buffer = nullptr;
			if (RHIDevice::API().CreateCommittedBuffer(RHIDevice::Get(), location, 0.0f, desc, buffer) != nri::Result::SUCCESS)
			{
				LUX_CORE_ERROR_TAG("Renderer", "[RT] Failed to create buffer {} ({} bytes)", name, size);
				return nullptr;
			}
			RHIDevice::API().SetDebugName(buffer, name);
			return buffer;
		}

	}

	RayTracingScene::RayTracingScene()
	{
		// Stable buffer objects: they grow in place (StorageBuffer::Resize) so descriptor sets that hold them
		// rebake on their own when the NRI buffer behind them is replaced.
		StorageBufferSpecification spec;
		spec.AccelerationStructureInput = true;
		spec.DebugName = "RT Vertices";
		m_VertexBuffer = StorageBuffer::Create(256, spec);
		spec.DebugName = "RT Indices";
		m_IndexBuffer = StorageBuffer::Create(256, spec);
		spec.AccelerationStructureInput = false;
		spec.DebugName = "RT Instances";
		m_InstanceBuffer = StorageBuffer::Create(256, spec);
	}

	void RayTracingScene::EnsureCapacity(Ref<StorageBuffer> buffer, uint32_t bytes)
	{
		if (buffer->GetSize() < bytes)
			buffer->Resize(std::max<uint32_t>(bytes, 256u));
	}

	RayTracingScene::~RayTracingScene()
	{
		ReleaseGeometry();
		ReleaseTLAS();
		if (m_BLASScratch)
			Renderer::SubmitResourceFree([scratch = m_BLASScratch]() { RHIDevice::API().DestroyBuffer(scratch); });
	}

	nri::Buffer* RayTracingScene::EnsureBLASScratch(uint64_t bytes)
	{
		if (m_BLASScratch && bytes <= m_BLASScratchCapacity)
			return m_BLASScratch;
		const uint64_t capacity = AlignUp(std::max<uint64_t>(bytes, 256), 64u * 1024u);
		nri::Buffer* replacement = CreateRawBuffer(capacity, nri::BufferUsageBits::SCRATCH, nri::MemoryLocation::DEVICE, "RT BLAS Scratch");
		if (!replacement)
			return nullptr;
		if (m_BLASScratch)
			Renderer::SubmitResourceFree([scratch = m_BLASScratch]() { RHIDevice::API().DestroyBuffer(scratch); });
		m_BLASScratch = replacement;
		m_BLASScratchCapacity = capacity;
		LUX_CORE_INFO_TAG("Renderer", "[RT] persistent BLAS scratch: {} bytes", capacity);
		return m_BLASScratch;
	}

	void RayTracingScene::ReleaseStructures(BLASMap& records)
	{
		if (records.empty())
			return;
		std::vector<nri::AccelerationStructure*> structures;
		for (auto& [key, record] : records)
			structures.push_back(record.Structure);
		records.clear();
		Renderer::SubmitResourceFree([structures = std::move(structures)]()
		{
			for (nri::AccelerationStructure* structure : structures)
				RHIDevice::API().DestroyAccelerationStructure(structure);
		});
	}

	// Leaves out, with a warning, the meshes whose BLASes would not fit in the video memory that is left: a hit on them
	// is missed, which beats filling the card. LUX_RT_MEMORY_LIMIT_MB caps all ray-tracing geometry, for tests.
	template<typename Pending>
	void RayTracingScene::LimitToMemory(std::vector<Pending>& pending)
	{
		m_LeftOut = false;
		if (pending.empty())
			return;
		// Geometry, its upload copy, an uncompacted BLAS and its build scratch, roughly.
		const auto cost = [](uint64_t vertexCount, uint64_t indexCount) { return 2 * (vertexCount * sizeof(PackedRTVertex) + indexCount * 4) + indexCount / 3 * 128 + 64 * 1024; };
		const GPUMemoryStats stats = Renderer::GetGPUMemoryStats();
		const uint64_t reserve = std::max<uint64_t>(1ull << 30, stats.TotalAvailable / 8);
		uint64_t room = stats.TotalAvailable > stats.Used + reserve ? stats.TotalAvailable - stats.Used - reserve : 0;
		if (stats.TotalAvailable == 0)
			room = std::numeric_limits<uint64_t>::max(); // the driver does not say
		if (const std::string limit = FileSystem::GetEnvironmentVariable("LUX_RT_MEMORY_LIMIT_MB"); !limit.empty())
		{
			uint64_t used = 0;
			for (const auto& [key, record] : m_BLASes)
				used += cost(record.VertexCount, record.IndexCount);
			const uint64_t cap = std::strtoull(limit.c_str(), nullptr, 10) << 20;
			room = std::min<uint64_t>(room, cap > used ? cap - used : 0);
		}
		size_t fits = 0;
		for (uint64_t taken = 0; fits < pending.size(); fits++)
		{
			taken += cost(pending[fits].VertexCount, pending[fits].IndexCount);
			if (taken > room)
				break;
		}
		m_LeftOut = fits < pending.size();
		if (m_LeftOut && !m_WarnedMemory)
		{
			m_WarnedMemory = true;
			LUX_CORE_WARN_TAG("Renderer", "[RT] Not enough video memory: {} meshes are left out of ray tracing ({} MiB free for it)", pending.size() - fits, room >> 20);
		}
		pending.erase(pending.begin() + fits, pending.end());
	}

	void RayTracingScene::ReleaseGeometry()
	{
		m_RefitScratch = {};
		m_SkinnedBLASCount = 0;
		m_VertexEnd = m_IndexEnd = 0;
		m_LeftOut = false;
		ReleaseStructures(m_BLASes);
		for (CompactionBatch& batch : m_Compactions)
		{
			Renderer::SubmitResourceFree([pool = batch.Pool, readback = batch.Readback]()
			{
				RHIDevice::API().DestroyQueryPool(pool);
				RHIDevice::API().DestroyBuffer(readback);
			});
		}
		m_Compactions.clear();
	}

	void RayTracingScene::ReleaseTLAS()
	{
		if (!m_TLAS && !m_TLASInstanceBuffer && !m_TLASScratch)
			return;
		Renderer::SubmitResourceFree([as = m_TLAS, descriptor = m_TLASDescriptor, scratch = m_TLASScratch]()
		{
			const NRIInterface& api = RHIDevice::API();
			if (descriptor)
				api.DestroyDescriptor(descriptor);
			if (as)
				api.DestroyAccelerationStructure(as);
			if (scratch)
				api.DestroyBuffer(scratch);
		});
		m_TLAS = nullptr;
		m_TLASDescriptor = nullptr;
		m_TLASInstanceBuffer.Reset();
		m_TLASScratch = nullptr;
		m_TLASCapacity = 0;
		m_InstanceCount = 0;
		m_ParticleCount = 0;
		m_TLASBuilt = false;
	}

	void RayTracingScene::SetTuning(const Tuning& tuning)
	{
		s_TuningBits = (tuning.CompactBLAS ? 1u : 0u) | (tuning.RefitSkinned ? 2u : 0u) | (tuning.UpdateTLAS ? 4u : 0u);
	}

	void RayTracingScene::GatherInstances(const RenderScene* scene, InstanceSnapshot& snapshot,
		bool collectCutouts, bool collectMeshEmitters)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		LUX_CORE_ASSERT(snapshot.GetRefCount() == 1);
		snapshot.Clear();
		static std::atomic<uint64_t> nextSnapshotID{ 1 };
		snapshot.m_ContentID = nextSnapshotID.fetch_add(1, std::memory_order_relaxed);
		if (!scene)
			return;

		const auto& materialScene = scene->GetMaterialScene();
		const auto& materialRows = materialScene.GetMaterials();
		auto& instances = snapshot.m_Instances;
		auto* pathTrace = collectCutouts ? &snapshot.m_PathTrace : nullptr;
		for (const StaticMeshRenderProxy* proxy : scene->GetStaticMeshProxies())
		{
			if (!proxy || !proxy->Visible || !proxy->RayTraced || !proxy->MeshSource || !proxy->StaticMesh)
				continue;
			// A skinned proxy is traced from a CPU-skinned copy (its palette is the raster renderer's), when the mesh has skin data.
			const bool skinned = proxy->IsSkinned();
			if (skinned && proxy->MeshSource->GetBoneInfluences().empty())
				continue;

			const auto& submeshes = proxy->MeshSource->GetSubmeshes();
			const auto& gpuRows = proxy->SubmeshInstances;
			size_t gpuRowIndex = 0;
			Ref<SkinPaletteSnapshot> skinPalette;
			for (uint32_t submeshIndex : proxy->StaticMesh->GetSubmeshes())
			{
				if (submeshIndex >= submeshes.size())
					continue;
				// RenderScene emits rows in selection order for every in-range submesh, including empty ones.
				const size_t gpuRow = gpuRowIndex++;
				const Submesh& submesh = submeshes[submeshIndex];
				if (submesh.IndexCount == 0 || submesh.VertexCount == 0)
					continue;

				InstanceInput& input = instances.emplace_back();
				input.Source = proxy->MeshSource;
				input.Submesh = submeshIndex;
				// A skinned proxy's rows ignore the submesh node transform (RenderScene).
				input.ObjectToWorld = skinned ? proxy->WorldTransform : proxy->WorldTransform * submesh.Transform;
				if (skinned)
				{
					if (!skinPalette)
						skinPalette = Ref<SkinPaletteSnapshot>::Create(proxy->SkinPalette);
					input.Variant = (static_cast<uint64_t>(proxy->EntityID) * 0x9E3779B97F4A7C15ull) | 1ull;
					input.PoseHash = proxy->SkinPaletteHash;
					input.SkinPalette = skinPalette;
				}
				if (gpuRow < gpuRows.size() && gpuRows[gpuRow].InstanceID != InvalidGPUSceneInstanceID
					&& GetGPUSceneSubmeshIndex(gpuRows[gpuRow].Data) == submeshIndex)
				{
					input.MaterialID = GetGPUSceneRenderMaterialID(gpuRows[gpuRow].Data);
				}
				else
				{
					for (const GPUSceneInstanceRef& ref : gpuRows)
					{
						if (ref.InstanceID != InvalidGPUSceneInstanceID && GetGPUSceneSubmeshIndex(ref.Data) == submeshIndex)
						{
							input.MaterialID = GetGPUSceneRenderMaterialID(ref.Data);
							break;
						}
					}
				}
				const MaterialAsset* material = materialScene.GetMaterialAsset(input.MaterialID);
				Ref<MaterialAsset> fallbackMaterial;
				if (!material)
				{
					const AssetHandle materialHandle = proxy->ResolveMaterialHandle(submesh.MaterialIndex);
					if (materialHandle)
					{
						snapshot.m_HasUntrackedMaterial = true;
						fallbackMaterial = AssetManager::GetAsset<MaterialAsset>(materialHandle);
					}
					material = fallbackMaterial.Raw();
				}
				if (material)
				{
					input.Albedo = material->GetAlbedoColor();
					input.Metalness = material->GetMetalness();
					input.Roughness = material->GetRoughness();
					const auto& surface = material->GetSurfaceParameters();
					input.Refractive = material->IsTransparent() && surface.Transmission > 0.0f && surface.IOR > 1.001f;
					const float emission = std::max(material->GetEmission(), 0.0f);
					if (emission == 0.0f && !glm::any(glm::isnan(surface.EmissiveColor)))
						input.Emission = glm::vec3(emission);
					else
					{
						// Preserve the emission calculation's NaN payloads when the intensity is non-finite.
						const auto* data = std::isfinite(emission) ? materialScene.GetSynchronizedAssetData(input.MaterialID) : nullptr;
						if (data)
							input.Emission = glm::vec3(data->Emissive);
						else
						{
							const glm::vec3 emissionColor = glm::clamp(surface.EmissiveColor, glm::vec3(0.0f), glm::vec3(1.0f));
							input.Emission = glm::pow(emissionColor, glm::vec3(2.2f)) * emission;
						}
					}
				}
				if (input.MaterialID < materialRows.size())
				{
					const GPUMaterialData& row = materialRows[input.MaterialID];
					const float cutoff = row.Surface.z;
					input.Glass = row.Refraction.x > 0.0f; // nonzero only for transparent materials
					snapshot.m_HasGlass |= input.Glass;
					input.AlphaTested = row.Metadata.y == static_cast<uint32_t>(GPUMaterialAlphaMode::Masked)
						&& row.TransmissionTextureIndices.y == 0 && cutoff > 0.0f
						&& (row.TextureIndices.x != InvalidGPUTextureIndex || row.BaseColor.a < cutoff);
				}
				if (pathTrace)
				{
					if (input.AlphaTested)
						pathTrace->HasCutouts = true;
					else if (collectMeshEmitters && input.IsSampleableEmitter())
						pathTrace->MeshEmitterIndices.push_back(static_cast<uint32_t>(instances.size() - 1));
				}
			}
		}
	}

	namespace {

		void ReportInvalidGeometry(const MeshSource& source, std::string_view problem)
		{
			static std::atomic_flag reported;
			if (!reported.test_and_set(std::memory_order_relaxed))
				LUX_CORE_ERROR_TAG("Renderer", "[RT] Cannot trace mesh {}. {}", static_cast<uint64_t>(source.Handle), problem);
		}

		// The vertices of one submesh in the layout the shaders read (position + uv.x, normal + uv.y); skinned when a palette is given.
		bool AppendVertices(std::vector<PackedRTVertex>& vertices, const MeshSource& source, const Submesh& submesh, const RayTracingScene::SkinPaletteSnapshot* palette)
		{
			const auto& sourceVertices = source.GetVertices();
			const auto& packedVertices = source.GetPackedCPUVertices();
			const auto& influences = source.GetBoneInfluences();
			const size_t vertexCount = sourceVertices.empty() ? packedVertices.size() : sourceVertices.size();
			const uint64_t end = static_cast<uint64_t>(submesh.BaseVertex) + submesh.VertexCount;
			if (end > vertexCount || (palette && end > influences.size()))
			{
				ReportInvalidGeometry(source, "The submesh references unavailable CPU vertices or bone influences.");
				return false;
			}

			const auto append = [&]<bool Skinned>(const auto& sourceData)
			{
				const size_t start = vertices.size();
				if constexpr (Skinned)
					vertices.resize(start + submesh.VertexCount);
				const auto* matrices = Skinned ? palette->Matrices.data() : nullptr;
				const size_t boneCount = Skinned ? palette->Matrices.size() : 0;
				for (size_t index = submesh.BaseVertex; index < end; ++index)
				{
					const auto& vertex = sourceData[index];
					glm::vec3 position = vertex.Position;
					glm::vec3 normal;
					if constexpr (requires { vertex.GetNormal(); })
						normal = vertex.GetNormal();
					else
						normal = vertex.Normal;

					if constexpr (Skinned)
					{
						// Linear blend skinning, as Skinning.glsl: the weighted sum of the palette matrices.
						glm::mat4 blended(0.0f);
						float weightSum = 0.0f;
						const BoneInfluence& influence = influences[index];
						if (influence.Weights[1] == 0.0f && influence.Weights[2] == 0.0f && influence.Weights[3] == 0.0f)
						{
							const uint32_t bone = influence.BoneInfoIndices[0];
							const float weight = influence.Weights[0];
							if (weight > 1e-6f && bone < boneCount)
							{
								blended += matrices[bone] * weight;
								weightSum = weight;
							}
						}
						else
						{
							for (int i = 0; i < 4; i++)
							{
								const uint32_t bone = influence.BoneInfoIndices[i];
								const float weight = influence.Weights[i];
								if (weight > 0.0f && bone < boneCount)
								{
									blended += matrices[bone] * weight;
									weightSum += weight;
								}
							}
						}
						// As on the GPU, unweighted vertices stay in bind pose.
						if (weightSum > 1e-6f)
						{
							position = glm::vec3(blended * glm::vec4(position, 1.0f));
							normal = glm::normalize(glm::mat3(blended) * normal);
						}
					}
					// w components carry the uv the raster shader uses, (u, 1 - v), for material textures.
					const PackedRTVertex packed{ glm::vec4(position, vertex.Texcoord.x), glm::vec4(normal, 1.0f - vertex.Texcoord.y) };
					if constexpr (Skinned)
						vertices[start + index - submesh.BaseVertex] = packed;
					else
						vertices.push_back(packed);
				}
			};
			const auto appendFormat = [&](const auto& sourceData)
			{
				if (palette)
					append.template operator()<true>(sourceData);
				else
					append.template operator()<false>(sourceData);
			};
			if (sourceVertices.empty())
				appendFormat(packedVertices);
			else
				appendFormat(sourceVertices);
			return true;
		}

		nri::BottomLevelGeometryDesc MakeGeometry(nri::Buffer* vertexBuffer, nri::Buffer* indexBuffer, uint32_t vertexBase, uint32_t vertexCount, uint32_t indexBase, uint32_t indexCount)
		{
			nri::BottomLevelGeometryDesc geometry = {};
			geometry.flags = nri::BottomLevelGeometryBits::OPAQUE_GEOMETRY;
			geometry.type = nri::BottomLevelGeometryType::TRIANGLES;
			geometry.triangles.vertexBuffer = vertexBuffer;
			geometry.triangles.vertexOffset = static_cast<uint64_t>(vertexBase) * sizeof(PackedRTVertex);
			geometry.triangles.vertexNum = vertexCount;
			geometry.triangles.vertexStride = sizeof(PackedRTVertex);
			geometry.triangles.vertexFormat = nri::Format::RGB32_SFLOAT;
			geometry.triangles.indexBuffer = indexBuffer;
			geometry.triangles.indexOffset = static_cast<uint64_t>(indexBase) * sizeof(uint32_t);
			geometry.triangles.indexNum = indexCount;
			geometry.triangles.indexType = nri::IndexType::UINT32;
			return geometry;
		}

		void RecordASBarrier(const NRIInterface& api, nri::CommandBuffer* commands)
		{
			// The TLAS build (and the shaders) read what the builds wrote.
			nri::GlobalBarrierDesc global = {};
			global.before = { nri::AccessBits::ACCELERATION_STRUCTURE_WRITE, nri::StageBits::ACCELERATION_STRUCTURE };
			global.after = { nri::AccessBits::ACCELERATION_STRUCTURE_READ,
				nri::StageBits::ACCELERATION_STRUCTURE | nri::StageBits::COMPUTE_SHADER | nri::StageBits::FRAGMENT_SHADER };
			if (RHIDevice::SupportsShaderExecutionReordering())
				global.after.stages |= nri::StageBits::RAY_TRACING_SHADERS;
			nri::BarrierDesc barrier = {};
			barrier.globals = &global;
			barrier.globalNum = 1;
			api.CmdBarrier(*commands, barrier);
		}

		void RecordASBuildDependencies(const NRIInterface& api, nri::CommandBuffer* commands, nri::Buffer* scratch)
		{
			// Builds reuse the scratch and refits write AS memory still readable by the previous frame.
			auto readerStages = nri::StageBits::ACCELERATION_STRUCTURE | nri::StageBits::COMPUTE_SHADER | nri::StageBits::FRAGMENT_SHADER;
			if (RHIDevice::SupportsShaderExecutionReordering())
				readerStages |= nri::StageBits::RAY_TRACING_SHADERS;
			const nri::GlobalBarrierDesc traversal = {
				{ nri::AccessBits::ACCELERATION_STRUCTURE_READ, readerStages },
				{ nri::AccessBits::ACCELERATION_STRUCTURE_WRITE, nri::StageBits::ACCELERATION_STRUCTURE }
			};
			const nri::AccessStage scratchAccess{ nri::AccessBits::SCRATCH_BUFFER, nri::StageBits::ACCELERATION_STRUCTURE };
			const nri::BufferBarrierDesc scratchReuse{ scratch, scratchAccess, scratchAccess };
			nri::BarrierDesc barrier = {};
			barrier.globals = &traversal;
			barrier.globalNum = 1;
			barrier.buffers = &scratchReuse;
			barrier.bufferNum = 1;
			api.CmdBarrier(*commands, barrier);
		}

	}

	void RayTracingScene::RT_ObserveGeometry(const std::vector<InstanceInput>& instances)
	{
		const uint64_t visit = ++m_GeometryVisit;
		m_ObservedGeometryKeys.clear();
		m_ObservedGeometryKeys.reserve(instances.size());
		m_ObservedGeometryFirstInstances.clear();
		m_ObservedSkinnedInstances.clear();
		m_ObservedGeometryFirstInstances.reserve(m_ObservedGeometryVisits.size());
		bool membershipChanged = false;
		for (size_t i = 0; i < instances.size(); i++)
		{
			const SubmeshKey key = KeyOf(instances[i]);
			const bool repeated = !m_ObservedGeometryKeys.empty() && m_ObservedGeometryKeys.back() == key;
			m_ObservedGeometryKeys.push_back(key);
			if (key.Variant != 0)
				m_ObservedSkinnedInstances.push_back(i);
			if (repeated)
				continue;

			const auto [entry, inserted] = m_ObservedGeometryVisits.try_emplace(key, visit);
			if (inserted || entry->second != visit)
			{
				entry->second = visit;
				m_ObservedGeometryFirstInstances.push_back(i);
			}
			membershipChanged |= inserted;
		}

		if (m_ObservedGeometryFirstInstances.size() != m_ObservedGeometryVisits.size())
		{
			std::erase_if(m_ObservedGeometryVisits, [visit](const auto& entry) { return entry.second != visit; });
			membershipChanged = true;
		}
		if (membershipChanged)
			m_ObservedGeometryRevision++;
	}

	bool RayTracingScene::RT_InstancesMatch(const std::vector<InstanceInput>& instances)
	{
		if (!IsValid())
			return instances.empty();
		if (instances.size() != m_InstanceCount)
			return false;

		// An unsuccessful TLAS update invalidates the scene before these staging rows can be reused.
		const auto rowMatches = [&](size_t i)
		{
			const InstanceInput& input = instances[i];
			const GPUInstance& cached = m_TLASGPUInstances[i];
			const auto [worldRow0, worldRow1, worldRow2] = GetWorldRows(input.ObjectToWorld);
			const glm::vec4 albedoMetal(input.Albedo, input.Metalness);
			const glm::vec4 emissionRough(input.Emission, input.Roughness);
			return input.MaterialID == cached.Info.z && GetInstanceFlags(input.AlphaTested) == m_TLASBuildInstances[i].flags && GetInstanceMask(input.Glass) == m_TLASBuildInstances[i].mask &&
				std::memcmp(&worldRow0, &cached.WorldRow0, sizeof(glm::vec4)) == 0 &&
				std::memcmp(&worldRow1, &cached.WorldRow1, sizeof(glm::vec4)) == 0 &&
				std::memcmp(&worldRow2, &cached.WorldRow2, sizeof(glm::vec4)) == 0 &&
				std::memcmp(&albedoMetal, &cached.AlbedoMetal, sizeof(glm::vec4)) == 0 &&
				std::memcmp(&emissionRough, &cached.EmissionRough, sizeof(glm::vec4)) == 0;
		};

		// Editing or animating the same object can invalidate this row every frame.
		if (m_LastChangedInstance != 0 && m_LastChangedInstance < instances.size() && !rowMatches(m_LastChangedInstance))
			return false;

		for (size_t i = 0; i < instances.size(); ++i)
		{
			if (!rowMatches(i))
			{
				m_LastChangedInstance = i;
				return false;
			}
		}
		return true;
	}

	void RayTracingScene::RT_SetParticles(ParticleSet&& particles)
	{
		m_Particles = std::move(particles);
		m_ParticleFrame = Renderer::RT_GetFrameNumber();
	}

	uint64_t RayTracingScene::RT_Update(Ref<RenderCommandBuffer> cb, const InstanceSnapshot& snapshot)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		const uint64_t frame = Renderer::RT_GetFrameNumber();
		if (m_LastUpdateFrame == frame || !RHIDevice::SupportsRayQuery())
			return m_Revision;
		m_LastUpdateFrame = frame;

		Tuning tuning;
		const uint32_t bits = s_TuningBits.load();
		tuning.CompactBLAS = (bits & 1u) != 0;
		tuning.RefitSkinned = (bits & 2u) != 0;
		tuning.UpdateTLAS = (bits & 4u) != 0;

		// Which meshes are present decides the geometry; transforms and materials only the TLAS; a skin pose only the skinned BLAS.
		const auto& instances = snapshot.GetInstances();
		const bool sameSnapshot = snapshot.m_ContentID != 0 && snapshot.m_ContentID == m_BuiltSnapshotID;
		if (m_ParticleFrame != frame)
			m_Particles = {};
		const bool hasParticles = !m_Particles.Inputs.empty();
		const bool particlesChanged = (hasParticles ? m_Particles.Signature : 0) != m_BuiltParticleSignature;
		if (hasParticles)
		{
			m_GeometryInputs.assign(instances.begin(), instances.end());
			for (const ParticleInput& particle : m_Particles.Inputs)
				m_GeometryInputs.push_back(particle.Geometry);
		}
		else
			m_GeometryInputs.clear();
		const auto& geometry = hasParticles ? m_GeometryInputs : instances;
		// Without particles, now or in the last build, an unchanged snapshot has unchanged keys.
		const bool sameGeometryOrder = (sameSnapshot && !hasParticles && !particlesChanged) || std::ranges::equal(m_ObservedGeometryKeys, geometry,
			[](const SubmeshKey& key, const InstanceInput& input) { return key == KeyOf(input); });
		// Transform, material and pose changes leave the observed submesh keys intact.
		if (!sameGeometryOrder)
			RT_ObserveGeometry(geometry);
		// Meshes left out for memory get a few more tries: BLASes freed just before still counted as used.
		if (m_ObservedGeometryRevision != m_BuiltGeometryRevision)
			m_Retries = 3;
		const bool retry = m_LeftOut && m_Retries > 0 && frame >= m_BuildFrame + 60;
		if (retry)
			m_Retries--;
		const bool geometryChanged = retry || m_ObservedGeometryRevision != m_BuiltGeometryRevision;
		const bool poseSequenceChanged = !sameSnapshot && !std::ranges::equal(m_ObservedSkinnedInstances, m_BuiltSkinPoses,
			[&](size_t index, const SkinnedPoseKey& built)
			{
				return built.Geometry == m_ObservedGeometryKeys[index] && built.PoseHash == instances[index].PoseHash;
			});
		// When draw order changes, check the built BLASes by key before treating a pose as changed.
		const bool poseChanged = poseSequenceChanged && (sameGeometryOrder || geometryChanged ||
			std::ranges::any_of(m_ObservedSkinnedInstances, [&](size_t index)
			{
				const auto built = m_BLASes.find(m_ObservedGeometryKeys[index]);
				return built == m_BLASes.end() || built->second.PoseHash != instances[index].PoseHash;
			}));
		// Geometry and pose changes already require an update and a new scene revision.
		const bool sceneChanged = geometryChanged || poseChanged || particlesChanged ||
			(!sameSnapshot && (!sameGeometryOrder || !RT_InstancesMatch(instances)));

		// Compaction swaps BLASes a few frames after their build; the TLAS then points at the new ones.
		const bool compacted = ProcessCompaction(cb);
		if (!sceneChanged && !compacted && HasTLAS())
		{
			m_BuiltSnapshotID = snapshot.m_ContentID;
			return m_Revision;
		}

		// A failed BLAS or TLAS update must compare the next submitted snapshot again.
		m_BuiltSnapshotID = 0;
		m_BuiltParticleSignature = 0;
		if (geometry.empty())
		{
			ReleaseGeometry();
			ReleaseTLAS();
			std::vector<GPUInstance>().swap(m_TLASGPUInstances);
			std::vector<nri::TopLevelInstance>().swap(m_TLASBuildInstances);
			m_BuiltGeometryRevision = m_ObservedGeometryRevision;
			m_BuiltSkinPoses.clear();
			if (BuildTLAS(cb, instances, false, true, false, false, tuning))
				m_BuiltSnapshotID = snapshot.m_ContentID;
			else
				ReleaseTLAS();
			return ++m_Revision;
		}

		const bool rebuiltBLAS = geometryChanged || (poseChanged && !tuning.RefitSkinned);
		const bool refitBLAS = !rebuiltBLAS && poseChanged;
		if ((rebuiltBLAS && !BuildGeometry(cb, geometry)) ||
			(refitBLAS && !RefitSkinned(cb, instances)))
		{
			if (rebuiltBLAS)
				m_BuiltGeometryRevision = 0;
			ReleaseTLAS();
			return ++m_Revision;
		}

		m_BuiltGeometryRevision = m_ObservedGeometryRevision;
		if (poseSequenceChanged)
		{
			m_BuiltSkinPoses.clear();
			m_BuiltSkinPoses.reserve(m_ObservedSkinnedInstances.size());
			for (const size_t index : m_ObservedSkinnedInstances)
				m_BuiltSkinPoses.push_back({ m_ObservedGeometryKeys[index], instances[index].PoseHash });
		}
		const bool wasValid = IsValid();
		if (!BuildTLAS(cb, instances, rebuiltBLAS, compacted, sameGeometryOrder, refitBLAS, tuning))
		{
			ReleaseTLAS();
			return wasValid ? ++m_Revision : m_Revision;
		}
		m_BuiltSnapshotID = snapshot.m_ContentID;
		m_BuiltParticleSignature = hasParticles ? m_Particles.Signature : 0;
		if (sceneChanged || !wasValid)
			m_Revision++; // A successful compaction of an otherwise unchanged scene preserves the image.
		return m_Revision;
	}

	// Builds BLASes only for meshes that have none yet and frees those whose mesh left the scene, so streaming never
	// rebuilds what is already there. Vertex and index data sit in one buffer each: new data goes at the end, and the
	// buffers are packed again (no BLAS is rebuilt for that) when they are full or mostly dead.
	bool RayTracingScene::BuildGeometry(Ref<RenderCommandBuffer> cb, const std::vector<InstanceInput>& instances)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		const NRIInterface& api = RHIDevice::API();
		const Tuning tuning = [&]
		{
			Tuning t;
			t.CompactBLAS = (s_TuningBits.load() & 1u) != 0;
			return t;
		}();
		m_RefitScratch = {};
		m_BuildFrame = m_LastUpdateFrame;

		struct Pending { SubmeshKey Key; size_t Instance; uint32_t VertexBase; uint32_t VertexCount; uint32_t IndexBase; uint32_t IndexCount; uint64_t PoseHash; };
		std::vector<Pending> pending, kept;
		std::unordered_map<SubmeshKey, BLASRecord, SubmeshKeyHash> retained;
		// Observation keeps the first instance of each key in input order, including its skin pose.
		for (const size_t firstInstance : m_ObservedGeometryFirstInstances)
		{
			const InstanceInput& input = instances[firstInstance];
			const SubmeshKey& key = m_ObservedGeometryKeys[firstInstance];
			const Submesh& submesh = key.Source->GetSubmeshes()[key.Submesh];
			Pending entry = { key, firstInstance, 0, submesh.VertexCount, 0, submesh.IndexCount, key.Variant != 0 ? input.PoseHash : 0 };
			const auto found = m_BLASes.find(key);
			if (found != m_BLASes.end() && found->second.VertexCount == entry.VertexCount && found->second.IndexCount == entry.IndexCount
				&& found->second.PoseHash == entry.PoseHash)
			{
				retained.insert(m_BLASes.extract(found));
				kept.push_back(entry);
			}
			else
				pending.push_back(entry);
		}
		// Whatever is left has no instance any more, or is out of date.
		ReleaseStructures(m_BLASes);
		m_BLASes = std::move(retained);

		LimitToMemory(pending);

		uint64_t liveVertices = 0, liveIndices = 0, newVertices = 0, newIndices = 0;
		for (const Pending& entry : kept)
			liveVertices += entry.VertexCount, liveIndices += entry.IndexCount;
		for (const Pending& entry : pending)
			newVertices += entry.VertexCount, newIndices += entry.IndexCount;
		const bool repack = m_VertexEnd == 0
			|| (m_VertexEnd + newVertices) * sizeof(PackedRTVertex) > m_VertexBuffer->GetSize()
			|| (m_IndexEnd + newIndices) * sizeof(uint32_t) > m_IndexBuffer->GetSize()
			|| m_VertexEnd - liveVertices > std::max<uint64_t>(liveVertices + newVertices, 65536);
		if (repack)
			m_VertexEnd = m_IndexEnd = 0;

		std::vector<PackedRTVertex> vertices;
		std::vector<uint32_t> indices;
		const uint64_t firstVertex = m_VertexEnd, firstIndex = m_IndexEnd;
		const auto append = [&](Pending& entry)
		{
			const InstanceInput& input = instances[entry.Instance];
			const SubmeshKey& key = entry.Key;
			const Submesh& submesh = key.Source->GetSubmeshes()[key.Submesh];
			const auto& sourceIndices = key.Source->GetIndices();
			entry.VertexBase = static_cast<uint32_t>(firstVertex + vertices.size());
			entry.IndexBase = static_cast<uint32_t>(firstIndex + indices.size());
			if (!AppendVertices(vertices, *key.Source, submesh, input.SkinPalette.Raw()))
				return false;
			if (static_cast<uint64_t>(submesh.BaseIndex) + submesh.IndexCount > static_cast<uint64_t>(sourceIndices.size()) * 3)
			{
				ReportInvalidGeometry(*key.Source, "The submesh references unavailable triangle indices.");
				return false;
			}
			// Index stores three packed uint32_t values. Validate local indices before upload.
			const auto sourceBytes = std::as_bytes(std::span(sourceIndices));
			const size_t start = indices.size();
			indices.resize(start + submesh.IndexCount);
			const auto appended = std::span(indices).subspan(start);
			if (!appended.empty())
				std::memcpy(appended.data(), sourceBytes.data() + static_cast<size_t>(submesh.BaseIndex) * sizeof(uint32_t), appended.size_bytes());
			if (std::any_of(appended.begin(), appended.end(), [&](uint32_t index) { return index >= submesh.VertexCount; }))
			{
				ReportInvalidGeometry(*key.Source, "A triangle index is outside the submesh's vertex range.");
				return false;
			}
			return true;
		};
		if (repack)
		{
			for (Pending& entry : kept)
			{
				if (!append(entry))
					return false;
				BLASRecord& record = m_BLASes[entry.Key];
				record.VertexBase = entry.VertexBase;
				record.IndexBase = entry.IndexBase;
			}
		}
		for (Pending& entry : pending)
		{
			if (!append(entry))
				return false;
		}

		if (repack)
		{
			// Room to append into before the next repack.
			EnsureCapacity(m_VertexBuffer, static_cast<uint32_t>(vertices.size() * sizeof(PackedRTVertex) * 5 / 4));
			EnsureCapacity(m_IndexBuffer, static_cast<uint32_t>(indices.size() * sizeof(uint32_t) * 5 / 4));
		}
		if ((!vertices.empty() && !cb->RT_WriteBuffer(m_VertexBuffer->GetBuffer(), vertices.data(), vertices.size() * sizeof(PackedRTVertex), firstVertex * sizeof(PackedRTVertex))) ||
			(!indices.empty() && !cb->RT_WriteBuffer(m_IndexBuffer->GetBuffer(), indices.data(), indices.size() * sizeof(uint32_t), firstIndex * sizeof(uint32_t))))
		{
			LUX_CORE_ERROR_TAG("Renderer", "[RT] Failed to upload BLAS geometry");
			m_VertexEnd = m_IndexEnd = 0; // pack again next time
			return false;
		}
		m_VertexEnd = firstVertex + vertices.size();
		m_IndexEnd = firstIndex + indices.size();

		// One BLAS (one geometry) per submesh. Skinned ones can be refit; static ones compacted.
		std::vector<nri::BottomLevelGeometryDesc> geometries(pending.size());
		std::vector<nri::BuildBottomLevelAccelerationStructureDesc> builds(pending.size());
		std::vector<nri::AccelerationStructure*> structures(pending.size(), nullptr);
		uint64_t scratchTotal = 0;
		const uint64_t scratchAlignment = std::max(1u, RHIDevice::GetDesc().memoryAlignment.scratchBufferOffset);
		for (size_t i = 0; i < pending.size(); i++)
		{
			geometries[i] = MakeGeometry(m_VertexBuffer->GetRHIBuffer(), m_IndexBuffer->GetRHIBuffer(), pending[i].VertexBase, pending[i].VertexCount, pending[i].IndexBase, pending[i].IndexCount);

			nri::AccelerationStructureDesc desc = {};
			desc.geometries = &geometries[i];
			desc.geometryOrInstanceNum = 1;
			desc.flags = nri::AccelerationStructureBits::PREFER_FAST_TRACE;
			if (pending[i].Key.Variant != 0)
				desc.flags = desc.flags | nri::AccelerationStructureBits::ALLOW_UPDATE;
			else if (tuning.CompactBLAS)
				desc.flags = desc.flags | nri::AccelerationStructureBits::ALLOW_COMPACTION;
			desc.type = nri::AccelerationStructureType::BOTTOM_LEVEL;
			if (api.CreateCommittedAccelerationStructure(RHIDevice::Get(), nri::MemoryLocation::DEVICE, 0.0f, desc, structures[i]) != nri::Result::SUCCESS)
			{
				// Out of memory: keep the ones that were made, and try the rest later.
				LUX_CORE_ERROR_TAG("Renderer", "[RT] Failed to create a BLAS: {} meshes are left out of ray tracing", pending.size() - i);
				structures.resize(i);
				pending.resize(i);
				m_LeftOut = true;
				break;
			}
			builds[i].scratchOffset = scratchTotal;
			scratchTotal += AlignUp(api.GetAccelerationStructureBuildScratchBufferSize(*structures[i]), scratchAlignment);
		}

		nri::Buffer* scratch = EnsureBLASScratch(scratchTotal);
		if (!scratch)
		{
			Renderer::SubmitResourceFree([structures = std::move(structures)]() {
				for (auto* structure : structures)
					RHIDevice::API().DestroyAccelerationStructure(structure);
			});
			structures.clear();
			pending.clear();
			m_LeftOut = true;
		}
		builds.resize(pending.size());
		CompactionBatch batch;
		for (size_t i = 0; i < pending.size(); i++)
		{
			nri::BuildBottomLevelAccelerationStructureDesc& build = builds[i];
			build.dst = structures[i];
			build.geometries = &geometries[i];
			build.geometryNum = 1;
			build.scratchBuffer = scratch;

			BLASRecord record;
			record.Structure = structures[i];
			record.DeviceAddress = api.GetAccelerationStructureHandle(*record.Structure);
			record.VertexBase = pending[i].VertexBase;
			record.IndexBase = pending[i].IndexBase;
			record.VertexCount = pending[i].VertexCount;
			record.IndexCount = pending[i].IndexCount;
			record.Updatable = pending[i].Key.Variant != 0;
			if (record.Updatable)
			{
				record.RefitScratchBytes = AlignUp(api.GetAccelerationStructureUpdateScratchBufferSize(*record.Structure), scratchAlignment);
			}
			record.PoseHash = pending[i].PoseHash;
			record.Source = instances[pending[i].Instance].Source;
			m_BLASes[pending[i].Key] = record;

			if (tuning.CompactBLAS && !record.Updatable)
			{
				batch.Keys.push_back(pending[i].Key);
				batch.Sources.push_back(structures[i]);
			}
		}

		// Refits walk the skinned BLASes in the order their vertices sit in the buffer.
		std::vector<BLASRecord*> updatable;
		m_TriangleCount = 0;
		for (auto& [key, record] : m_BLASes)
		{
			m_TriangleCount += record.IndexCount / 3;
			if (record.Updatable)
				updatable.push_back(&record);
		}
		std::ranges::sort(updatable, {}, [](const BLASRecord* record) { return record->VertexBase; });
		m_SkinnedBLASCount = static_cast<uint32_t>(updatable.size());
		for (uint32_t i = 0; i < m_SkinnedBLASCount; i++)
			updatable[i]->RefitOrdinal = i;

		if (!builds.empty())
		{
			cb->RT_RequireBufferState(m_VertexBuffer->GetBuffer().GetTracked(), ResourceState::AccelStructBuildInput);
			cb->RT_RequireBufferState(m_IndexBuffer->GetBuffer().GetTracked(), ResourceState::AccelStructBuildInput);
			if (nri::CommandBuffer* commands = cb->RT_BeginNRITransfer())
			{
				Renderer::RT_BeginGPUPerfMarker(cb, "RTBLASBuild");
				RecordASBuildDependencies(api, commands, scratch);
				api.CmdBuildBottomLevelAccelerationStructures(*commands, builds.data(), static_cast<uint32_t>(builds.size()));
				RecordASBarrier(api, commands);

				// Ask the GPU how small each static BLAS could be; the answer is read a few frames later (ProcessCompaction).
				if (!batch.Keys.empty())
				{
					const uint32_t count = static_cast<uint32_t>(batch.Keys.size());
					if (api.CreateQueryPool(RHIDevice::Get(), { nri::QueryType::ACCELERATION_STRUCTURE_COMPACTED_SIZE, count }, batch.Pool) == nri::Result::SUCCESS)
					{
						batch.Readback = CreateRawBuffer(count * sizeof(uint64_t), nri::BufferUsageBits::NONE, nri::MemoryLocation::HOST_READBACK, "RT BLAS Compacted Sizes");
						if (batch.Readback)
						{
							api.CmdResetQueries(*commands, *batch.Pool, 0, count);
							api.CmdWriteAccelerationStructureSizes(*commands, batch.Sources.data(), count, *batch.Pool, 0);
							api.CmdCopyQueries(*commands, *batch.Pool, 0, count, *batch.Readback, 0);
							const nri::GlobalBarrierDesc toHost{
								{ nri::AccessBits::COPY_DESTINATION, nri::StageBits::COPY },
								{ nri::AccessBits::HOST_READ, nri::StageBits::HOST }
							};
							nri::BarrierDesc barrier{};
							barrier.globals = &toHost;
							barrier.globalNum = 1;
							api.CmdBarrier(*commands, barrier);
							batch.IssuedAt = m_LastUpdateFrame;
							m_Compactions.push_back(std::move(batch));
						}
						else
						{
							api.DestroyQueryPool(batch.Pool);
						}
					}
				}
				Renderer::RT_EndGPUPerfMarker(cb);
				cb->RT_EndNRISegment();
			}
			else
				return false;
		}
		return true;
	}

	bool RayTracingScene::RefitSkinned(Ref<RenderCommandBuffer> cb, const std::vector<InstanceInput>& instances)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		const NRIInterface& api = RHIDevice::API();

		auto& refits = m_RefitScratch.Entries;
		refits.clear();
		uint64_t scratchTotal = 0;
		bool inVertexOrder = true;
		for (const InstanceInput& input : instances)
		{
			if (input.Variant == 0)
				continue;
			const SubmeshKey key = KeyOf(input);
			auto it = m_BLASes.find(key);
			if (it == m_BLASes.end() || !it->second.Updatable || !it->second.Structure || it->second.PoseHash == input.PoseHash)
				continue;
			BLASRecord& record = it->second;
			if (record.RefitIndex < refits.size() && refits[record.RefitIndex].Record == &record)
				continue;
			inVertexOrder = inVertexOrder && (refits.empty() || refits.back().Record->VertexBase < record.VertexBase);
			record.RefitIndex = static_cast<uint32_t>(refits.size());
			refits.push_back({ &record, &input, scratchTotal });
			scratchTotal += record.RefitScratchBytes;
		}
		if (refits.empty())
			return true;

		auto& orderedIndices = m_RefitScratch.OrderedIndices;
		orderedIndices.clear();
		// Scan the dense BLAS order only when at least half the skinned BLASes are being refit.
		if (!inVertexOrder && refits.size() >= (static_cast<size_t>(m_SkinnedBLASCount) + 1) / 2)
		{
			constexpr uint32_t unused = std::numeric_limits<uint32_t>::max();
			orderedIndices.resize(m_SkinnedBLASCount, unused);
			for (uint32_t i = 0; i < refits.size(); i++)
			{
				const auto& refit = refits[i];
				// Reorder only while each upload still fits its original disjoint vertex allocation.
				if (refit.Input->Source->GetSubmeshes()[refit.Input->Submesh].VertexCount != refit.Record->VertexCount)
				{
					orderedIndices.clear();
					break;
				}
				orderedIndices[refit.Record->RefitOrdinal] = i;
			}
			std::erase(orderedIndices, unused);
		}

		auto& geometries = m_RefitScratch.Geometries;
		auto& builds = m_RefitScratch.Builds;
		geometries.resize(refits.size());
		builds.resize(refits.size());
		nri::Buffer* scratch = EnsureBLASScratch(scratchTotal);
		if (!scratch)
			return false;
		auto& vertices = m_RefitScratch.Vertices;
		vertices.clear();
		constexpr size_t maxBatchedVertices = (512 * 1024) / sizeof(PackedRTVertex);
		size_t firstVertex = 0;
		const auto flushVertices = [&]()
		{
			if (!vertices.empty() && !cb->RT_WriteBuffer(m_VertexBuffer->GetBuffer(), vertices.data(),
				vertices.size() * sizeof(PackedRTVertex), firstVertex * sizeof(PackedRTVertex)))
			{
				LUX_CORE_ERROR_TAG("Renderer", "[RT] Failed to upload skinned BLAS vertices");
				return false;
			}
			vertices.clear();
			return true;
		};

		const uint32_t* uploadOrder = orderedIndices.empty() ? nullptr : orderedIndices.data();
		for (size_t i = 0; i < refits.size(); i++)
		{
			const BLASRefit& refit = refits[uploadOrder ? uploadOrder[i] : i];
			BLASRecord& record = *refit.Record;
			const InstanceInput& input = *refit.Input;
			const Submesh& submesh = input.Source->GetSubmeshes()[input.Submesh];
			if (submesh.VertexCount == 0)
			{
				LUX_CORE_ERROR_TAG("Renderer", "[RT] Cannot refit an empty skinned submesh");
				return false;
			}
			if (!vertices.empty() && (record.VertexBase != firstVertex + vertices.size()
				|| vertices.size() + submesh.VertexCount > maxBatchedVertices) && !flushVertices())
				return false;
			if (vertices.empty())
			{
				firstVertex = record.VertexBase;
				vertices.reserve(submesh.VertexCount);
			}
			if (!AppendVertices(vertices, *input.Source, submesh, input.SkinPalette.Raw()))
				return false;
			geometries[i] = MakeGeometry(m_VertexBuffer->GetRHIBuffer(), m_IndexBuffer->GetRHIBuffer(), record.VertexBase, record.VertexCount, record.IndexBase, record.IndexCount);
			builds[i] = {};
			builds[i].dst = record.Structure;
			builds[i].src = record.Structure; // an update in place
			builds[i].geometries = &geometries[i];
			builds[i].geometryNum = 1;
			builds[i].scratchBuffer = scratch;
			builds[i].scratchOffset = refit.ScratchOffset;
		}
		if (!flushVertices())
			return false;
		cb->RT_RequireBufferState(m_VertexBuffer->GetBuffer().GetTracked(), ResourceState::AccelStructBuildInput);
		cb->RT_RequireBufferState(m_IndexBuffer->GetBuffer().GetTracked(), ResourceState::AccelStructBuildInput);
		if (nri::CommandBuffer* commands = cb->RT_BeginNRITransfer())
		{
			Renderer::RT_BeginGPUPerfMarker(cb, "RTBLASRefit");
			RecordASBuildDependencies(api, commands, scratch);
			api.CmdBuildBottomLevelAccelerationStructures(*commands, builds.data(), static_cast<uint32_t>(builds.size()));
			RecordASBarrier(api, commands);
			Renderer::RT_EndGPUPerfMarker(cb);
			cb->RT_EndNRISegment();
		}
		else
			return false;
		for (const BLASRefit& refit : refits)
			refit.Record->PoseHash = refit.Input->PoseHash;
		m_BLASRefits += static_cast<uint32_t>(refits.size());
		if (m_BLASRefits == static_cast<uint32_t>(refits.size()))
			LUX_CORE_INFO_TAG("Renderer", "[RT] skinned BLASes are refit in place ({} this frame)", refits.size());
		return true;
	}

	bool RayTracingScene::ProcessCompaction(Ref<RenderCommandBuffer> cb)
	{
		if (m_Compactions.empty())
			return false;
		const NRIInterface& api = RHIDevice::API();
		bool swapped = false;
		for (size_t b = 0; b < m_Compactions.size();)
		{
			CompactionBatch& batch = m_Compactions[b];
			if (m_LastUpdateFrame - batch.IssuedAt < Renderer::GetConfig().FramesInFlight)
			{
				b++;
				continue;
			}

			// BeginFrame already waited for the slot whose submission wrote these sizes.
			std::vector<uint64_t> sizes(batch.Keys.size(), 0);
			if (const void* mapped = api.MapBuffer(*batch.Readback, 0, sizes.size() * sizeof(uint64_t)))
			{
				std::memcpy(sizes.data(), mapped, sizes.size() * sizeof(uint64_t));
				api.UnmapBuffer(*batch.Readback);
			}

			std::vector<nri::AccelerationStructure*> retired;
			uint64_t bytesBefore = 0, bytesAfter = 0;
			if (nri::CommandBuffer* commands = cb->RT_BeginNRITransfer())
			{
				for (size_t i = 0; i < batch.Keys.size(); i++)
				{
					auto it = m_BLASes.find(batch.Keys[i]);
					if (it == m_BLASes.end() || it->second.Structure != batch.Sources[i] || sizes[i] == 0)
						continue; // rebuilt or freed since
					nri::MemoryDesc memory = {};
					api.GetAccelerationStructureMemoryDesc(*batch.Sources[i], nri::MemoryLocation::DEVICE, memory);
					if (sizes[i] >= memory.size)
						continue; // nothing to gain
					nri::AccelerationStructureDesc desc = {};
					desc.optimizedSize = sizes[i];
					const BLASRecord& record = it->second;
					const nri::BottomLevelGeometryDesc geometry = MakeGeometry(m_VertexBuffer->GetRHIBuffer(), m_IndexBuffer->GetRHIBuffer(),
						record.VertexBase, record.VertexCount, record.IndexBase, record.IndexCount);
					desc.geometries = &geometry;
					desc.geometryOrInstanceNum = 1;
					desc.flags = nri::AccelerationStructureBits::PREFER_FAST_TRACE;
					desc.type = nri::AccelerationStructureType::BOTTOM_LEVEL;
					nri::AccelerationStructure* compact = nullptr;
					if (api.CreateCommittedAccelerationStructure(RHIDevice::Get(), nri::MemoryLocation::DEVICE, 0.0f, desc, compact) != nri::Result::SUCCESS)
						continue;
					api.CmdCopyAccelerationStructure(*commands, *compact, *batch.Sources[i], nri::CopyMode::COMPACT);
					it->second.Structure = compact;
					it->second.DeviceAddress = api.GetAccelerationStructureHandle(*compact);
					retired.push_back(batch.Sources[i]);
					bytesBefore += memory.size;
					bytesAfter += sizes[i];
					swapped = true;
				}
				if (!retired.empty())
					RecordASBarrier(api, commands);
				cb->RT_EndNRISegment();
			}
			if (!retired.empty())
			{
				m_CompactedBLASes += static_cast<uint32_t>(retired.size());
				LUX_CORE_INFO_TAG("Renderer", "[RT] compacted {} BLASes: {:.2f} MiB -> {:.2f} MiB", retired.size(), bytesBefore / 1048576.0, bytesAfter / 1048576.0);
				Renderer::SubmitResourceFree([retired = std::move(retired)]()
				{
					for (nri::AccelerationStructure* structure : retired)
						RHIDevice::API().DestroyAccelerationStructure(structure);
				});
			}
			Renderer::SubmitResourceFree([pool = batch.Pool, readback = batch.Readback]()
			{
				RHIDevice::API().DestroyQueryPool(pool);
				RHIDevice::API().DestroyBuffer(readback);
			});
			m_Compactions.erase(m_Compactions.begin() + b);
		}
		return swapped;
	}

	bool RayTracingScene::BuildTLAS(Ref<RenderCommandBuffer> cb, const std::vector<InstanceInput>& instances, bool geometryRebuilt, bool forceRebuild,
		bool sameGeometryOrder, bool blasRefit, const Tuning& tuning)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		const NRIInterface& api = RHIDevice::API();
		const uint32_t count = static_cast<uint32_t>(instances.size());

		// Sized for full particle rings, so the TLAS is not recreated while they fill.
		uint32_t particleCount = 0, particleCapacity = 0;
		for (const ParticleInput& particle : m_Particles.Inputs)
		{
			particleCount += particle.Count;
			particleCapacity += particle.Capacity;
		}
		const uint32_t needed = count + particleCapacity;
		const bool particlesInvolved = particleCapacity > 0 || m_ParticleCount > 0;

		if (!m_TLAS || needed > m_TLASCapacity || geometryRebuilt)
		{
			ReleaseTLAS();
			uint32_t capacity = 16;
			while (capacity < needed)
				capacity *= 2;

			nri::AccelerationStructureDesc desc = {};
			desc.geometryOrInstanceNum = capacity;
			desc.flags = nri::AccelerationStructureBits::PREFER_FAST_TRACE | nri::AccelerationStructureBits::ALLOW_UPDATE;
			desc.type = nri::AccelerationStructureType::TOP_LEVEL;
			if (api.CreateCommittedAccelerationStructure(RHIDevice::Get(), nri::MemoryLocation::DEVICE, 0.0f, desc, m_TLAS) != nri::Result::SUCCESS)
			{
				LUX_CORE_ERROR_TAG("Renderer", "[RT] Failed to create the TLAS");
				m_TLAS = nullptr;
				return false;
			}
			if (api.CreateAccelerationStructureDescriptor(*m_TLAS, m_TLASDescriptor) != nri::Result::SUCCESS)
			{
				LUX_CORE_ERROR_TAG("Renderer", "[RT] Failed to create the TLAS descriptor");
				return false;
			}
			m_TLASCapacity = capacity;
			m_TLASBuilt = false;
			RHIBufferDesc instanceDesc;
			instanceDesc.Size = sizeof(nri::TopLevelInstance) * capacity;
			instanceDesc.IsAccelerationStructureInput = true;
			instanceDesc.RestingState = ResourceState::AccelStructBuildInput;
			instanceDesc.DebugName = "RT TLAS Instances";
			m_TLASInstanceBuffer = NRIBuffer::Create(instanceDesc);
			const uint64_t scratchSize = std::max(api.GetAccelerationStructureBuildScratchBufferSize(*m_TLAS), api.GetAccelerationStructureUpdateScratchBufferSize(*m_TLAS));
			m_TLASScratch = CreateRawBuffer(scratchSize, nri::BufferUsageBits::SCRATCH, nri::MemoryLocation::DEVICE, "RT TLAS Scratch");
		}
		if (!m_TLAS || !m_TLASInstanceBuffer || !m_TLASScratch)
			return false;

		// TLAS instances and the shader-side instance table, in the same order (instanceId = index).
		auto& gpuInstances = m_TLASGPUInstances;
		auto& topLevelInstances = m_TLASBuildInstances;
		if (topLevelInstances.size() < count)
			topLevelInstances.resize(count);
		const size_t cachedCount = gpuInstances.size();
		if (cachedCount < count)
			gpuInstances.resize(count);
		// With the same ordered keys, only a BLAS rebuild or compaction changes these fields.
		const bool reuseInstanceGeometry = sameGeometryOrder && m_TLASBuilt && count == m_InstanceCount
			&& !geometryRebuilt && !forceRebuild && !particlesInvolved;
		TLASUploadRanges<nri::TopLevelInstance> descriptorUploads(reuseInstanceGeometry ? 0 : count);
		TLASUploadRanges<GPUInstance> shaderUploads(reuseInstanceGeometry ? 0 : count);
		uint32_t emitterOrdinal = 0;
		NormalBasisCache normalBasis;
		for (uint32_t i = 0; i < count; i++)
		{
			const InstanceInput& input = instances[i];
			nri::TopLevelInstance& instance = topLevelInstances[i];
			GPUInstance& gpu = gpuInstances[i];
			if (!reuseInstanceGeometry)
			{
				// A mesh left out for memory has no BLAS: its instance is inactive.
				const auto found = m_BLASes.find(KeyOf(input));
				static const BLASRecord s_None;
				const BLASRecord& blas = found != m_BLASes.end() ? found->second : s_None;
				instance.accelerationStructureHandle = blas.DeviceAddress;
				gpu.Info.x = blas.VertexBase;
				gpu.Info.y = blas.IndexBase;
			}

			instance.instanceId = i;
			instance.shaderBindingTableRecordOffset = 0;
			const auto flags = GetInstanceFlags(input.AlphaTested);
			const uint32_t mask = GetInstanceMask(input.Glass);

			const auto worldRows = GetWorldRows(input.ObjectToWorld);
			const auto& [worldRow0, worldRow1, worldRow2] = worldRows;
			static_assert(offsetof(GPUInstance, WorldRow1) == offsetof(GPUInstance, WorldRow0) + sizeof(glm::vec4));
			static_assert(offsetof(GPUInstance, WorldRow2) == offsetof(GPUInstance, WorldRow1) + sizeof(glm::vec4));
			const auto* cachedWorldRows = reinterpret_cast<const std::byte*>(&gpu) + offsetof(GPUInstance, WorldRow0);
			const bool transformChanged = i >= cachedCount ||
				std::memcmp(worldRows.data(), cachedWorldRows, worldRows.size() * sizeof(glm::vec4)) != 0;
			// Translation does not affect the normal matrix.
			constexpr size_t basisRowBytes = 3 * sizeof(float);
			const bool basisChanged = transformChanged && (i >= cachedCount ||
				std::memcmp(&worldRow0, &gpu.WorldRow0, basisRowBytes) != 0 ||
				std::memcmp(&worldRow1, &gpu.WorldRow1, basisRowBytes) != 0 ||
				std::memcmp(&worldRow2, &gpu.WorldRow2, basisRowBytes) != 0);
			if (reuseInstanceGeometry && (transformChanged || instance.flags != flags || instance.mask != mask))
				descriptorUploads.Include(i);
			instance.flags = flags;
			instance.mask = mask;
			if (basisChanged)
			{
				const glm::mat3& inverse = normalBasis.GetInverse(input.ObjectToWorld);
				gpu.NormalRow0 = glm::vec4(inverse[0], 0.0f);
				gpu.NormalRow1 = glm::vec4(inverse[1], 0.0f);
				gpu.NormalRow2 = glm::vec4(inverse[2], 0.0f);
			}
			if (!reuseInstanceGeometry || transformChanged)
			{
				gpu.WorldRow0 = worldRow0;
				gpu.WorldRow1 = worldRow1;
				gpu.WorldRow2 = worldRow2;
				static_assert(sizeof(instance.transform[0]) == sizeof(glm::vec4));
				std::memcpy(instance.transform[0], &gpu.WorldRow0, sizeof(gpu.WorldRow0));
				std::memcpy(instance.transform[1], &gpu.WorldRow1, sizeof(gpu.WorldRow1));
				std::memcpy(instance.transform[2], &gpu.WorldRow2, sizeof(gpu.WorldRow2));
			}
			const uint32_t emitter = input.IsSampleableEmitter() ? emitterOrdinal++ : 0xffffffffu;
			const glm::vec4 albedoMetal(input.Albedo, input.Metalness);
			const glm::vec4 emissionRough(input.Emission, input.Roughness);
			if (reuseInstanceGeometry && (transformChanged || gpu.Info.z != input.MaterialID || gpu.Info.w != emitter
				|| std::memcmp(&gpu.AlbedoMetal, &albedoMetal, sizeof(albedoMetal)) != 0
				|| std::memcmp(&gpu.EmissionRough, &emissionRough, sizeof(emissionRough)) != 0))
				shaderUploads.Include(i);
			gpu.Info.z = input.MaterialID;
			gpu.Info.w = emitter;
			gpu.AlbedoMetal = albedoMetal;
			gpu.EmissionRough = emissionRough;
		}
		if (!reuseInstanceGeometry)
			EnsureCapacity(m_InstanceBuffer, std::max(needed, 1u) * static_cast<uint32_t>(sizeof(GPUInstance)));
		const bool descriptorsChanged = !descriptorUploads.Empty();
		if (!descriptorUploads.Upload(*cb, m_TLASInstanceBuffer, topLevelInstances) ||
			!shaderUploads.Upload(*cb, m_InstanceBuffer->GetBuffer(), gpuInstances))
		{
			LUX_CORE_ERROR_TAG("Renderer", "[RT] Failed to upload TLAS instances");
			return false;
		}
		if (!descriptorsChanged && !blasRefit && !particlesInvolved && m_TLASBuilt)
			return true;
		if (particleCount > 0 && !WriteParticleInstances(cb, count))
			return false;

		cb->RT_RequireBufferState(m_TLASInstanceBuffer.GetTracked(), ResourceState::AccelStructBuildInput);

		// A refit keeps the tree and only moves its bounds: valid while the instance count and every BLAS stay the same.
		// Dead particles are inactive instances, which a refit may not revive: with particles the TLAS is always rebuilt.
		const bool update = tuning.UpdateTLAS && m_TLASBuilt && !geometryRebuilt && !forceRebuild && count == m_InstanceCount && !particlesInvolved;

		nri::BuildTopLevelAccelerationStructureDesc build = {};
		build.dst = m_TLAS;
		build.src = update ? m_TLAS : nullptr;
		build.instanceNum = count + particleCount;
		build.instanceBuffer = m_TLASInstanceBuffer.Get();
		build.instanceOffset = 0;
		build.scratchBuffer = m_TLASScratch;
		build.scratchOffset = 0;

		if (nri::CommandBuffer* commands = cb->RT_BeginNRITransfer())
		{
			Renderer::RT_BeginGPUPerfMarker(cb, update ? "RTTLASRefit" : "RTTLASBuild");
			RecordASBuildDependencies(api, commands, m_TLASScratch);
			api.CmdBuildTopLevelAccelerationStructures(*commands, &build, 1);
			nri::GlobalBarrierDesc global = {};
			global.before = { nri::AccessBits::ACCELERATION_STRUCTURE_WRITE, nri::StageBits::ACCELERATION_STRUCTURE };
			auto traceStages = nri::StageBits::COMPUTE_SHADER | nri::StageBits::FRAGMENT_SHADER;
			if (RHIDevice::SupportsShaderExecutionReordering())
				traceStages |= nri::StageBits::RAY_TRACING_SHADERS;
			global.after = { nri::AccessBits::ACCELERATION_STRUCTURE_READ, traceStages };
			nri::BarrierDesc barrier = {};
			barrier.globals = &global;
			barrier.globalNum = 1;
			api.CmdBarrier(*commands, barrier);
			Renderer::RT_EndGPUPerfMarker(cb);
			cb->RT_EndNRISegment();
		}
		else
		{
			LUX_CORE_ERROR_TAG("Renderer", "[RT] Failed to record the TLAS build");
			return false;
		}
		if (update)
		{
			if (m_TLASUpdates++ == 0)
				LUX_CORE_INFO_TAG("Renderer", "[RT] the TLAS is refit in place for transform-only changes");
		}
		else
			m_TLASRebuilds++;
		m_TLASBuilt = true;
		m_InstanceCount = count;
		m_ParticleCount = particleCount;
		return true;
	}

	bool RayTracingScene::WriteParticleInstances(Ref<RenderCommandBuffer> cb, uint32_t firstInstance)
	{
		std::vector<ParticleGeometry> geometry;
		geometry.reserve(m_Particles.Inputs.size());
		uint32_t count = 0, capacity = 0;
		for (const ParticleInput& particle : m_Particles.Inputs)
		{
			// A mesh left out for memory has no BLAS: its particles are inactive instances.
			const auto found = m_BLASes.find(KeyOf(particle.Geometry));
			static const BLASRecord s_None;
			const BLASRecord& blas = found != m_BLASes.end() ? found->second : s_None;
			nri::TopLevelInstance instance = {};
			instance.mask = GetInstanceMask(false);
			instance.flags = GetInstanceFlags(particle.Geometry.AlphaTested);
			static_assert(sizeof(instance) == 64);
			uint32_t words[16];
			std::memcpy(words, &instance, sizeof(instance));
			geometry.push_back({ blas.DeviceAddress, blas.VertexBase, blas.IndexBase, words[12], words[13] });
			count += particle.Count;
			capacity += particle.Capacity;
		}
		constexpr uint32_t rowBytes = sizeof(nri::TopLevelInstance);
		if (!m_ParticleTLASRows)
		{
			StorageBufferSpecification spec;
			spec.DebugName = "RT Particle TLAS Rows";
			m_ParticleTLASRows = StorageBuffer::Create(capacity * rowBytes, spec);
		}
		else
			EnsureCapacity(m_ParticleTLASRows, capacity * rowBytes);
		m_Particles.Write(geometry, firstInstance, m_InstanceBuffer, m_ParticleTLASRows);
		cb->RT_CopyBuffer(m_TLASInstanceBuffer, static_cast<uint64_t>(firstInstance) * rowBytes, m_ParticleTLASRows->GetBuffer(), static_cast<uint64_t>(count) * rowBytes);
		return true;
	}

}

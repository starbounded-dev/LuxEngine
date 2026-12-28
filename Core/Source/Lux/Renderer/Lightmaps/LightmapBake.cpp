// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

// Baked lightmaps (docs/GI_PLAN.md, GI3): the editor-only baker and the renderer's use of the result.
//
// Bake: each drawn (entity, submesh) gets a rectangle in one scene atlas, sized from its world surface area;
// the CPU rasterises the mesh's lightmap UVs (UV1, which is UV0 for meshes without a second UV set) into the
// rectangle to find a world position and normal per texel, and PathTraceBake.glsl then adds one cosine-
// weighted indirect path per texel per frame. After the target samples the atlas is read back, dilated
// into the gutters, saved as a sidecar (LightmapData) and put to use. Needs ray queries and the shader compiler.
//
// Use: GBuffer_Static.glsl adds albedo * (1 - metalness) * the lightmap to the emissive target. The renderer
// keeps two storage buffers (rects per GPU-scene instance, the atlas) bound to the G-buffer pass; empty rects
// mean "no lightmap" and the pass is bit-identical to before.

#include "lpch.h"
#include "Lux/Renderer/SceneRenderer.h"

#include "Lux/Core/Application.h"
#include "Lux/Renderer/ComputePass.h"
#include "Lux/Renderer/Lightmaps/Lightmap.h"
#include "Lux/Renderer/Lightmaps/LightmapUnwrap.h"
#include "Lux/Renderer/PipelineCompute.h"
#include "Lux/Renderer/RHI/CommandBufferPool.h"
#include "Lux/Renderer/RHI/NRIBarrierEmitter.h"
#include "Lux/Renderer/RHI/RHIDevice.h"
#include "Lux/Renderer/RHI/RHIQueueTimeline.h"
#include "Lux/Renderer/RayTracing/PathTraceLights.h"
#include "Lux/Renderer/RayTracing/ShaderWarmup.h"
#include "Lux/Renderer/RenderPass.h"
#include "Lux/Renderer/RenderScene.h"
#include "Lux/Renderer/Renderer.h"
#include "Lux/Renderer/Shader.h"
#include "Lux/Scene/Scene.h"

#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstring>
#include <iterator>
#include <limits>

namespace Lux {

	namespace {

		struct BakeTexel
		{
			glm::vec4 Position;
			glm::vec4 Normal; // w = 1 where geometry covers the texel
		};

		struct BakePush
		{
			glm::uvec4 SizeFrameBounces;
			glm::uvec4 Counts;
			glm::vec4 SkyRadiance;
			glm::vec4 GroundRadiance;
			glm::vec4 Medium;       // fog: density, anisotropy, radius (PathTraceCommon.glslh)
			glm::vec4 MediumAlbedo;
			glm::vec4 MediumCenter;
		};

		struct BakeInstance
		{
			uint64_t EntityID = 0;
			uint32_t Submesh = 0;
			Ref<MeshSource> Source;
			glm::mat4 ObjectToWorld{ 1.0f };
			uint32_t Side = 0; // rectangle side in texels
			uint32_t X = 0, Y = 0;
		};

		uint64_t RT_SubmitBakeReadback(const NRIBuffer& accumulation, const NRIBuffer& readback)
		{
			CommandBufferPool pool(GPUQueue::Graphics, 0, "Lightmap Bake Readback");
			nri::CommandBuffer* commands = pool.Begin();
			if (!commands)
				return 0;

			NRIBarrierEmitter emitter;
			emitter.SetCommandBuffer(commands);
			ResourceStateTracker tracker;
			tracker.Begin(&emitter);
			tracker.Require(accumulation.GetTracked(), ResourceState::CopySource);
			tracker.Commit();

			const NRIInterface& api = RHIDevice::API();
			api.CmdCopyBuffer(*commands, *readback.Get(), 0, *accumulation.Get(), 0, readback.GetSize());
			const nri::GlobalBarrierDesc toHost = {
				{ nri::AccessBits::COPY_DESTINATION, nri::StageBits::COPY },
				{ nri::AccessBits::HOST_READ, nri::StageBits::HOST }
			};
			nri::BarrierDesc barrier = {};
			barrier.globals = &toHost;
			barrier.globalNum = 1;
			api.CmdBarrier(*commands, barrier);
			tracker.End();
			if (!pool.End(*commands))
				return 0;

			RHIQueueTimeline::Submission submission;
			submission.CommandBuffers = { &commands, 1 };
			submission.TakesAddedWaits = false;
			const uint64_t value = RHIQueueTimeline::Submit(GPUQueue::Graphics, submission);
			if (value)
				pool.MarkSubmitted(*commands, value);
			return value;
		}

		uint16_t PackLightmapHalf(float value)
		{
			constexpr uint32_t minNormal = std::bit_cast<uint32_t>(0x1p-14f);
			constexpr uint32_t minRoundedSubnormal = std::bit_cast<uint32_t>(0x1p-25f);
			constexpr uint32_t overflowThreshold = std::bit_cast<uint32_t>(65520.0f);
			constexpr uint32_t exponentBiasDifference = (127u - 15u) << 23;
			constexpr uint32_t roundingBit = 1u << 12;
			const uint32_t bits = std::bit_cast<uint32_t>(value);
			const uint32_t magnitude = bits & 0x7fffffffu;
			const uint32_t sign = (bits >> 16) & 0x8000u;
			// Match GLM's round-to-nearest with midpoint rounding away from zero.
			if (magnitude < minNormal)
			{
				if (magnitude < minRoundedSubnormal)
					return static_cast<uint16_t>(sign);
				const uint32_t mantissa = (magnitude & 0x007fffffu) | 0x00800000u;
				const uint32_t shift = (minNormal >> 23) + 13 - (magnitude >> 23);
				return static_cast<uint16_t>(sign | ((mantissa + (1u << (shift - 1))) >> shift));
			}
			if (magnitude >= overflowThreshold)
				return glm::packHalf1x16(value);
			return static_cast<uint16_t>(sign | ((magnitude - exponentBiasDifference + roundingBit) >> 13));
		}

		// Edge-aware a-trous filter over the baked atlas (covered texels only): four 5x5 iterations, taps 1, 2, 4 and 8 texels apart, weighted by
		// the texel's world normal and position (so it never blurs across geometry or UV seams) and by luminance relative to its own level
		// (so shadow edges survive). Run on the CPU once, after the bake is read back.
		void DilateLightmapGutters(std::vector<glm::vec3>& radiance, std::vector<glm::vec3>& direction, std::vector<uint8_t>& covered, uint32_t size)
		{
			const int dimension = static_cast<int>(size);
			// Each new gutter stores its pass bit. Read only original coverage and earlier passes.
			constexpr int passCount = 3;
			for (int pass = 1; pass <= passCount; pass++)
			{
				const uint8_t writtenBit = static_cast<uint8_t>(1u << pass);
				const uint8_t readMask = static_cast<uint8_t>(writtenBit - 1);
				bool filled = false;
				for (int y = 0; y < dimension; y++)
				{
					const int firstY = std::max(0, y - 1);
					const int lastY = std::min(dimension - 1, y + 1);
					for (int x = 0; x < dimension; x++)
					{
						const size_t index = static_cast<size_t>(y) * size + x;
						if (covered[index])
							continue;

						const int firstX = std::max(0, x - 1);
						const int lastX = std::min(dimension - 1, x + 1);
						glm::vec3 sum(0.0f), directionSum(0.0f);
						int count = 0;
						for (int ny = firstY; ny <= lastY; ny++)
						{
							const size_t row = static_cast<size_t>(ny) * size;
							for (int nx = firstX; nx <= lastX; nx++)
							{
								const size_t neighbour = row + nx;
								const uint8_t coverage = covered[neighbour];
								if ((coverage & readMask) != 0)
								{
									sum += radiance[neighbour];
									directionSum += direction[neighbour];
									count++;
								}
							}
						}
						if (count > 0)
						{
							radiance[index] = sum / static_cast<float>(count);
							direction[index] = directionSum / static_cast<float>(count);
							covered[index] = writtenBit;
							filled = true;
						}
					}
				}
				if (!filled)
					break;
			}
		}

		void DenoiseLightmap(std::vector<glm::vec3>& radiance, std::vector<glm::vec3>& direction, const std::vector<uint8_t>& covered, const BakeTexel* texels, uint32_t size)
		{
			const auto luminance = [](const glm::vec3& c) { return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b; };
			const float kernel[5] = { 1.0f / 16.0f, 4.0f / 16.0f, 6.0f / 16.0f, 4.0f / 16.0f, 1.0f / 16.0f };
			std::vector<glm::vec3> next(radiance.size()), nextDirection(direction);
			std::vector<float> luminances(radiance.size());
			struct TapRange
			{
				int First;
				int Last;
			};
			const int dimension = static_cast<int>(size);
			struct CoveredRow
			{
				int Y;
				int FirstX;
				int EndX;
			};
			std::vector<CoveredRow> coveredRows;
			coveredRows.reserve(size);
			const auto isCovered = [](uint8_t value) { return value != 0; };
			for (int y = 0; y < dimension; y++)
			{
				const auto begin = covered.cbegin() + static_cast<size_t>(y) * size;
				const auto end = begin + size;
				const auto first = std::find_if(begin, end, isCovered);
				if (first == end)
					continue;
				const auto last = std::find_if(std::make_reverse_iterator(end), std::make_reverse_iterator(first), isCovered);
				coveredRows.push_back({ y, static_cast<int>(first - begin), static_cast<int>(last.base() - begin) });
			}
			std::vector<TapRange> tapRanges(size);
			constexpr std::array steps = { 1, 2, 4, 8 };
			// Skipped texels stay in the original buffer, which is returned after an even number of swaps.
			static_assert(steps.size() % 2 == 0);
			for (const int step : steps)
			{
				// The two axes share the same bounds in a square atlas.
				for (int coordinate = 0; coordinate < dimension; coordinate++)
					tapRanges[coordinate] = { -std::min(2, coordinate / step), std::min(2, (dimension - 1 - coordinate) / step) };

				// Each covered texel contributes to several taps at this scale.
				for (const CoveredRow& row : coveredRows)
				{
					const size_t rowOffset = static_cast<size_t>(row.Y) * size;
					for (size_t i = rowOffset + row.FirstX, end = rowOffset + row.EndX; i < end; i++)
						if (covered[i])
							luminances[i] = luminance(radiance[i]);
				}

				for (const CoveredRow& row : coveredRows)
				{
					const int y = row.Y;
					for (int x = row.FirstX; x < row.EndX; x++)
					{
						const size_t index = static_cast<size_t>(y) * size + x;
						if (!covered[index])
						{
							next[index] = radiance[index];
							nextDirection[index] = direction[index];
							continue;
						}
						const glm::vec3 p0 = glm::vec3(texels[index].Position);
						const glm::vec3 n0 = glm::vec3(texels[index].Normal);
						const float l0 = luminances[index];
						glm::vec3 sum(0.0f), directionSum(0.0f);
						float weightSum = 0.0f;
						for (int dy = tapRanges[y].First; dy <= tapRanges[y].Last; dy++)
						{
							const size_t tapRowOffset = static_cast<size_t>(y + dy * step) * size;
							for (int dx = tapRanges[x].First; dx <= tapRanges[x].Last; dx++)
							{
								const size_t other = tapRowOffset + (x + dx * step);
								if (!covered[other])
									continue;
								const float normalDot = std::max(glm::dot(n0, glm::vec3(texels[other].Normal)), 0.0f);
								// Coplanar and opposing normals have exact endpoint weights.
								const float wN = normalDot == 0.0f ? 0.0f :
									(normalDot == 1.0f ? 1.0f : std::pow(normalDot, 32.0f));
								const float wP = std::exp(-glm::distance(p0, glm::vec3(texels[other].Position)) / 0.15f);
								const float l1 = luminances[other];
								const float wL = std::exp(-std::abs(l0 - l1) / (0.5f * std::max(l0, l1) + 0.02f));
								const float w = kernel[dx + 2] * kernel[dy + 2] * wN * wP * wL;
								sum += radiance[other] * w;
								directionSum += direction[other] * w;
								weightSum += w;
							}
						}
						next[index] = weightSum > 1e-6f ? sum / weightSum : radiance[index];
						nextDirection[index] = weightSum > 1e-6f ? directionSum / weightSum : direction[index];
					}
				}
				radiance.swap(next);
				direction.swap(nextDirection);
			}
		}

		glm::vec2 LightmapUV(const MeshSource& source, uint32_t vertexIndex)
		{
			const auto& attributes = source.GetVertexAttributes();
			glm::vec2 uv;
			if (vertexIndex < attributes.size())
				uv = glm::unpackHalf2x16(attributes[vertexIndex].UV1);
			else
				uv = source.GetVertices()[vertexIndex].Texcoord;
			return { uv.x, 1.0f - uv.y }; // GBuffer_Static.glsl flips v
		}

		// Triangle k of a submesh as vertex indices into the mesh source.
		bool SubmeshTriangle(const MeshSource& source, const Submesh& submesh, uint32_t triangle, uint32_t out[3])
		{
			const auto& indices = source.GetIndices();
			const size_t vertexCount = source.GetVertices().size();
			const uint32_t scalar = submesh.BaseIndex + triangle * 3;
			const uint32_t firstTriangle = scalar / 3;
			// A packed Index holds all three corners. Keep the scalar path for split or wrapped ranges.
			if (scalar - firstTriangle * 3 == 0 && scalar != std::numeric_limits<uint32_t>::max())
			{
				if (firstTriangle >= indices.size())
					return false;

				const Index& index = indices[firstTriangle];
				const uint32_t v0 = submesh.BaseVertex + index.V1;
				const uint32_t v1 = submesh.BaseVertex + index.V2;
				const uint32_t v2 = submesh.BaseVertex + index.V3;
				if (v0 >= vertexCount || v1 >= vertexCount || v2 >= vertexCount)
					return false;

				out[0] = v0;
				out[1] = v1;
				out[2] = v2;
				return true;
			}

			for (uint32_t corner = 0; corner < 3; corner++)
			{
				const uint32_t s = scalar + corner;
				const uint32_t t = s / 3;
				if (t >= indices.size())
					return false;
				const Index& index = indices[t];
				const uint32_t local = (s % 3) == 0 ? index.V1 : ((s % 3) == 1 ? index.V2 : index.V3);
				const uint32_t vertex = submesh.BaseVertex + local;
				if (vertex >= vertexCount)
					return false;
				out[corner] = vertex;
			}
			return true;
		}

	}

	// Everything one bake needs, shared between the thread that records the pass and the render thread.
	struct SceneRenderer::LightmapBakeState
	{
		struct ReadbackCopy : RefCounted
		{
			NRIBuffer Buffer;
			uint64_t TimelineValue = 0;
			std::atomic<bool> Submitted{ false };
		};

		enum class Stage { Prepare, Run, Readback, Done, Failed };
		Stage CurrentStage = Stage::Prepare;
		uint32_t TargetSamples = 128;
		float TexelsPerMetre = 16.0f;
		uint32_t AtlasSize = 1024;
		std::atomic<uint32_t> Frame{ 0 };
		WeakRef<Scene> SourceScene;
		Ref<ReadbackCopy> Readback;
		std::vector<BakeTexel> Texels;
		std::vector<BakeInstance> Instances;
		std::string Status = "starting";
		std::vector<LightmapData::Entry> Entries;
	};

	bool SceneRenderer::StartLightmapBake(uint32_t samples, float texelsPerMetre)
	{
		if (m_LightmapBake && m_LightmapBake->CurrentStage != LightmapBakeState::Stage::Done && m_LightmapBake->CurrentStage != LightmapBakeState::Stage::Failed)
			return false;
		if (!m_Scene || !RHIDevice::SupportsRayQuery() || !ShaderCompiler::IsAvailable())
			return false;
		m_LightmapBake = std::make_shared<LightmapBakeState>();
		m_LightmapBake->SourceScene = WeakRef<Scene>(m_Scene);
		m_LightmapBake->TargetSamples = std::max(1u, samples);
		m_LightmapBake->TexelsPerMetre = std::max(1.0f, texelsPerMetre);
		return true;
	}

	bool SceneRenderer::IsLightmapBaking() const
	{
		return m_LightmapBake && m_LightmapBake->CurrentStage != LightmapBakeState::Stage::Done && m_LightmapBake->CurrentStage != LightmapBakeState::Stage::Failed;
	}

	float SceneRenderer::GetLightmapBakeProgress() const
	{
		if (!m_LightmapBake)
			return 0.0f;
		if (m_LightmapBake->CurrentStage == LightmapBakeState::Stage::Done)
			return 1.0f;
		return std::min(1.0f, static_cast<float>(m_LightmapBake->Frame.load()) / m_LightmapBake->TargetSamples);
	}

	std::string SceneRenderer::GetLightmapBakeStatus() const
	{
		return m_LightmapBake ? m_LightmapBake->Status : std::string();
	}

	void SceneRenderer::ClearLightmap()
	{
		if (!m_Lightmap)
			return;
		m_Lightmap = nullptr;
		m_LightmapRectLookup.clear();
		std::vector<LightmapRectItem>().swap(m_LightmapRectItems);
		constexpr std::array<uint32_t, 64> empty{};
		m_LightmapAtlas = StorageBuffer::Create(sizeof(empty), m_LightmapAtlas->GetSpecification(), empty.data());
		// A new buffer each time: every G-buffer pass must be pointed at it, the mesh shader one too.
		for (Ref<RenderPass> pass : { m_GeometryPass, m_GeometryMeshletPass })
		{
			if (pass && pass->IsInputValid("LightmapAtlas"))
				pass->SetInput("LightmapAtlas", m_LightmapAtlas);
		}
	}

	void SceneRenderer::RefreshLightmap()
	{
		if (!m_Scene)
		{
			ClearLightmap();
			return;
		}
		const std::filesystem::path path = LightmapData::PathForScene(m_Scene->GetName());
		Ref<LightmapData> loaded = path.empty() ? nullptr : LightmapData::Load(path);
		if (!loaded)
		{
			ClearLightmap();
			return;
		}
		SetLightmap(loaded);
	}

	void SceneRenderer::SetLightmap(Ref<LightmapData> lightmap)
	{
		if (!lightmap)
		{
			ClearLightmap();
			return;
		}
		decltype(m_LightmapRectLookup) lookup;
		lookup.reserve(lightmap->Entries.size());
		for (const LightmapData::Entry& entry : lightmap->Entries)
			lookup.try_emplace({ entry.EntityID, entry.Submesh }, entry.Rect);
		m_LightmapRectLookup = std::move(lookup);
		m_Lightmap = lightmap;
		if (m_LightmapRectState == LightmapRectState::Uploaded)
			m_LightmapRectState = LightmapRectState::NeedsUpload;

		// The upload batch works before the first frame and keeps an in-flight frame's atlas alive.
		if constexpr (std::endian::native == std::endian::little)
		{
			// Each shader uvec2 reads the four RGBA16F channels in their existing byte order.
			const uint32_t bytes = static_cast<uint32_t>(lightmap->Texels.size() * sizeof(uint16_t));
			m_LightmapAtlas = StorageBuffer::Create(bytes, m_LightmapAtlas->GetSpecification(), lightmap->Texels.data());
		}
		else
		{
			const std::vector<uint32_t> packed = lightmap->PackedForGPU();
			const uint32_t bytes = static_cast<uint32_t>(packed.size() * sizeof(uint32_t));
			m_LightmapAtlas = StorageBuffer::Create(bytes, m_LightmapAtlas->GetSpecification(), packed.data());
		}
		// A new buffer each time: every G-buffer pass must be pointed at it, the mesh shader one too.
		for (Ref<RenderPass> pass : { m_GeometryPass, m_GeometryMeshletPass })
		{
			if (pass && pass->IsInputValid("LightmapAtlas"))
				pass->SetInput("LightmapAtlas", m_LightmapAtlas);
		}
		LUX_CORE_INFO_TAG("Core", "[Lightmap] using {}x{} atlas with {} lit submeshes", lightmap->Width, lightmap->Height, lightmap->Entries.size());
	}

	// Writes the per-instance rectangles when they changed (instance IDs move as entities come and go).
	void SceneRenderer::UpdateLightmapRects()
	{
		if (!m_Lightmap || !m_Options.EnableLightmaps)
		{
			// Off: leave the rects zero so the G-buffer pass adds nothing.
			if (m_LightmapRectState != LightmapRectState::Empty)
			{
				const std::vector<uint8_t> zeros(m_LightmapRectActiveBytes, 0);
				m_LightmapRects->SetData(m_CommandBuffer, zeros.data(), m_LightmapRectActiveBytes);
				m_LightmapRectActiveBytes = 0;
				m_LightmapRectState = LightmapRectState::Empty;
			}
			return;
		}
		if (!m_SubmittedRenderScene)
			return;

		auto& items = m_LightmapRectItems;
		size_t itemIndex = 0;
		size_t firstDirtyRow = m_LightmapRectState == LightmapRectState::Uploaded ? std::numeric_limits<size_t>::max() : 0;
		size_t endDirtyRow = m_LightmapRectState == LightmapRectState::Uploaded ? 0 : 1;
		const auto markDirty = [&](uint32_t instanceID)
		{
			const size_t row = static_cast<size_t>(instanceID) + 1;
			firstDirtyRow = std::min(firstDirtyRow, row);
			endDirtyRow = std::max(endDirtyRow, row + 1);
		};
		uint32_t maxID = 0;
		for (const StaticMeshRenderProxy* proxy : m_SubmittedRenderScene->GetStaticMeshProxies())
		{
			if (!proxy)
				continue;
			for (const GPUSceneInstanceRef& ref : proxy->SubmeshInstances)
			{
				if (ref.InstanceID == InvalidGPUSceneInstanceID)
					continue;
				const auto entry = m_LightmapRectLookup.find({ static_cast<uint64_t>(proxy->EntityID), ref.Data.Metadata.y });
				if (entry == m_LightmapRectLookup.end())
					continue;
				if (itemIndex == items.size())
				{
					items.push_back({ ref.InstanceID, entry->second });
					markDirty(ref.InstanceID);
				}
				else if (auto& item = items[itemIndex]; item.InstanceID != ref.InstanceID
					|| std::memcmp(&item.Rect, &entry->second, sizeof(glm::vec4)) != 0)
				{
					if (item.InstanceID != ref.InstanceID)
						markDirty(item.InstanceID);
					markDirty(ref.InstanceID);
					item = { ref.InstanceID, entry->second };
				}
				itemIndex++;
				maxID = std::max(maxID, ref.InstanceID);
			}
		}

		if (itemIndex < items.size())
		{
			for (size_t i = itemIndex; i < items.size(); i++)
				markDirty(items[i].InstanceID);
			items.resize(itemIndex);
		}
		if (firstDirtyRow >= endDirtyRow)
			return;

		const size_t activeRows = static_cast<size_t>(maxID) + 2;
		const uint32_t activeBytes = static_cast<uint32_t>(activeRows * sizeof(glm::vec4));
		const bool resize = m_LightmapRects->GetSize() < activeBytes;
		if (resize)
			m_LightmapRects->Resize(activeBytes);
		if (resize || m_LightmapRectState == LightmapRectState::Empty)
		{
			firstDirtyRow = 0;
			endDirtyRow = activeRows;
		}

		// Rebuild the changed range in instance order and zero any retired rows within it.
		std::vector<glm::vec4> rects(endDirtyRow - firstDirtyRow, glm::vec4(0.0f));
		if (firstDirtyRow == 0)
			rects[0] = glm::vec4(static_cast<float>(m_Lightmap->Width), static_cast<float>(m_Lightmap->Height), 0.0f, 0.0f);
		for (const LightmapRectItem& item : items)
		{
			const size_t row = static_cast<size_t>(item.InstanceID) + 1;
			if (row >= firstDirtyRow && row < endDirtyRow)
				rects[row - firstDirtyRow] = item.Rect;
		}
		const uint32_t uploadBytes = static_cast<uint32_t>(rects.size() * sizeof(glm::vec4));
		const uint32_t uploadOffset = static_cast<uint32_t>(firstDirtyRow * sizeof(glm::vec4));
		m_LightmapRects->SetData(m_CommandBuffer, rects.data(), uploadBytes, uploadOffset);
		m_LightmapRectActiveBytes = activeBytes;
		m_LightmapRectState = LightmapRectState::Uploaded;
	}

	void SceneRenderer::LightmapBakePass()
	{
		ScopedCPUProfile cpuProfile(*this, "LightmapBakePass");
		ApplyRTTuning();
		if (!m_LightmapBake)
			return;
		LightmapBakeState& bake = *m_LightmapBake;
		using Stage = LightmapBakeState::Stage;
		if (bake.CurrentStage == Stage::Done || bake.CurrentStage == Stage::Failed)
			return;

		auto releaseBakeResources = [&]()
		{
			m_LightmapBakePass = nullptr;
			m_LightmapBakeTexels = nullptr;
			m_LightmapBakeAccum = nullptr;
			bake.Readback = nullptr;
			std::vector<BakeTexel>().swap(bake.Texels);
			bake.Instances.clear();
			bake.Entries.clear();
		};
		auto fail = [&](const char* message)
		{
			releaseBakeResources();
			bake.CurrentStage = Stage::Failed;
			bake.Status = message;
			LUX_CORE_ERROR_TAG("Core", "[Lightmap] bake failed: {}", message);
		};

		if (bake.SourceScene.Lock() != m_Scene)
			return fail("the active scene changed during the bake");
		if (!m_SubmittedRenderScene)
			return; // nothing drawn yet: try next frame

		// ---- Prepare: rectangles, texels and the GPU resources ------------------------------------------------
		if (bake.CurrentStage == Stage::Prepare)
		{
			bake.Status = "preparing";
			// The bake pipeline takes tens of seconds to compile cold: wait for a worker to do it, before any other work.
			auto library = Renderer::GetShaderLibrary();
			if (!library->GetShaders().contains("PathTraceBake"))
				library->Load("Resources/Shaders/PathTracing/PathTraceBake.glsl");
			if (!library->GetShaders().contains("PathTraceBake"))
				return fail("PathTraceBake.glsl did not compile");
			if (!RayTracingShadersReady({ "PathTraceBake" }))
			{
				bake.Status = "compiling shaders";
				return;
			}
			for (const StaticMeshRenderProxy* proxy : m_SubmittedRenderScene->GetStaticMeshProxies())
			{
				if (!proxy || !proxy->Visible || !proxy->MeshSource || !proxy->StaticMesh || proxy->IsSkinned())
					continue;
				const auto& submeshes = proxy->MeshSource->GetSubmeshes();
				for (uint32_t submeshIndex : proxy->StaticMesh->GetSubmeshes())
				{
					if (submeshIndex >= submeshes.size() || submeshes[submeshIndex].IndexCount < 3)
						continue;
					BakeInstance instance;
					instance.EntityID = static_cast<uint64_t>(proxy->EntityID);
					instance.Submesh = submeshIndex;
					instance.Source = proxy->MeshSource;
					instance.ObjectToWorld = proxy->WorldTransform * submeshes[submeshIndex].Transform;
					bake.Instances.push_back(std::move(instance));
				}
			}
			if (bake.Instances.empty())
				return fail("the scene has no static meshes");

			// Rectangle sizes from world area / UV coverage so texel density is uniform across the scene.
			for (BakeInstance& instance : bake.Instances)
			{
				const Submesh& submesh = instance.Source->GetSubmeshes()[instance.Submesh];
				double worldArea = 0.0, uvArea = 0.0;
				for (uint32_t t = 0; t < submesh.IndexCount / 3; t++)
				{
					uint32_t v[3];
					if (!SubmeshTriangle(*instance.Source, submesh, t, v))
						continue;
					glm::vec3 p[3];
					glm::vec2 uv[3];
					for (int i = 0; i < 3; i++)
					{
						p[i] = glm::vec3(instance.ObjectToWorld * glm::vec4(instance.Source->GetVertices()[v[i]].Position, 1.0f));
						uv[i] = LightmapUV(*instance.Source, v[i]);
					}
					worldArea += 0.5 * glm::length(glm::cross(p[1] - p[0], p[2] - p[0]));
					uvArea += 0.5 * std::abs((uv[1].x - uv[0].x) * (uv[2].y - uv[0].y) - (uv[2].x - uv[0].x) * (uv[1].y - uv[0].y));
				}
				const double coverage = std::max(uvArea, 0.02);
				const double side = std::sqrt(worldArea * bake.TexelsPerMetre * bake.TexelsPerMetre / coverage);
				instance.Side = static_cast<uint32_t>(std::clamp(std::ceil(side), 16.0, 512.0));
			}

			// Shelf packing (largest first) with a 2-texel gutter, doubling the atlas until everything fits.
			std::vector<size_t> order(bake.Instances.size());
			for (size_t i = 0; i < order.size(); i++)
				order[i] = i;
			std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return bake.Instances[a].Side > bake.Instances[b].Side; });
			bool packed = false;
			for (uint32_t size = 1024; size <= 4096 && !packed; size *= 2)
			{
				uint32_t x = 0, y = 0, shelf = 0;
				packed = true;
				for (size_t index : order)
				{
					BakeInstance& instance = bake.Instances[index];
					const uint32_t footprint = instance.Side + 2;
					if (x + footprint > size)
					{
						x = 0;
						y += shelf;
						shelf = 0;
					}
					if (y + footprint > size || footprint > size)
					{
						packed = false;
						break;
					}
					instance.X = x + 1;
					instance.Y = y + 1;
					x += footprint;
					shelf = std::max(shelf, footprint);
				}
				if (packed)
					bake.AtlasSize = size;
			}
			if (!packed)
				return fail("the lightmap atlas does not fit in 4096x4096; lower the texel density");

			const uint32_t size = bake.AtlasSize;
			std::vector<BakeTexel> texels(static_cast<size_t>(size) * size, BakeTexel{ glm::vec4(0.0f), glm::vec4(0.0f) });
			for (const BakeInstance& instance : bake.Instances)
			{
				const Submesh& submesh = instance.Source->GetSubmeshes()[instance.Submesh];
				const glm::mat3 normalMatrix = glm::transpose(glm::inverse(glm::mat3(instance.ObjectToWorld)));
				uint32_t coveredTexels = 0, overlappedTexels = 0;
				for (uint32_t t = 0; t < submesh.IndexCount / 3; t++)
				{
					uint32_t v[3];
					if (!SubmeshTriangle(*instance.Source, submesh, t, v))
						continue;
					glm::vec2 uv[3];
					glm::vec3 position[3], normal[3];
					for (int i = 0; i < 3; i++)
					{
						const Vertex& vertex = instance.Source->GetVertices()[v[i]];
						uv[i] = LightmapUV(*instance.Source, v[i]) * static_cast<float>(instance.Side);
						position[i] = glm::vec3(instance.ObjectToWorld * glm::vec4(vertex.Position, 1.0f));
						normal[i] = normalMatrix * vertex.Normal;
					}
					const float edge0X = uv[1].y - uv[2].y;
					const float edge0Y = uv[2].x - uv[1].x;
					const float edge1X = uv[2].y - uv[0].y;
					const float edge1Y = uv[0].x - uv[2].x;
					const float denominator = edge0X * (uv[0].x - uv[2].x) + edge0Y * (uv[0].y - uv[2].y);
					if (std::abs(denominator) < 1e-9f)
						continue;
					const glm::vec2 minUV = glm::min(uv[0], glm::min(uv[1], uv[2]));
					const glm::vec2 maxUV = glm::max(uv[0], glm::max(uv[1], uv[2]));
					const int x0 = std::max(0, static_cast<int>(std::floor(minUV.x)) - 1), x1 = std::min(static_cast<int>(instance.Side) - 1, static_cast<int>(std::ceil(maxUV.x)) + 1);
					const int y0 = std::max(0, static_cast<int>(std::floor(minUV.y)) - 1), y1 = std::min(static_cast<int>(instance.Side) - 1, static_cast<int>(std::ceil(maxUV.y)) + 1);
					constexpr float k_Epsilon = -1e-3f;
					// A decreasing weight cannot re-enter the triangle later in this row.
					const bool w0Decreases = (edge0X < 0.0f && denominator > 0.0f) || (edge0X > 0.0f && denominator < 0.0f);
					for (int y = y0; y <= y1; y++)
					{
						const float dy = (static_cast<float>(y) + 0.5f) - uv[2].y;
						const float row0 = edge0Y * dy;
						const float row1 = edge1Y * dy;
						const size_t rowOffset = static_cast<size_t>(instance.Y + y) * size + instance.X;
						for (int x = x0; x <= x1; x++)
						{
							const float dx = (static_cast<float>(x) + 0.5f) - uv[2].x;
							const float w0 = (edge0X * dx + row0) / denominator;
							if (w0 < k_Epsilon)
							{
								if (w0Decreases)
									break;
								continue;
							}
							const float w1 = (edge1X * dx + row1) / denominator;
							const float w2 = 1.0f - w0 - w1;
							if (w1 < k_Epsilon || w2 < k_Epsilon)
								continue;
							BakeTexel& texel = texels[rowOffset + x];
							if (texel.Normal.w > 0.5f)
							{
								if (std::min(w0, std::min(w1, w2)) > 1e-3f)
									overlappedTexels++; // first triangle wins; counted (strictly inside, so triangles that only share an edge are not) so overlapping UVs are reported below
								continue;
							}
							coveredTexels++;
							const glm::vec3 n = glm::normalize(normal[0] * w0 + normal[1] * w1 + normal[2] * w2);
							texel.Position = glm::vec4(position[0] * w0 + position[1] * w1 + position[2] * w2, 0.0f);
							texel.Normal = glm::vec4(n, 1.0f);
						}
					}
				}
				// Overlapping lightmap UVs make several surfaces share texels and light each other wrongly: say so.
				// Stacked well past twice (tiled texture UVs), the result is only blotches and leaks, so bake nothing for it.
				const bool unusable = overlappedTexels > 16 && overlappedTexels * 4 > coveredTexels * 5;
				if (overlappedTexels > 16 && overlappedTexels * 20 > coveredTexels)
				{
					LUX_CORE_WARN_TAG("Core", "[Lightmap] submesh {} of '{}' has overlapping lightmap UVs ({} of {} texels shared). Unwrap it with a non-overlapping second UV set (UV1), or turn on Generate Lightmap UVs for the mesh source and reimport it; {}.",
						instance.Submesh, std::filesystem::path(instance.Source->GetFilePath()).filename().string(), overlappedTexels, coveredTexels + overlappedTexels,
						unusable ? "it was left out of the bake" : "the bake used the first triangle at each texel");
					bake.Status = "overlapping UVs";
					if (m_Options.LightmapUnwrapReport)
					{
						// What an automatic unwrap of this submesh would give (xatlas): the report the mesh rewrite would be based on.
						const LightmapUnwrapResult unwrap = UnwrapSubmeshForLightmap(*instance.Source, instance.Source->GetSubmeshes()[instance.Submesh]);
						LUX_CORE_INFO_TAG("Core", "[Lightmap] unwrap of submesh {}: {} -> {} vertices, {} charts, {:.0f}% of a {}x{} atlas used, {} triangles", instance.Submesh,
							instance.Source->GetSubmeshes()[instance.Submesh].VertexCount, unwrap.UV.size(), unwrap.ChartCount, unwrap.Utilization * 100.0f, unwrap.AtlasSize, unwrap.AtlasSize, unwrap.Indices.size() / 3);
					}
				}
				if (unusable)
				{
					for (uint32_t y = 0; y < instance.Side; y++)
					{
						const auto row = texels.begin() + static_cast<size_t>(instance.Y + y) * size + instance.X;
						std::fill(row, row + instance.Side, BakeTexel{ glm::vec4(0.0f), glm::vec4(0.0f) });
					}
					continue;
				}
				LightmapData::Entry entry;
				entry.EntityID = instance.EntityID;
				entry.Submesh = instance.Submesh;
				const float inv = 1.0f / static_cast<float>(size);
				entry.Rect = glm::vec4(instance.Side * inv, instance.Side * inv, instance.X * inv, instance.Y * inv);
				bake.Entries.push_back(entry);
			}

			if (bake.Entries.empty())
				return fail("every mesh has heavily overlapping lightmap UVs: turn on Generate Lightmap UVs for the mesh (Content Browser) and bake again");

			// GPU resources for this bake.
			if (!m_RayTracingScene)
				m_RayTracingScene = Ref<RayTracingScene>::Create();

			StorageBufferSpecification spec;
			spec.DebugName = "Lightmap Texels";
			m_LightmapBakeTexels = StorageBuffer::Create(static_cast<uint32_t>(texels.size() * sizeof(BakeTexel)), spec, texels.data());
			spec.DebugName = "Lightmap Accum";
			m_LightmapBakeAccum = StorageBuffer::Create(static_cast<uint32_t>(texels.size() * sizeof(glm::vec4) * 2), spec);
			EnsurePathTraceLights();

			ComputePassSpecification passSpec;
			passSpec.DebugName = "LightmapBake";
			passSpec.Pipeline = PipelineCompute::Create(library->Get("PathTraceBake"));
			m_LightmapBakePass = ComputePass::Create(passSpec);
			m_LightmapBakePass->SetInput("u_RTScene", Ref<RHIAccelerationStructure>(m_RayTracingScene));
			m_LightmapBakePass->SetInput("RTVertices", m_RayTracingScene->GetVertexBuffer());
			m_LightmapBakePass->SetInput("RTIndices", m_RayTracingScene->GetIndexBuffer());
			m_LightmapBakePass->SetInput("RTInstances", m_RayTracingScene->GetInstanceBuffer());
			m_LightmapBakePass->SetInput("RTLights", m_PathTraceLights);
			m_LightmapBakePass->SetInput("LMTexels", m_LightmapBakeTexels);
			m_LightmapBakePass->SetInput("LMAccum", m_LightmapBakeAccum);
			PreparePathTraceEnvironment(m_LightmapBakePass, true);
			if (!m_LightmapBakePass->Validate())
				return fail("the bake pass inputs do not match its shader");
			Renderer::Submit([pass = m_LightmapBakePass]() mutable { pass->Bake(); });
			bake.Texels = std::move(texels);
			bake.CurrentStage = Stage::Run;
			bake.Status = "baking";
			return;
		}

		// ---- Run: one sample per texel per frame -----------------------------------------------------------------
		if (bake.CurrentStage == Stage::Run)
		{
			const uint32_t size = bake.AtlasSize;
			const uint32_t target = bake.TargetSamples;
			const uint32_t maxBounces = std::clamp(m_Options.PathTracerMaxBounces, 1u, 16u);
			Ref<RenderCommandBuffer> cb = m_CommandBuffer;
			Ref<RayTracingScene> scene = m_RayTracingScene;
			Ref<ComputePass> pass = m_LightmapBakePass;
			Ref<PathTraceLightBuffer> lightBuffer = m_PathTraceLights;
			std::shared_ptr<LightmapBakeState> state = m_LightmapBake;
			const PathTraceEnvParams envParams = PreparePathTraceEnvironment(m_LightmapBakePass);
			if (state->Frame.load() < target)
			{
				const float environmentIntensity = m_FrameEnvironment.EnvironmentIntensity;
				const auto lights = GetRayTracingLights();
				const auto instanceSnapshot = GetRayTracingInstances();
				Renderer::Submit([=]() mutable
				{
					scene->RT_Update(cb, *instanceSnapshot);
					if (!scene->IsValid() || state->Frame.load() >= target)
						return;
					if (!lightBuffer->RT_Upload(*cb, lights))
						return;

					BakePush push = {};
					push.SizeFrameBounces = glm::uvec4(size, size, state->Frame.load(), maxBounces);
					push.Counts = glm::uvec4(lights->GetLightCount(), 0u, 0u, 0u);
					push.SkyRadiance = glm::vec4(glm::vec3(0.35f, 0.5f, 0.8f) * environmentIntensity, 0.0f);
					push.GroundRadiance = glm::vec4(glm::vec3(0.12f, 0.1f, 0.09f) * environmentIntensity, 0.0f);
					ApplyPathTraceEnvironment(push, envParams);
					cb->RT_BeginMarker("LightmapBake");
					pass->Prepare();
					Renderer::RT_DispatchCompute(*cb, *pass, glm::uvec3((size + 63u) / 64u, size, 1u), Buffer(&push, sizeof(push)));
					cb->RT_EndMarker();
					state->Frame++;
				});
				return;
			}
			RHIBufferDesc readbackDesc;
			readbackDesc.Size = m_LightmapBakeAccum->GetBuffer().GetSize();
			readbackDesc.Access = CPUAccess::Read;
			readbackDesc.DebugName = "Lightmap Bake Readback";
			Ref<LightmapBakeState::ReadbackCopy> copy = Ref<LightmapBakeState::ReadbackCopy>::Create();
			copy->Buffer = NRIBuffer::Create(readbackDesc);
			if (!copy->Buffer)
				return fail("could not allocate the lightmap readback buffer");

			// This callback runs after the frame containing the last bake sample has been submitted.
			Renderer::Submit([copy, accumulation = m_LightmapBakeAccum]() mutable
			{
				copy->TimelineValue = RT_SubmitBakeReadback(accumulation->GetBuffer(), copy->Buffer);
				copy->Submitted.store(true, std::memory_order_release);
			});
			bake.Readback = copy;
			bake.CurrentStage = Stage::Readback;
			bake.Status = "reading back";
			return;
		}

		// ---- Read back, dilate, save and use ------------------------------------------------------------------
		if (bake.CurrentStage == Stage::Readback)
		{
			const auto& copy = *bake.Readback;
			if (!copy.Submitted.load(std::memory_order_acquire))
				return;
			if (!copy.TimelineValue)
				return fail("could not submit the lightmap readback");
			if (RHIQueueTimeline::GetCompletedValue(GPUQueue::Graphics) < copy.TimelineValue)
				return;
			// The value is already complete. Establish host synchronization before Map invalidates
			// any non-coherent memory range.
			RHIQueueTimeline::Wait(GPUQueue::Graphics, copy.TimelineValue);

			const uint32_t size = bake.AtlasSize;
			const size_t texelCount = bake.Texels.size();
			const auto* accumulation = static_cast<const glm::vec4*>(copy.Buffer.Map(0, copy.Buffer.GetSize()));
			if (!accumulation)
				return fail("could not read the bake results back");

			std::vector<glm::vec3> radiance(texelCount, glm::vec3(0.0f));
			std::vector<glm::vec3> direction(texelCount, glm::vec3(0.0f));
			std::vector<uint8_t> covered(texelCount, 0);
			for (size_t i = 0; i < texelCount; i++)
			{
				const glm::vec4& light = accumulation[2 * i];
				const glm::vec4& weighted = accumulation[2 * i + 1]; // xyz: luminance * ray direction, w: luminance
				// A texel whose rays mostly hit back faces is inside other geometry: fill it from its neighbours instead.
				if (bake.Texels[i].Normal.w > 0.5f && light.a < 0.5f)
				{
					radiance[i] = glm::vec3(light);
					if (weighted.w > 1e-6f)
						direction[i] = glm::vec3(weighted) / weighted.w;
					covered[i] = 1;
				}
			}
			copy.Buffer.Unmap();
			if (m_Options.LightmapDenoise)
				DenoiseLightmap(radiance, direction, covered, bake.Texels.data(), size);

			// Fill gutters so bilinear samples next to chart edges stay lit.
			DilateLightmapGutters(radiance, direction, covered, size);

			Ref<LightmapData> result = Ref<LightmapData>::Create();
			result->Width = size;
			result->Height = size;
			result->Entries = std::move(bake.Entries);
			result->Texels.resize(texelCount * 4);
			for (size_t i = 0; i < texelCount; i++)
			{
				result->Texels[i * 4 + 0] = PackLightmapHalf(radiance[i].r);
				result->Texels[i * 4 + 1] = PackLightmapHalf(radiance[i].g);
				result->Texels[i * 4 + 2] = PackLightmapHalf(radiance[i].b);
				result->Texels[i * 4 + 3] = LightmapData::EncodeDirection(direction[i]);
			}

			const std::filesystem::path path = m_Scene ? LightmapData::SavePathForScene(m_Scene->GetName()) : std::filesystem::path();
			if (!path.empty() && !result->Save(path))
				LUX_CORE_WARN_TAG("Core", "[Lightmap] could not save {}", path.string());
			SetLightmap(result);

			releaseBakeResources();
			bake.CurrentStage = Stage::Done;
			bake.Status = "done";
			LUX_CORE_INFO_TAG("Core", "[Lightmap] bake done: {} submeshes, {}x{} atlas, {} samples", result->Entries.size(), size, size, bake.TargetSamples);
		}
	}

}

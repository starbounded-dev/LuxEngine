// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"

#include <chrono>
#include "PipelineCompute.h"

#include "Lux/Renderer/RHI/RHIShader.h"

#include "Lux/Renderer/RendererAPI.h"
#include "Lux/Renderer/Renderer.h"
#include "Lux/Renderer/Image.h"
#include "Lux/Renderer/RHI/RHIDevice.h"

namespace Lux {

	namespace {
		const char* PipelineStageToString(PipelineStage stage)
		{
			switch (stage)
			{
				case PipelineStage::None: return "None";
				case PipelineStage::TopOfPipe: return "TopOfPipe";
				case PipelineStage::DrawIndirect: return "DrawIndirect";
				case PipelineStage::VertexInput: return "VertexInput";
				case PipelineStage::VertexShader: return "VertexShader";
				case PipelineStage::TesselationControlShader: return "TessControl";
				case PipelineStage::TesselationEvaluationShader: return "TessEvaluation";
				case PipelineStage::GeometryShader: return "GeometryShader";
				case PipelineStage::FragmentShader: return "FragmentShader";
				case PipelineStage::EarlyFragmentTests: return "EarlyFragmentTests";
				case PipelineStage::LateFragmentTests: return "LateFragmentTests";
				case PipelineStage::ColorAttachmentOutput: return "ColorAttachmentOutput";
				case PipelineStage::ComputeShader: return "ComputeShader";
				case PipelineStage::Transfer: return "Transfer";
				case PipelineStage::BottomOfPipe: return "BottomOfPipe";
				case PipelineStage::Host: return "Host";
				case PipelineStage::AllGraphics: return "AllGraphics";
				case PipelineStage::AllCommands: return "AllCommands";
			}

			return "UnknownStage";
		}

		void AppendAccessFlag(std::string& result, ResourceAccessFlags flags, ResourceAccessFlags flag, const char* name)
		{
			if ((static_cast<uint32_t>(flags) & static_cast<uint32_t>(flag)) == 0)
				return;

			if (!result.empty())
				result += "|";
			result += name;
		}

		std::string ResourceAccessFlagsToString(ResourceAccessFlags flags)
		{
			if (flags == ResourceAccessFlags::None)
				return "None";

			std::string result;
			AppendAccessFlag(result, flags, ResourceAccessFlags::IndirectCommandRead, "IndirectRead");
			AppendAccessFlag(result, flags, ResourceAccessFlags::IndexRead, "IndexRead");
			AppendAccessFlag(result, flags, ResourceAccessFlags::VertexAttributeRead, "VertexRead");
			AppendAccessFlag(result, flags, ResourceAccessFlags::UniformRead, "UniformRead");
			AppendAccessFlag(result, flags, ResourceAccessFlags::InputAttachmentRead, "InputAttachmentRead");
			AppendAccessFlag(result, flags, ResourceAccessFlags::ShaderRead, "ShaderRead");
			AppendAccessFlag(result, flags, ResourceAccessFlags::ShaderWrite, "ShaderWrite");
			AppendAccessFlag(result, flags, ResourceAccessFlags::ColorAttachmentRead, "ColorRead");
			AppendAccessFlag(result, flags, ResourceAccessFlags::ColorAttachmentWrite, "ColorWrite");
			AppendAccessFlag(result, flags, ResourceAccessFlags::DepthStencilAttachmentRead, "DepthRead");
			AppendAccessFlag(result, flags, ResourceAccessFlags::DepthStencilAttachmentWrite, "DepthWrite");
			AppendAccessFlag(result, flags, ResourceAccessFlags::TransferRead, "TransferRead");
			AppendAccessFlag(result, flags, ResourceAccessFlags::TransferWrite, "TransferWrite");
			AppendAccessFlag(result, flags, ResourceAccessFlags::HostRead, "HostRead");
			AppendAccessFlag(result, flags, ResourceAccessFlags::HostWrite, "HostWrite");
			AppendAccessFlag(result, flags, ResourceAccessFlags::MemoryRead, "MemoryRead");
			AppendAccessFlag(result, flags, ResourceAccessFlags::MemoryWrite, "MemoryWrite");
			return result.empty() ? "UnknownAccess" : result;
		}

		std::string GetImageDebugName(const Ref<Image2D>& image)
		{
			if (!image)
				return "NullImage";

			const auto& spec = image->GetSpecification();
			return spec.DebugName.empty() ? "Image2D" : spec.DebugName;
		}

		std::string GetStorageBufferDebugName(const Ref<StorageBuffer>& storageBuffer)
		{
			if (!storageBuffer)
				return "NullStorageBuffer";

			const auto& spec = storageBuffer->GetSpecification();
			return spec.DebugName.empty() ? "StorageBuffer" : spec.DebugName;
		}

		std::string BuildBarrierMarkerName(const char* resourceType, const std::string& passName, const std::string& resourceName, PipelineStage fromStage, ResourceAccessFlags fromAccess, PipelineStage toStage, ResourceAccessFlags toAccess)
		{
			// One allocation: this runs for every compute barrier every frame.
			return std::format("Barrier {} [{}] {}: {}/{} -> {}/{}", resourceType, passName, resourceName,
				PipelineStageToString(fromStage), ResourceAccessFlagsToString(fromAccess),
				PipelineStageToString(toStage), ResourceAccessFlagsToString(toAccess));
		}
	}

	static ResourceState MapAccessFlagsToResourceState(ResourceAccessFlags accessFlags)
	{
		ResourceState state = ResourceState::Unknown;

		if ((uint32_t)accessFlags & (uint32_t)ResourceAccessFlags::ShaderRead)
			state = state | ResourceState::ShaderResource;
		if ((uint32_t)accessFlags & (uint32_t)ResourceAccessFlags::ShaderWrite)
			state = state | ResourceState::UnorderedAccess;
		if ((uint32_t)accessFlags & (uint32_t)ResourceAccessFlags::TransferRead)
			state = state | ResourceState::CopySource;
		if ((uint32_t)accessFlags & (uint32_t)ResourceAccessFlags::TransferWrite)
			state = state | ResourceState::CopyDest;
		if ((uint32_t)accessFlags & (uint32_t)ResourceAccessFlags::ColorAttachmentWrite)
			state = state | ResourceState::RenderTarget;
		if ((uint32_t)accessFlags & (uint32_t)ResourceAccessFlags::DepthStencilAttachmentRead)
			state = state | ResourceState::DepthRead;
		if ((uint32_t)accessFlags & (uint32_t)ResourceAccessFlags::DepthStencilAttachmentWrite)
			state = state | ResourceState::DepthWrite;

		if ((static_cast<uint32_t>(accessFlags) & static_cast<uint32_t>(ResourceAccessFlags::IndirectCommandRead)) != 0)
			state = state | ResourceState::IndirectArgument;

		// Default to ShaderResource if no specific flags matched
		if (state == ResourceState::Unknown)
			state = ResourceState::ShaderResource;

		return state;
	}

	PipelineCompute::PipelineCompute(Ref<Shader> computeShader)
		: m_Shader(computeShader)
	{
		RT_CreatePipeline(false);
		Renderer::RegisterShaderDependency(computeShader, this);
	}

	void PipelineCompute::RT_CreatePipeline(bool allowAsync)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		CreateNRIPipeline(allowAsync);
	}

	PipelineCompute::~PipelineCompute()
	{
		ReleaseNRIPipeline();
	}

	// Everything NRI needs to create one compute pipeline, in a heap object that owns what the description
	// points at (a copy of the SPIR-V), so a worker thread can create it after the render thread has moved on.
	// It names no Ref: a worker never drops a reference.
	struct PipelineCompute::BuildData
	{
		nri::ComputePipelineDesc Desc = {};
		std::vector<uint32_t> Code;
		// A ray-generation pipeline: the three stages' code, and the description that points into it.
		bool RayTracing = false;
		std::array<std::vector<uint32_t>, 3> RayTracingCode;
		std::array<nri::ShaderDesc, 3> RayTracingShaders = {};
		std::array<nri::ShaderGroupDesc, 3> RayTracingGroups = {};
		nri::ShaderLibraryDesc RayTracingLibrary = {};
		nri::RayTracingPipelineDesc RayTracingDesc = {};
		std::string Name;
		nri::Pipeline* Result = nullptr;
		bool Created = false;
	};

	struct PipelineCompute::AsyncBuild
	{
		std::unique_ptr<BuildData> Data;
		// 0 compiling or queued, 1 finished (the owner adopts or frees the result), 2 abandoned by the owner
		// (the job frees its own result, and a job not started yet does nothing).
		std::atomic<uint8_t> State{ 0 };
	};

	// Creates the NRI pipeline of `build`. Any thread.
	static void CreateBuiltComputePipeline(PipelineCompute::BuildData& build)
	{
		build.Desc.cache = RHIDevice::GetPipelineCache();
		build.RayTracingDesc.cache = RHIDevice::GetPipelineCache();
		const auto compileStart = std::chrono::steady_clock::now();
		{
			auto creation = RHIDevice::LockPipelineCreation();
			const NRIInterface& api = RHIDevice::API();
			if (build.RayTracing)
				build.Created = api.CreateRayTracingPipeline && api.CreateRayTracingPipeline(RHIDevice::Get(), build.RayTracingDesc, build.Result) == nri::Result::SUCCESS;
			else
				build.Created = api.CreateComputePipeline(RHIDevice::Get(), build.Desc, build.Result) == nri::Result::SUCCESS;
		}
		const double compileMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - compileStart).count();
		if (compileMs >= 1000.0)
			LUX_CORE_INFO_TAG("Renderer", "[PipelineCompute] {} took {:.1f} s to compile", build.Name, compileMs / 1000.0);
		RHIDevice::NotePipelineCreated(compileMs);
		if (build.Created)
			RHIDevice::API().SetDebugName(build.Result, build.Name.c_str());
		else
			build.Result = nullptr;
	}

	void PipelineCompute::AdoptBuilt(BuildData& build)
	{
		if (!build.Created)
		{
			LUX_CORE_ERROR_TAG("Renderer", "[PipelineCompute] Failed to create the NRI compute pipeline for {}", build.Name);
			m_NRIPipeline.store(nullptr, std::memory_order_release);
			return;
		}
		m_NRIPipeline.store(build.Result, std::memory_order_release);
		if (build.RayTracing && !BuildShaderBindingTable(build.Name, static_cast<uint32_t>(build.RayTracingGroups.size())))
			ReleaseNRIPipeline();
	}

	void PipelineCompute::AdoptAsyncPipeline()
	{
		std::shared_ptr<AsyncBuild> finished;
		{
			std::scoped_lock lock(m_AsyncMutex);
			if (!m_Async || m_Async->State.load(std::memory_order_acquire) != 1)
				return;
			finished = std::move(m_Async);
			m_AsyncPending.store(false, std::memory_order_release);
		}
		AdoptBuilt(*finished->Data);
	}

	// The owner no longer wants the build in flight (a rebuild, or destruction). A compile in progress cannot be
	// cancelled and a queued one has not started: neither is waited for. A finished one is freed here.
	void PipelineCompute::AbandonAsyncBuild()
	{
		std::shared_ptr<AsyncBuild> abandoned;
		{
			std::scoped_lock lock(m_AsyncMutex);
			abandoned = std::move(m_Async);
			m_AsyncPending.store(false, std::memory_order_release);
		}
		if (!abandoned)
			return;
		uint8_t expected = 0;
		if (abandoned->State.compare_exchange_strong(expected, 2, std::memory_order_acq_rel))
			return; // the job frees its own result
		if (abandoned->Data->Result)
		{
			Renderer::SubmitResourceFree([pipeline = abandoned->Data->Result]()
			{
				RHIDevice::API().DestroyPipeline(pipeline);
			});
		}
	}

	void PipelineCompute::ReleaseNRIPipeline()
	{
		m_ShaderBindingTable.Reset();

		AbandonAsyncBuild();

		nri::Pipeline* current = m_NRIPipeline.exchange(nullptr, std::memory_order_acq_rel);
		if (!current)
			return;

		Renderer::SubmitResourceFree([pipeline = current]()
			{
				RHIDevice::API().DestroyPipeline(pipeline);
			});
	}

	void PipelineCompute::CreateNRIPipeline(bool allowAsync)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		ReleaseNRIPipeline();

		Ref<RHIShader> shader = m_Shader.As<RHIShader>();
		if (!shader->GetSPIRV(ShaderStage::RayGeneration).empty())
		{
			CreateNRIRayTracingPipeline(*shader, allowAsync);
			return;
		}

		LUX_CORE_INFO_TAG("Renderer", "[PipelineCompute] Creating compute pipeline: {}", m_Shader->GetName());
		nri::PipelineLayout* layout = shader->GetNRIPipelineLayout();
		const std::vector<uint32_t>& spirv = shader->GetSPIRV(ShaderStage::Compute);
		if (!layout || spirv.empty())
		{
			LUX_CORE_ERROR_TAG("Renderer", "[PipelineCompute] No NRI compute pipeline for {}: {}", m_Shader->GetName(), layout ? "no compute SPIR-V" : "no NRI pipeline layout");
			return;
		}

		auto buildOwner = std::make_unique<BuildData>();
		BuildData& build = *buildOwner;
		build.Code = spirv;
		build.Name = m_Shader->GetName();
		build.Desc.pipelineLayout = layout;
		build.Desc.shader.stage = nri::StageBits::COMPUTE_SHADER;
		build.Desc.shader.bytecode = build.Code.data();
		build.Desc.shader.size = build.Code.size() * sizeof(uint32_t);
		build.Desc.shader.entryPointName = "main";

		// A reload after the first frames compiles on a worker, so a cold compile (seconds) does not stall the render
		// thread. The pass that dispatches this pipeline is skipped until it is adopted.
		if (allowAsync && RHIDevice::AsyncPipelineCreation())
		{
			auto async = std::make_shared<AsyncBuild>();
			async->Data = std::move(buildOwner);
			// The job shares the build, so the owner can drop it without waiting.
			RHIDevice::EnqueueBackgroundCompile([async]()
			{
				if (async->State.load(std::memory_order_acquire) == 2)
					return;
				CreateBuiltComputePipeline(*async->Data);
				uint8_t expected = 0;
				if (!async->State.compare_exchange_strong(expected, 1, std::memory_order_acq_rel) && async->Data->Result)
					RHIDevice::API().DestroyPipeline(async->Data->Result); // abandoned while compiling
			});
			std::scoped_lock lock(m_AsyncMutex);
			m_Async = std::move(async);
			m_AsyncPending.store(true, std::memory_order_release);
			return;
		}

		CreateBuiltComputePipeline(build);
		AdoptBuilt(build);
	}

	void PipelineCompute::CreateNRIRayTracingPipeline(const RHIShader& shader, bool allowAsync)
	{
		constexpr std::array stages = { ShaderStage::RayGeneration, ShaderStage::Miss, ShaderStage::ClosestHit };
		constexpr std::array nriStages = { nri::StageBits::RAYGEN_SHADER, nri::StageBits::MISS_SHADER, nri::StageBits::CLOSEST_HIT_SHADER };
		auto buildOwner = std::make_unique<BuildData>();
		BuildData& build = *buildOwner;
		build.RayTracing = true;
		build.Name = shader.GetName();
		for (uint32_t index = 0; index < stages.size(); ++index)
		{
			const auto& spirv = shader.GetSPIRV(stages[index]);
			if (spirv.empty())
			{
				LUX_CORE_ERROR_TAG("Renderer", "[RayTracing] missing stage {} for {}", ShaderStageToString(stages[index]), shader.GetName());
				return;
			}
			build.RayTracingCode[index] = spirv;
			build.RayTracingShaders[index] = { nriStages[index], build.RayTracingCode[index].data(), build.RayTracingCode[index].size() * sizeof(uint32_t), "main" };
			build.RayTracingGroups[index].shaderIndices[0] = index + 1;
		}

		build.RayTracingLibrary = { build.RayTracingShaders.data(), static_cast<uint32_t>(build.RayTracingShaders.size()) };
		build.RayTracingDesc.pipelineLayout = shader.GetNRIPipelineLayout();
		build.RayTracingDesc.shaderLibrary = &build.RayTracingLibrary;
		build.RayTracingDesc.shaderGroups = build.RayTracingGroups.data();
		build.RayTracingDesc.shaderGroupNum = static_cast<uint32_t>(build.RayTracingGroups.size());
		build.RayTracingDesc.recursionMaxDepth = 1;
		build.RayTracingDesc.rayPayloadMaxSize = 2 * sizeof(glm::uvec4);
		build.RayTracingDesc.rayHitAttributeMaxSize = sizeof(glm::vec2);
		if (!build.RayTracingDesc.pipelineLayout || !RHIDevice::API().CreateRayTracingPipeline)
		{
			LUX_CORE_ERROR_TAG("Renderer", "[RayTracing] could not create pipeline {}", shader.GetName());
			return;
		}

		if (allowAsync && RHIDevice::AsyncPipelineCreation())
		{
			auto async = std::make_shared<AsyncBuild>();
			async->Data = std::move(buildOwner);
			RHIDevice::EnqueueBackgroundCompile([async]()
			{
				if (async->State.load(std::memory_order_acquire) == 2)
					return;
				CreateBuiltComputePipeline(*async->Data);
				uint8_t expected = 0;
				if (!async->State.compare_exchange_strong(expected, 1, std::memory_order_acq_rel) && async->Data->Result)
					RHIDevice::API().DestroyPipeline(async->Data->Result); // abandoned while compiling
			});
			std::scoped_lock lock(m_AsyncMutex);
			m_Async = std::move(async);
			m_AsyncPending.store(true, std::memory_order_release);
			return;
		}

		CreateBuiltComputePipeline(build);
		AdoptBuilt(build);
	}

	bool PipelineCompute::BuildShaderBindingTable(const std::string& name, uint32_t groupCount)
	{
		const NRIInterface& api = RHIDevice::API();
		nri::Pipeline* pipeline = m_NRIPipeline.load(std::memory_order_acquire);
		const nri::DeviceDesc& deviceDesc = RHIDevice::GetDesc();
		const uint32_t alignment = deviceDesc.memoryAlignment.shaderBindingTable;
		const uint32_t handleSize = deviceDesc.shaderStage.rayTracing.shaderGroupIdentifierSize;
		if (!pipeline || alignment == 0 || handleSize == 0)
		{
			LUX_CORE_ERROR_TAG("Renderer", "[RayTracing] invalid shader binding table limits for {}", name);
			return false;
		}
		m_ShaderBindingTableStride = ((handleSize + alignment - 1) / alignment) * alignment;
		const uint64_t tableSize = static_cast<uint64_t>(groupCount) * m_ShaderBindingTableStride;
		RHIBufferDesc tableDesc{};
		tableDesc.Size = tableSize + alignment - 1;
		tableDesc.Access = CPUAccess::Write;
		tableDesc.IsShaderBindingTable = true;
		tableDesc.DebugName = name + " SBT";
		m_ShaderBindingTable = NRIBuffer::Create(tableDesc);
		if (!m_ShaderBindingTable)
			return false;

		const uint64_t address = api.GetBufferDeviceAddress(*m_ShaderBindingTable.Get());
		m_ShaderBindingTableOffset = (alignment - address % alignment) % alignment;
		void* mapped = m_ShaderBindingTable.Map(m_ShaderBindingTableOffset, tableSize);
		if (!mapped)
		{
			LUX_CORE_ERROR_TAG("Renderer", "[RayTracing] could not map the shader binding table for {}", name);
			return false;
		}
		const nri::Result written = api.WriteShaderGroupIdentifiers(*pipeline, 0, groupCount, m_ShaderBindingTableStride, mapped);
		m_ShaderBindingTable.Unmap();
		if (written != nri::Result::SUCCESS)
		{
			LUX_CORE_ERROR_TAG("Renderer", "[RayTracing] could not write shader group identifiers for {}", name);
			return false;
		}
		return true;
	}

	nri::DispatchRaysDesc PipelineCompute::GetRayTracingDispatch(const glm::uvec3& dimensions) const
	{
		const nri::Buffer* buffer = m_ShaderBindingTable.Get();
		const uint64_t offset = m_ShaderBindingTableOffset;
		const uint64_t stride = m_ShaderBindingTableStride;
		nri::DispatchRaysDesc dispatch{};
		dispatch.raygenShaderRecord = { buffer, offset, stride, stride };
		dispatch.missShaderBindingTable = { buffer, offset + stride, stride, stride };
		dispatch.hitShaderBindingTable = { buffer, offset + 2 * stride, stride, stride };
		dispatch.width = dimensions.x;
		dispatch.height = dimensions.y;
		dispatch.depth = dimensions.z;
		return dispatch;
	}

	void PipelineCompute::BufferMemoryBarrier(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<StorageBuffer> storageBuffer, ResourceAccessFlags fromAccess, ResourceAccessFlags toAccess)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		BufferMemoryBarrier(renderCommandBuffer, storageBuffer, PipelineStage::ComputeShader, fromAccess, PipelineStage::AllCommands, toAccess);
	}

	void PipelineCompute::BufferMemoryBarrier(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<StorageBuffer> storageBuffer, PipelineStage fromStage, ResourceAccessFlags fromAccess, PipelineStage toStage, ResourceAccessFlags toAccess)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		const std::string markerName = BuildBarrierMarkerName("Buffer", m_Shader ? m_Shader->GetName() : "PipelineCompute", GetStorageBufferDebugName(storageBuffer), fromStage, fromAccess, toStage, toAccess);
		Renderer::Submit([renderCommandBuffer, storageBuffer, toAccess, markerName]() mutable
			{
				RT_BufferMemoryBarrier(renderCommandBuffer, storageBuffer, toAccess, markerName);
			});
	}

	void PipelineCompute::BufferMemoryBarrier(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<StorageBufferSet> storageBuffers, ResourceAccessFlags fromAccess, ResourceAccessFlags toAccess)
	{
		BufferMemoryBarrier(renderCommandBuffer, storageBuffers, PipelineStage::ComputeShader, fromAccess, PipelineStage::AllCommands, toAccess);
	}

	void PipelineCompute::BufferMemoryBarrier(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<StorageBufferSet> storageBuffers, PipelineStage fromStage, ResourceAccessFlags fromAccess, PipelineStage toStage, ResourceAccessFlags toAccess)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		LUX_CORE_VERIFY(storageBuffers);
		const std::string passName = m_Shader ? m_Shader->GetName() : "PipelineCompute";
		Renderer::Submit([renderCommandBuffer, storageBuffers, fromStage, fromAccess, toStage, toAccess, passName]() mutable
		{
			Ref<StorageBuffer> storageBuffer = storageBuffers->RT_Get();
			const std::string markerName = BuildBarrierMarkerName("Buffer", passName, GetStorageBufferDebugName(storageBuffer), fromStage, fromAccess, toStage, toAccess);
			RT_BufferMemoryBarrier(renderCommandBuffer, storageBuffer, toAccess, markerName);
		});
	}

	void PipelineCompute::RT_BufferMemoryBarrier(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<StorageBuffer> storageBuffer, ResourceAccessFlags toAccess, const std::string& markerName)
	{
		// As in ImageMemoryBarrier: a storage buffer can be null or mid-recreation during a resize or
		// before first use (a StorageBufferSet's RT_Get() included). A barrier on a buffer that is not
		// allocated is a no-op — the new buffer starts in its initial state — so skip it instead of
		// failing a shipped VERIFY.
		const TrackedBuffer buffer = storageBuffer ? storageBuffer->GetBuffer().GetTracked() : TrackedBuffer{};
		if (!buffer.Handle)
			return;
		renderCommandBuffer->RT_BeginMarker(markerName);
		renderCommandBuffer->RT_TransitionBufferState(buffer, MapAccessFlagsToResourceState(toAccess));
		renderCommandBuffer->RT_CommitBarriers();
		renderCommandBuffer->RT_EndMarker();
	}

	void PipelineCompute::ImageMemoryBarrier(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<Image2D> image, ResourceAccessFlags fromAccess, ResourceAccessFlags toAccess)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		ImageMemoryBarrier(renderCommandBuffer, image, PipelineStage::ComputeShader, fromAccess, PipelineStage::AllCommands, toAccess);
	}

	void PipelineCompute::ImageMemoryBarrier(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<Image2D> image, PipelineStage fromStage, ResourceAccessFlags fromAccess, PipelineStage toStage, ResourceAccessFlags toAccess)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		const std::string markerName = BuildBarrierMarkerName("Image", m_Shader ? m_Shader->GetName() : "PipelineCompute", GetImageDebugName(image), fromStage, fromAccess, toStage, toAccess);
		Renderer::Submit([renderCommandBuffer, image, toAccess, markerName]() mutable
			{
				// During a viewport/window resize the image can be mid-recreation: RT_Invalidate()
				// calls Release() before allocating the new texture, so it momentarily has none. A
				// barrier on a resource that isn't currently allocated is meaningless (it gets its
				// resting state when recreated), so skip it.
				const TrackedTexture texture = image ? image->GetImageInfo().Tracked : TrackedTexture{};
				if (!texture.Handle)
					return;
				renderCommandBuffer->RT_BeginMarker(markerName);
				renderCommandBuffer->RT_TransitionTextureState(texture, AllSubresources, MapAccessFlagsToResourceState(toAccess));
				renderCommandBuffer->RT_CommitBarriers();
				renderCommandBuffer->RT_EndMarker();
			});
	}

	void PipelineCompute::CreatePipeline()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		Ref<PipelineCompute> instance = this;
		Renderer::Submit([instance]() mutable
			{
				instance->RT_CreatePipeline(true);
			});
	}

}

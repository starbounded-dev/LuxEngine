// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "Renderer.h"

#include "Shader.h"

#include "Renderer2D.h"
#include "MaterialGraph/MaterialGraphRegistry.h"
#include "RendererAPI.h"
//#include "SceneRenderer.h"
#include "ShaderPack.h"
#include "ShaderPermutationCache.h"
#include "RenderPass.h"
#include "ComputePass.h"
#include "ShaderDefs.h"

#include "Lux/Core/Timer.h"
#include "Lux/Debug/Profiler.h"
#include "Lux/Renderer/BindlessTextureTable.h"
#include "Lux/Renderer/StorageImageClear.h"
#include "Lux/Renderer/RHI/CommandBufferPool.h"
#include "Lux/Renderer/RHI/GPUDeletionQueue.h"
#include "Lux/Renderer/RHI/RHIQueueTimeline.h"
#include "Lux/Renderer/RHI/StagingMemory.h"
#include "Lux/Renderer/RHI/UploadContext.h"
#include "Lux/Renderer/RHI/RHISwapChain.h"
#include "Lux/Platform/Vulkan/VulkanDevice.h"
#include "Lux/Project/Project.h"
#include "Lux/Core/Version.h"
#include "Lux/Utilities/FileSystem.h"
#include "Lux/Utilities/StringUtils.h"

#include "Lux/Asset/AssetManager.h"
#include "Lux/Renderer/MaterialAsset.h"


#ifndef LUX_DIST
#include "Lux/Platform/Vulkan/ShaderCompiler/VulkanShaderCompiler.h"
#endif

#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <format>
#include <shared_mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#include "IndexBuffer.h"
#include "Lux/Renderer/RHI/RHIDevice.h"
#include "ltc/LTCTables.h"

namespace Lux {

	// Cache of compute pipelines keyed by shader hash, shared across the whole
	// process. Currently only the mip generator (LinearSample / LinearSampleUInt / LinearSampleSRGB)
	// uses it; before, GenerateMips built a fresh pipeline per texture.
	static std::unordered_map<size_t, Ref<PipelineCompute>> s_MipGenPipelineCache;
	static std::mutex s_MipGenPipelineCacheMutex;

	// The compute passes that build environment maps, by shader name. A dynamic sky is rebuilt whenever its
	// sun moves, and creating the pipelines again each time cost more than running them.
	static std::unordered_map<std::string, Ref<ComputePass>> s_EnvironmentPasses;
	static std::mutex s_EnvironmentPassesMutex;

	// The global macros the consumed shader pack was compiled with ("name=value;", from its stamp).
	// A build with no shader compiler cannot switch variants, so SetGlobalMacroInShaders reports any
	// value the pack doesn't hold instead of silently rendering the packed variant. Main thread.
	static std::string s_PackedShaderMacros;
	static std::unordered_set<std::string> s_ReportedMacroMismatches;

	struct ShaderDependencies
	{
		std::vector<WeakRef<PipelineCompute>> ComputePipelines;
		std::vector<WeakRef<Pipeline>> Pipelines;
		std::vector<WeakRef<Material>> Materials;
		std::vector<WeakRef<RenderPass>> Passes;
		std::vector<WeakRef<ComputePass>> ComputePasses;
	};
	static std::unordered_map<size_t, ShaderDependencies> s_ShaderDependencies;
	static std::shared_mutex s_ShaderDependenciesMutex; // ShaderDependencies can be accessed (and modified) from multiple threads, hence require synchronization

	template<typename T>
	static void PruneDeadDependencies(std::vector<WeakRef<T>>& dependencies)
	{
		dependencies.erase(
			std::remove_if(dependencies.begin(), dependencies.end(), [](const WeakRef<T>& dependency) { return !dependency; }),
			dependencies.end());
	}


	struct GlobalShaderInfo
	{
		// Macro name, set of shaders with that macro.
		std::unordered_map<std::string, std::unordered_map<size_t, WeakRef<Shader>>> ShaderGlobalMacrosMap;
		// Shaders waiting to be reloaded, by shader hash.
		std::unordered_map<size_t, WeakRef<Shader>> DirtyShaders;
		ShaderPermutationCache PermutationCache;
	};
	static GlobalShaderInfo s_GlobalShaderInfo;
	static const std::filesystem::path s_ShaderPermutationCachePath = "Resources/Cache/ShaderPermutations.cache";

	struct RendererData
	{
		RendererCapabilities RenderCaps;

		Ref<ShaderLibrary> m_ShaderLibrary;

		Ref<Texture2D> WhiteTexture;
		Ref<Texture2D> BlackTexture;
		Ref<Texture2D> BRDFLutTexture;
		Ref<Texture2D> LTCMatrixTexture;
		Ref<Texture2D> LTCAmplitudeTexture;
		Ref<Texture2D> HilbertLut;
		Ref<TextureCube> BlackCubeTexture;
		Ref<Material> DefaultWhiteMaterial;
		Ref<Environment> EmptyEnvironment;
		Ref<Environment> DefaultEnvironment;

		std::unordered_map<std::string, std::string> GlobalShaderMacros;

		Ref<Texture2D> BRDFLut;

		Ref<VertexBuffer> QuadVertexBuffer;
		Ref<IndexBuffer> QuadIndexBuffer;

		// Default samplers
		Ref<Sampler> SamplerClamp = nullptr;
		Ref<Sampler> SamplerPoint = nullptr;
		Ref<Sampler> SamplerRepeat = nullptr;
		Ref<Sampler> SamplerShadow = nullptr;

		int32_t DrawCallCount = 0;
		int32_t DrawInstanceCount = 0;
	};

	static RendererData* s_RendererData = nullptr;

	void Renderer::RegisterShaderDependency(Ref<Shader> shader, PipelineCompute* computePipeline)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		std::scoped_lock lock(s_ShaderDependenciesMutex);
		s_ShaderDependencies[shader->GetHash()].ComputePipelines.push_back(computePipeline);
	}

	void Renderer::RegisterShaderDependency(Ref<Shader> shader, Pipeline* pipeline)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		std::scoped_lock lock(s_ShaderDependenciesMutex);
		s_ShaderDependencies[shader->GetHash()].Pipelines.push_back(pipeline);
	}

	void Renderer::RegisterShaderDependency(Ref<Shader> shader, Material* material)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		std::scoped_lock lock(s_ShaderDependenciesMutex);
		s_ShaderDependencies[shader->GetHash()].Materials.push_back(material);
	}

	void Renderer::RegisterShaderDependency(Ref<Shader> shader, RenderPass* renderPass)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		std::scoped_lock lock(s_ShaderDependenciesMutex);
		s_ShaderDependencies[shader->GetHash()].Passes.push_back(renderPass);
	}

	void Renderer::RegisterShaderDependency(Ref<Shader> shader, ComputePass* computePass)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		std::scoped_lock lock(s_ShaderDependenciesMutex);
		s_ShaderDependencies[shader->GetHash()].ComputePasses.push_back(computePass);
	}

	void Renderer::QueueWaitForCommandList(GPUQueue waitQueue, GPUQueue executionQueue, uint64_t instance)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		// The next submission on waitQueue waits on executionQueue's timeline fence.
		RHIQueueTimeline::AddWait(waitQueue, executionQueue, instance);
	}

	Ref<PipelineCompute> Renderer::GetOrCreateMipGenPipeline(Ref<Shader> shader)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		const size_t hash = shader->GetHash();
		std::scoped_lock lock(s_MipGenPipelineCacheMutex);
		if (auto it = s_MipGenPipelineCache.find(hash); it != s_MipGenPipelineCache.end())
			return it->second;

		Ref<PipelineCompute> pipeline = PipelineCompute::Create(shader);
		s_MipGenPipelineCache[hash] = pipeline;
		return pipeline;
	}

	void Renderer::OnShaderReloaded(size_t hash)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		ShaderDependencies dependencies;
		{
			std::scoped_lock lock(s_ShaderDependenciesMutex);
			if (auto it = s_ShaderDependencies.find(hash); it != s_ShaderDependencies.end())
			{
				PruneDeadDependencies(it->second.Pipelines);
				PruneDeadDependencies(it->second.ComputePipelines);
				PruneDeadDependencies(it->second.Materials);
				PruneDeadDependencies(it->second.Passes);
				PruneDeadDependencies(it->second.ComputePasses);
				dependencies = it->second; // Copy weak refs so callbacks run outside the registry lock.
			}
		}
		for (auto& pipeline : dependencies.Pipelines)
		{
			if (auto strong = pipeline.Lock())
				strong->Invalidate();
		}

		for (auto& computePipeline : dependencies.ComputePipelines)
		{
			if (auto strong = computePipeline.Lock())
				strong->CreatePipeline();
		}

		for (auto& material : dependencies.Materials)
		{
			if (auto strong = material.Lock())
				strong->OnShaderReloaded();
		}

		// Passes re-bake after the pipelines above are rebuilt: an in-place
		// recompile released the binding layouts their baked descriptor sets
		// were created against, so drawing with them is a use-after-free.
		for (auto& renderPass : dependencies.Passes)
		{
			if (auto strong = renderPass.Lock())
				strong->OnShaderReloaded();
		}

		for (auto& computePass : dependencies.ComputePasses)
		{
			if (auto strong = computePass.Lock())
				strong->OnShaderReloaded();
		}
	}

	uint32_t Renderer::GetCurrentFrameIndex()
	{
		return Application::Get().GetCurrentFrameIndex();
	}

	void RendererAPI::SetAPI(RendererAPIType api)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		// TODO: make sure this is called at a valid time
		LUX_CORE_VERIFY(api == RendererAPIType::Vulkan, "Vulkan is currently the only supported Renderer API");
		s_CurrentRendererAPI = api;
	}

	static RendererConfig s_Config;
	static RendererData* s_Data = nullptr;
	constexpr static uint32_t s_RenderCommandQueueCount = 2;
	static RenderCommandQueue* s_CommandQueue[s_RenderCommandQueueCount];
	static std::atomic<uint32_t> s_RenderCommandQueueSubmissionIndex = 0;
	// Render-thread frame bookkeeping (RT_BeginFrame). A frame is closed when the next one begins,
	// at the graphics queue's latest timeline value, so it also covers work queued after Present;
	// slot N % FramesInFlight holds frame N's value until frame N + FramesInFlight waits for it. A
	// GPU value, not frame counting: Present() skips its pacing when an acquire fails.
	static uint64_t s_RTFrameNumber = 0;
	static uint64_t s_FrameCompletionValues[RendererConfig::MaxFramesInFlight] = {};
	static GPUDeletionQueue s_ResourceFreeQueue;
	// Set at the end of Shutdown; SubmitResourceFree then releases immediately.
	static std::atomic<bool> s_ShutDown = false;

	// Work submitted from background threads (e.g. the asset worker) is parked here and replayed on the
	// main thread, since the render command queue is single-producer. See Renderer::Submit.
	static std::vector<std::function<void()>> s_BackgroundThreadSubmitQueue;
	static std::mutex s_BackgroundThreadSubmitMutex;

	// The upload batch (NRI migration Phase 13): an NRI command buffer from the pool of the queue
	// it submits to, a barrier tracker, and the staging memory its copies read. Created on the
	// first upload (the swapchain's come before Renderer::Init), deleted by Shutdown.
	struct ResourceUploadBatch
	{
		CommandBufferPool GraphicsCommandBuffers{ GPUQueue::Graphics, 1, "Upload batch" };
		// Created when async transfer is first used.
		Scope<CommandBufferPool> CopyCommandBuffers;
		// The pool and command buffer of the open batch.
		CommandBufferPool* Pool = nullptr;
		nri::CommandBuffer* CommandBuffer = nullptr;
		ResourceStateTracker Tracker;
		NRIBarrierEmitter Emitter;
		StagingStream Staging{ "Upload batch" };
	};
	static std::mutex s_ResourceUploadMutex;
	static ResourceUploadBatch* s_ResourceUploadBatch = nullptr;
	static bool s_ResourceUploadOpen = false;
	// Setting (Renderer.AsyncTransferQueue). Effective only when the device also
	// has a dedicated transfer queue — see Renderer::UseAsyncTransferQueue.
	// Default OFF: keepInitialState resources (vertex/index buffers, textures) are
	// restored to their graphics state (VertexBuffer/ShaderResource) at upload-list
	// close, which emits VERTEX_INPUT / SHADER_READ|WRITE barriers that are illegal
	// on a transfer-only queue (validation VUID-*Barrier2-*). Uploading on the
	// graphics queue instead is spec-correct. Opt back in via the setting once the
	// copy path does proper queue-family-ownership transfers.
	static std::atomic<bool> s_AsyncTransferEnabled = false;
	// Pipelines and shaders whose passes, draws or dispatches are skipped; logged once each. Render
	// thread.
	static std::unordered_set<const void*> s_ReportedSkippedWork;
	// Copy-queue execution instance of the most recent async upload flush (0 = none
	// yet). Consumers wait on it before reading uploaded resources.
	static std::atomic<uint64_t> s_LastUploadInstance = 0;
	// Highest upload instance each consuming queue has already inserted a wait for,
	// indexed by GPUQueue (Graphics=0, Compute=1, Copy=2). Avoids
	// redundant per-submit waits on an upload that's already been synchronized.
	static std::atomic<uint64_t> s_QueueWaitedUploadInstance[(size_t)GPUQueue::Count] = {};

	static nri::ShadingRate ToNRIShadingRate(FragmentShadingRate rate)
	{
		switch (rate)
		{
			case FragmentShadingRate::Rate1x2: return nri::ShadingRate::FRAGMENT_SIZE_1X2;
			case FragmentShadingRate::Rate2x1: return nri::ShadingRate::FRAGMENT_SIZE_2X1;
			case FragmentShadingRate::Rate2x2: return nri::ShadingRate::FRAGMENT_SIZE_2X2;
			case FragmentShadingRate::Rate2x4: return nri::ShadingRate::FRAGMENT_SIZE_2X4;
			case FragmentShadingRate::Rate4x2: return nri::ShadingRate::FRAGMENT_SIZE_4X2;
			case FragmentShadingRate::Rate4x4: return nri::ShadingRate::FRAGMENT_SIZE_4X4;
			case FragmentShadingRate::Rate1x1:
			default:
				return nri::ShadingRate::FRAGMENT_SIZE_1X1;
		}
	}

	// The rate replaces the primitive and attachment rates. Without VRS it stays 1x1; below
	// shading-rate tier 2, where NRI takes only KEEP combiners, nothing is combined.
	static nri::ShadingRateDesc MakeFragmentShadingRate(FragmentShadingRate rate)
	{
		nri::ShadingRateDesc desc = {};
		if (!Renderer::SupportsVariableRateShading())
			return desc;

		desc.shadingRate = ToNRIShadingRate(rate);
		if (RHIDevice::GetDesc().tiers.shadingRate >= 2)
		{
			desc.primitiveCombiner = nri::ShadingRateCombiner::REPLACE;
			desc.attachmentCombiner = nri::ShadingRateCombiner::REPLACE;
		}
		return desc;
	}

	// Logs once per pipeline or shader (`key`) that work recorded with it is skipped, and why.
	// The reason work is skipped while a pipeline compiles on a worker: not an error, and not logged.
	static const char* const k_PipelinePending = "its pipeline is still compiling";

	static void ReportSkipped(const void* key, std::string_view name, const char* reason)
	{
		if (reason == k_PipelinePending)
			return;
		if (s_ReportedSkippedWork.insert(key).second)
			LUX_CORE_ERROR_TAG("Renderer", "'{}' is not rendered: {}", name, reason);
	}

	// Fills the pipeline half of an NRI pass: `pipeline` with `renderPass`'s descriptor sets (prepared
	// for this frame). Why it cannot be recorded, or null.
	static const char* RT_FillNRIPassPipeline(const RenderPass& renderPass, const Pipeline& pipeline, RenderCommandBuffer::NRIRenderPassDesc& desc)
	{
		Ref<RHIShader> shader = pipeline.GetShader().As<RHIShader>();
		if (!pipeline.GetNRIPipeline())
			return pipeline.IsNRIPipelinePending() ? k_PipelinePending : "its pipeline has no NRI pipeline";
		if (!shader->GetNRIPipelineLayout())
			return "its shader has no NRI layout";

		// The pass's own sets. A set the pass leaves to its materials is empty here and bound by the
		// draws.
		const uint32_t frameIndex = Renderer::RT_GetCurrentFrameIndex();
		const uint32_t setCount = static_cast<uint32_t>(std::min(shader->GetShaderDescriptorSets().size(), desc.DescriptorSets.size()));
		desc.DescriptorSets = {};
		for (uint32_t set = 0; set < setCount; set++)
		{
			const uint32_t setIndex = shader->GetNRISetIndex(set);
			if (setIndex == RHIShader::k_NoNRISet)
				continue;

			desc.DescriptorSets[setIndex] = renderPass.GetDescriptorSet(frameIndex, set);
			if (!desc.DescriptorSets[setIndex].Set && renderPass.ManagesDescriptorSet(set))
				return "one of its descriptor sets could not be built";
		}

		desc.PipelineLayout = shader->GetNRIPipelineLayout();
		desc.Pipeline = pipeline.GetNRIPipeline();
		desc.LineWidth = pipeline.IsDynamicLineWidth() ? pipeline.GetSpecification().LineWidth : 0.0f;
		desc.DynamicShadingRate = pipeline.HasNRIDynamicShadingRate();
		desc.DrawSetIndex = shader->GetNRISetIndex(0);
		desc.VertexStride = pipeline.GetNRIVertexStride(0);
		if (const PipelineSpecification& spec = pipeline.GetSpecification(); spec.AttributeLayout.GetElementCount())
		{
			// Streams are numbered over the layouts that have elements, in PipelineSpecification order.
			desc.AttributeSlot = (spec.Layout.GetElementCount() ? 1u : 0u) + (spec.InstanceLayout.GetElementCount() ? 1u : 0u) + (spec.BoneInfluenceLayout.GetElementCount() ? 1u : 0u);
			desc.AttributeStride = pipeline.GetNRIVertexStride(desc.AttributeSlot);
		}
		desc.RootConstants = shader->HasNRIRootConstants();
		return nullptr;
	}

	// Records one compute dispatch: the pass's sets, and the material's at set 0 when it has a
	// compatible one there. Skipped, logged once per shader, when an NRI object is missing.
	static void RT_RecordDispatch(RenderCommandBuffer& commandBuffer, const ComputePass& computePass, Material* material,
		const glm::uvec3& size, const Buffer& constants, bool rayTracing = false, const StorageBuffer* arguments = nullptr, uint64_t argumentsOffset = 0)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		Ref<RHIShader> shader = computePass.GetShader().As<RHIShader>();
		RenderCommandBuffer::NRIDispatchDesc desc;
		desc.RayTracing = rayTracing;
		desc.PipelineLayout = shader->GetNRIPipelineLayout();
		desc.Pipeline = computePass.GetPipeline()->GetNRIPipeline();
		const char* problem = !desc.PipelineLayout ? "it has no NRI pipeline layout"
			: !desc.Pipeline ? (computePass.GetPipeline()->IsNRIPipelinePending() ? k_PipelinePending : "it has no NRI pipeline")
			: nullptr;

		const uint32_t frameIndex = Renderer::RT_GetCurrentFrameIndex();
		const BoundDescriptorSet materialSet = Renderer::RT_GetMaterialDescriptorSet(computePass.GetShader(), material);
		const uint32_t setCount = static_cast<uint32_t>(std::min(shader->GetShaderDescriptorSets().size(), desc.DescriptorSets.size()));
		for (uint32_t set = 0; !problem && set < setCount; set++)
		{
			const uint32_t setIndex = shader->GetNRISetIndex(set);
			if (setIndex == RHIShader::k_NoNRISet)
				continue;

			const BoundDescriptorSet bound = set == 0 && materialSet.Set ? materialSet : computePass.GetDescriptorSet(frameIndex, set);
			if (!bound.Set && computePass.ManagesDescriptorSet(set))
				problem = "one of its descriptor sets could not be built";
			desc.DescriptorSets[setIndex] = bound;
		}

		if (problem)
		{
			ReportSkipped(shader.Raw(), shader->GetName(), problem);
			return;
		}

		if (constants && shader->HasNRIRootConstants())
		{
			desc.RootConstants = constants.Data;
			desc.RootConstantsSize = static_cast<uint32_t>(constants.Size);
		}

		if (arguments)
			commandBuffer.RT_RequireBufferState(arguments->GetBuffer().GetTracked(), ResourceState::IndirectArgument);
		nri::CommandBuffer* nriCommandBuffer = commandBuffer.RT_BeginNRIDispatch(desc);
		if (!nriCommandBuffer)
			return;

		if (arguments)
			RHIDevice::API().CmdDispatchIndirect(*nriCommandBuffer, *arguments->GetRHIBuffer(), argumentsOffset);
		else if (rayTracing)
			RHIDevice::API().CmdDispatchRays(*nriCommandBuffer, computePass.GetPipeline()->GetRayTracingDispatch(size));
		else
			RHIDevice::API().CmdDispatch(*nriCommandBuffer, { size.x, size.y, size.z });
		commandBuffer.RT_EndNRISegment();
	}

	static RendererAPI* InitRendererAPI()
	{
		switch (RendererAPI::Current())
		{
		case RendererAPIType::Vulkan: return nullptr;
		}
		LUX_CORE_ASSERT(false, "Unknown RendererAPI");
		return nullptr;
	}

	void Renderer::Init()
	{
		MaterialGraphRegistry::EnsureGeneratedInclude();
		LUX_PROFILE_FUNCTION_AUTO;
		s_Data = lnew RendererData();
		s_RendererData = lnew RendererData();
		s_GlobalShaderInfo.PermutationCache.LoadFromFile(s_ShaderPermutationCachePath);

		s_CommandQueue[0] = lnew RenderCommandQueue();
		s_CommandQueue[1] = lnew RenderCommandQueue();

		// Make sure we don't have more frames in flight than swapchain images. Since frame slots are
		// a frame number (RT_GetCurrentFrameIndex), not the back-buffer index, this is no longer
		// required for correctness; kept to preserve today's frame pacing.
		s_Config.FramesInFlight = glm::min<uint32_t>(s_Config.FramesInFlight, Application::Get().GetWindow().GetSwapChain().GetBackBufferCount());
		s_Config.FramesInFlight = glm::clamp<uint32_t>(s_Config.FramesInFlight, 1u, RendererConfig::MaxFramesInFlight);

		// Before any shader is loaded: material shaders take their bindless set layout from here.
		BindlessTextureTable::Init();
		StorageImageClear::Init();
		StagingStream::Init();

		Renderer::SetGlobalMacroInShaders("__HZ_REFLECTION_OCCLUSION_METHOD", "0");
		Renderer::SetGlobalMacroInShaders("__HZ_AO_METHOD", std::format("{}", (int)ShaderDef::GetAOMethod(true)));
		Renderer::SetGlobalMacroInShaders("__HZ_GTAO_COMPUTE_BENT_NORMALS", "0");

		// Meshlet data is only built when the GPU can consume it (VK_EXT_mesh_shader).
		MeshSource::SetBuildMeshlets(Renderer::SupportsMeshShaders());

		s_Data->m_ShaderLibrary = Ref<ShaderLibrary>::Create();
#ifndef LUX_DIST
		// Every non-Dist build compiles. In Dist only the editor does, by installing the compiler itself
		// (LuxEditorApp.cpp); the player never references it, so it never links shaderc.
		VulkanShaderCompiler::InstallAsShaderCompiler();
#endif

		// Validate before consuming: a build with no shader compiler (the Dist player; ShaderCompiler::
		// IsAvailable) cannot rebuild the SPIR-V inside a pack, so an inputs
		// difference - a source edit or a changed generated material-graph include (macros are only
		// recorded) - must stop the run rather than render programs that no longer match this build.
		// Device drift is reported, not refused: SPIR-V is portable across drivers by the Vulkan spec,
		// so another vendor is a difference to state rather than an assumed bug (Rendering.md §
		// Validation errors are bugs: the inputs class is a real bug, the device class is not
		// automatically one). Absent / truncated / empty packs are structural faults too, because
		// ShaderPack.cpp:26-35 decides a pack is loaded on the LXSP magic match alone - an empty pack
		// would otherwise report success and serve nothing. Unstamped packs are only a warning: the
		// runtime-export path (EditorLayer.cpp:398-407) has always written a bare pack, so every
		// existing package keeps working exactly as it does today. LUX_CORE_VERIFY breaks into the
		// debugger instead of throwing (Assert.h:10 __debugbreak), so a verification runner rejects
		// the launch rather than the wrongness being papered over, and the message names the fix.
		if (!s_Config.ShaderPackPath.empty())
		{
			// The stamp says which kind of pack this is, and so which include the environment uses.
			ShaderPackStamp recordedStamp;
			const bool stamped = ShaderPack::ReadStamp(s_Config.ShaderPackPath, recordedStamp);
			const ShaderPackKind kind = stamped && recordedStamp.m_Kind == "Engine" ? ShaderPackKind::Engine : ShaderPackKind::Export;
			const ShaderPackStamp environment = Renderer::CaptureShaderPackEnvironment(kind);
			const ShaderPackState state = ShaderPack::Evaluate(s_Config.ShaderPackPath, environment);
			s_PackedShaderMacros = stamped ? recordedStamp.m_Macros : std::string{};
			// A build that can compile never needs a bad pack: it skips it and compiles from source. One that
			// can't must stop, because rendering programs that no longer match the build is worse.
			bool consume = true;
			const auto refuse = [&consume](const std::string& reason)
			{
				consume = false;
				if (ShaderCompiler::IsAvailable())
					LUX_CORE_WARN_TAG("Renderer", "{} - compiling from source instead", reason);
				else
					LUX_CORE_VERIFY(false, "{}", reason);
			};
			switch (state)
			{
			case ShaderPackState::InputsChanged:
				refuse("Shader pack is older than the shader sources: rebuild the engine pack with a Debug or Release editor (Editor.exe --build-shader-pack, from the Editor folder), or export the game again");
				break;
			case ShaderPackState::EngineChanged:
				refuse(std::format("Shader pack {} was written by Lux {} and this is Lux {}: export the game again", s_Config.ShaderPackPath, recordedStamp.m_EngineVersion, environment.m_EngineVersion));
				break;
			case ShaderPackState::Unreadable:
				refuse("Shader pack is absent, truncated, or carries no programs");
				break;
			case ShaderPackState::DeviceChanged:
			{
				// Report and keep going: SPIR-V is portable by spec, and the identities are printed so a
				// vendor-specific fault can be traced to it instead of guessed at.
				LUX_CORE_WARN_TAG("Renderer", "Shader pack {} was compiled on {} (vendor {}, driver {}); this device is {} (vendor {}, driver {}) - consuming it anyway, since SPIR-V is portable by spec",
					s_Config.ShaderPackPath, recordedStamp.m_RendererName, recordedStamp.m_VendorID, recordedStamp.m_DriverVersion,
					environment.m_RendererName, environment.m_VendorID, environment.m_DriverVersion);
				break;
			}
			case ShaderPackState::NoStamp:
				// Legacy bare pack (the export path predates the sidecar): consumed without a freshness
				// check, which is the behaviour every existing package already relies on.
				LUX_CORE_WARN_TAG("Renderer", "Shader pack {} carries no freshness stamp: consumed without validation", s_Config.ShaderPackPath);
				break;
			default:
				break;
			}
			if (!consume)
				s_PackedShaderMacros.clear();
			else
			Renderer::GetShaderLibrary()->LoadShaderPack(s_Config.ShaderPackPath);
		}


		// NOTE: some shaders (compute) need to have optimization disabled because of a shaderc internal error
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/LinearSample.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/LinearSampleUInt.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/LinearSampleSRGB.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/AlphaCoverageHistogram.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/AlphaCoverageScale.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/ImGui.hlsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/ImGuiGlass.hlsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/HZB.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/LuxPBR_Static.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/LuxPBR_Transparent.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/GBuffer_Static.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/GBuffer_VirtualTexture.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/Transparent_VirtualTexture.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/DeferredLighting.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/DeferredLighting_Area.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/GBufferDebug.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/Grid.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/Particles.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/ParticleSimulate.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/GrassGenerate.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/Grass.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/GrassVisibility.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/GrassShadow.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/GrassProps.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/GrassProp.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/GrassPropVisibility.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/GrassPropShadow.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/ParticleMesh.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/ParticleRTInstances.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/ParticleShadow.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/Wireframe.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/Skybox.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/DirShadowMap.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/DirShadowMap_Masked.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/SpotShadowMap.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/SpotShadowMap_Masked.glsl");

		//SSR
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/Pre-Integration.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/PostProcessing/Pre-Convolution.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/PostProcessing/SSR.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/PostProcessing/SSR-Composite.glsl");

		// Environment compute shaders
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/EnvironmentMipFilter.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/EquirectangularToCubeMap.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/EnvironmentLuminance.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/EnvironmentIrradiance.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/AtmosphereMultiScattering.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/AtmosphereSky.glsl");

		// Post-processing
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/PostProcessing/BloomFFT.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/PostProcessing/LuminanceHistogram.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/PostProcessing/LuminanceAverage.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/PostProcessing/VisibilityResolve.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/PostProcessing/SMAA-EdgeDetection.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/PostProcessing/SMAA-WeightAndBlend.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/PostProcessing/Upscale-EASU.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/PostProcessing/Upscale-RCAS.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/PostProcessing/DOF.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/PostProcessing/SceneComposite.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/PostProcessing/HeightFog.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/Fog/VolumetricFogSunMap.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/Fog/VolumetricFogSkyMap.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/Water.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/WaterDepth.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/Fog/VolumetricFogFar.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/Fog/VolumetricFogMaterial.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/Fog/VolumetricFogScatter.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/Fog/VolumetricFogIntegrate.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/Fog/VolumetricFogApply.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/CloudNoiseBake.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/CloudShapeBake.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/CloudFluid.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/CloudLightVolume.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/CloudLightCache.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/CloudShadow.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/CloudDenoise.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/CloudReconstruct.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/VolumetricClouds.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/VolumetricCloudComposite.glsl");

		// Light-culling
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/PreDepth.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/PreDepth_Masked.glsl");
		if (Renderer::SupportsMeshShaders())
		{
			for (const char* shader : { "PreDepth_Meshlet", "GBuffer_Meshlet", "DirShadowMap_Meshlet", "DirShadowMap_Masked_Meshlet",
				"SpotShadowMap_Meshlet", "SpotShadowMap_Masked_Meshlet" })
				Renderer::GetShaderLibrary()->Load(std::format("Resources/Shaders/{}.glsl", shader));
			if (RHIDevice::SupportsFragmentStorageAtomics())
				Renderer::GetShaderLibrary()->Load("Resources/Shaders/GBuffer_VirtualTexture_Meshlet.glsl");
		}
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/MeshCulling.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/ShadowCulling.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/MergeDraws.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/SkinnedCulling.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/ClusterBuild.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/ClusterLightCulling.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/SoundwaveReverb.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/Skinning.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/SoundwaveVisibility.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/SoundwaveOpeningEndpoints.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/SoundwaveOpeningAdjacency.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/SoundwaveOpeningReflections.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/SoundwaveOpeningSearch.glsl");

		// Renderer2D Shaders
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/Renderer2D.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/Renderer2D_Line.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/Renderer2D_Circle.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/Renderer2D_Text.glsl");

		// Jump Flood Shaders
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/JumpFlood_Init.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/JumpFlood_Pass.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/JumpFlood_Composite.glsl");

		// GTAO
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/PostProcessing/GTAO.hlsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/PostProcessing/GTAO-Denoise.glsl");

		// AO
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/PostProcessing/AO-Composite.glsl");

		// Misc
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/SelectedGeometry.glsl");
		Renderer::GetShaderLibrary()->Load("Resources/Shaders/TexturePass.glsl");

		// Compile shaders
		Application::Get().GetRenderThread().Pump();

		uint32_t whiteTextureData = 0xffffffff;
		TextureSpecification spec;
		spec.DebugName = "Renderer-WhiteTexture";
		spec.Format = ImageFormat::RGBA;
		spec.Width = 1;
		spec.Height = 1;
		s_Data->WhiteTexture = Texture2D::Create(spec, Buffer(&whiteTextureData, sizeof(uint32_t)));

		constexpr uint32_t blackTextureData = 0xff000000;
		spec.DebugName = "Renderer-BlackTexture";
		s_Data->BlackTexture = Texture2D::Create(spec, Buffer(&blackTextureData, sizeof(uint32_t)));

		{
			TextureSpecification spec;
			spec.SamplerWrap = TextureWrap::Clamp;
			spec.GenerateMips = false; // a lookup table, always read at mip 0
			spec.FlipVertically = false; // the shaders read roughness along v, from the file's top row
			s_Data->BRDFLutTexture = Texture2D::Create(spec, std::filesystem::path("Resources/Renderer/BRDF_LUT.png"));
		}

		{
			TextureSpecification spec;
			spec.Format = ImageFormat::RGBA16F;
			spec.Width = LTC::TableSize;
			spec.Height = LTC::TableSize;
			spec.SamplerWrap = TextureWrap::Clamp;
			spec.GenerateMips = false; // lookup tables, always read at mip 0
			spec.FlipVertically = false;
			spec.DebugName = "Renderer-LTCMatrix";
			s_Data->LTCMatrixTexture = Texture2D::Create(spec, Buffer(LTC::LTCMatrixTable, sizeof(LTC::LTCMatrixTable)));
			spec.DebugName = "Renderer-LTCAmplitude";
			s_Data->LTCAmplitudeTexture = Texture2D::Create(spec, Buffer(LTC::LTCAmplitudeTable, sizeof(LTC::LTCAmplitudeTable)));
		}

		constexpr uint32_t blackCubeTextureData[6] = { 0xff000000, 0xff000000, 0xff000000, 0xff000000, 0xff000000, 0xff000000 };
		spec.DebugName = "Renderer-BlackCubeTexture";
		s_Data->BlackCubeTexture = TextureCube::Create(spec, Buffer(blackCubeTextureData, sizeof(blackCubeTextureData)));

		s_Data->EmptyEnvironment = Ref<Environment>::Create(s_Data->BlackCubeTexture, s_Data->BlackCubeTexture);

		s_Data->DefaultWhiteMaterial = Material::Create(Renderer::GetShaderLibrary()->Get("LuxPBR_Static"), "Renderer-DefaultWhiteMaterial");
		s_Data->DefaultWhiteMaterial->Set("u_MaterialUniforms.AlbedoColor", glm::vec3(1.0f));
		s_Data->DefaultWhiteMaterial->Set("u_MaterialUniforms.Emission", 0.0f);
		s_Data->DefaultWhiteMaterial->Set("u_MaterialUniforms.UseNormalMap", false);
		s_Data->DefaultWhiteMaterial->Set("u_MaterialUniforms.Metalness", 0.0f);
		s_Data->DefaultWhiteMaterial->Set("u_MaterialUniforms.Roughness", 0.4f);
		s_Data->DefaultWhiteMaterial->Set("u_AlbedoTexture", s_Data->WhiteTexture);
		s_Data->DefaultWhiteMaterial->Set("u_NormalTexture", s_Data->WhiteTexture);
		s_Data->DefaultWhiteMaterial->Set("u_MetalnessTexture", s_Data->WhiteTexture);
		s_Data->DefaultWhiteMaterial->Set("u_RoughnessTexture", s_Data->WhiteTexture);

		// Hilbert look-up texture! It's a 64 x 64 uint16 texture
		{
			TextureSpecification spec;
			spec.Format = ImageFormat::RED16UI;
			spec.Width = 64;
			spec.Height = 64;
			spec.SamplerWrap = TextureWrap::Clamp;
			spec.SamplerFilter = TextureFilter::Nearest;

			constexpr auto HilbertIndex = [](uint32_t posX, uint32_t posY)
				{
					uint16_t index = 0u;
					for (uint16_t curLevel = 64 / 2u; curLevel > 0u; curLevel /= 2u)
					{
						const uint16_t regionX = (posX & curLevel) > 0u;
						const uint16_t regionY = (posY & curLevel) > 0u;
						index += curLevel * curLevel * ((3u * regionX) ^ regionY);
						if (regionY == 0u)
						{
							if (regionX == 1u)
							{
								posX = uint16_t((64 - 1u)) - posX;
								posY = uint16_t((64 - 1u)) - posY;
							}

							std::swap(posX, posY);
						}
					}
					return index;
				};

			uint16_t* data = new uint16_t[(size_t)(64 * 64)];
			for (int x = 0; x < 64; x++)
			{
				for (int y = 0; y < 64; y++)
				{
					const uint16_t r2index = HilbertIndex(x, y);
					LUX_CORE_ASSERT(r2index < 65536);
					data[x + 64 * y] = r2index;
				}
			}
			s_Data->HilbertLut = Texture2D::Create(spec, Buffer(data, 1));
			delete[] data;

		}

		Utils::DumpGPUInfo();

		// Create fullscreen quad
		float x = -1;
		float y = -1;
		float width = 2, height = 2;
		struct QuadVertex
		{
			glm::vec3 Position;
			glm::vec2 TexCoord;
		};

		std::array<QuadVertex, 4> quadVertexData;

		quadVertexData[0].Position = glm::vec3(x, y, 0.0f);
		quadVertexData[0].TexCoord = glm::vec2(0, 1);

		quadVertexData[1].Position = glm::vec3(x + width, y, 0.0f);
		quadVertexData[1].TexCoord = glm::vec2(1, 1);

		quadVertexData[2].Position = glm::vec3(x + width, y + height, 0.0f);
		quadVertexData[2].TexCoord = glm::vec2(1, 0);

		quadVertexData[3].Position = glm::vec3(x, y + height, 0.0f);
		quadVertexData[3].TexCoord = glm::vec2(0, 0);

		s_RendererData->QuadVertexBuffer = VertexBuffer::Create(Buffer(quadVertexData.data(), quadVertexData.size() * sizeof(QuadVertex)));

		std::array<uint32_t, 6> indices = { 0, 1, 2, 2, 3, 0, };
		s_RendererData->QuadIndexBuffer = IndexBuffer::Create(Buffer{ indices.data(), indices.size() * sizeof(uint32_t) });

		s_RendererData->BRDFLut = Renderer::GetBRDFLutTexture();
	}

	void Renderer::Shutdown()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		// A background shader compile cannot be cancelled: wait for it before anything it could read goes.
		if (ShaderCompiler::IsAvailable() && ShaderCompiler::Get().DrainRecompiles)
			ShaderCompiler::Get().DrainRecompiles();
		s_GlobalShaderInfo.PermutationCache.SaveToFile(s_ShaderPermutationCachePath);
		BindlessTextureTable::Shutdown();
		StorageImageClear::Shutdown();

		{
			std::scoped_lock lock(s_ShaderDependenciesMutex);
			s_ShaderDependencies.clear();
		}

		{
			// Release the cached mip-gen compute pipelines before device teardown
			// (their deferred frees are drained by the release queues below).
			std::scoped_lock lock(s_MipGenPipelineCacheMutex);
			s_MipGenPipelineCache.clear();
		}

		{
			std::scoped_lock lock(s_EnvironmentPassesMutex);
			s_EnvironmentPasses.clear();
		}

		// File-scope texture caches outlive the device unless released here; the CRT would otherwise
		// destroy them at exit and call into an already-destroyed VkDevice (shutdown AV in the driver).
		MaterialAsset::ReleaseSharedResources();

		// Wait for device to become idle before cleanup.
		if (RHIDevice::IsInitialized())
			RHIDevice::API().DeviceWaitIdle(&RHIDevice::Get());

		// Execute any batched uploads still pending, then release the batch. Its command buffers and
		// staging memory are released with the deletion queue below, once the GPU is idle again.
		FlushResourceUploads();
		delete s_ResourceUploadBatch;
		s_ResourceUploadBatch = nullptr;


		if (ShaderCompiler::IsAvailable())
			ShaderCompiler::Get().ClearUniformBuffers();
		delete s_RendererData;
		// END

		delete s_Data;

		// The render thread has already stopped during application shutdown. Drain any
		// resource-free commands queued by destructors on the main thread, then run the per-frame
		// release queue (everything is idle once the device is). A release can drop the last Ref to
		// further GPU objects, whose frees land in the command queues again: a BindlessTextureTable's
		// frame tables hold the white texture and every material texture. Repeat until nothing is
		// left, or those textures outlive the device.
		auto commandsPending = []()
		{
			for (uint32_t i = 0; i < s_RenderCommandQueueCount; i++)
			{
				if (s_CommandQueue[i] && !s_CommandQueue[i]->IsEmpty())
					return true;
			}
			return false;
		};
		do
		{
			for (uint32_t i = 0; i < s_RenderCommandQueueCount; i++)
			{
				if (s_CommandQueue[i])
					s_CommandQueue[i]->Execute();
			}

			if (RHIDevice::IsInitialized())
				RHIDevice::API().DeviceWaitIdle(&RHIDevice::Get());
			s_ResourceFreeQueue.DrainAll();
		} while (commandsPending() || s_ResourceFreeQueue.GetPendingCount() > 0);
		StagingStream::Shutdown();

		delete s_CommandQueue[0];
		delete s_CommandQueue[1];
		s_CommandQueue[0] = s_CommandQueue[1] = nullptr;
		s_ShutDown.store(true, std::memory_order_release);
	}

	bool Renderer::IsShutDown()
	{
		return s_ShutDown.load(std::memory_order_acquire);
	}

	Ref<ShaderLibrary> Renderer::GetShaderLibrary()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		return s_Data->m_ShaderLibrary;
	}

	uint32_t Renderer::ReloadShaders(bool forceCompile)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		if (!s_Data || !s_Data->m_ShaderLibrary)
			return 0;

		uint32_t reloadedCount = 0;
		for (auto& [name, shader] : s_Data->m_ShaderLibrary->GetShaders())
		{
			if (!shader)
				continue;

			shader->Reload(forceCompile);
			reloadedCount++;
		}

		return reloadedCount;
	}

	uint32_t Renderer::WarmUpShaderPipelines()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		std::vector<WeakRef<Pipeline>> graphicsPipelines;
		std::vector<WeakRef<PipelineCompute>> computePipelines;
		{
			std::scoped_lock lock(s_ShaderDependenciesMutex);
			for (auto& [hash, dependencies] : s_ShaderDependencies)
			{
				PruneDeadDependencies(dependencies.Pipelines);
				PruneDeadDependencies(dependencies.ComputePipelines);
				graphicsPipelines.insert(graphicsPipelines.end(), dependencies.Pipelines.begin(), dependencies.Pipelines.end());
				computePipelines.insert(computePipelines.end(), dependencies.ComputePipelines.begin(), dependencies.ComputePipelines.end());
			}
		}

		uint32_t warmedCount = 0;
		for (auto& pipeline : graphicsPipelines)
		{
			Ref<Pipeline> strong = pipeline.Lock();
			if (!strong)
				continue;

			strong->Invalidate();
			warmedCount++;
		}

		for (auto& computePipeline : computePipelines)
		{
			Ref<PipelineCompute> strong = computePipeline.Lock();
			if (!strong)
				continue;

			strong->CreatePipeline();
			warmedCount++;
		}

		return warmedCount;
	}

	void Renderer::RenderThreadFunc(RenderThread* renderThread)
	{
		LUX_PROFILE_THREAD("Render Thread");

		while (renderThread->IsRunning())
		{
			WaitAndRender(renderThread);
		}
	}

	void Renderer::WaitAndRender(RenderThread* renderThread)
	{
		LUX_PROFILE_FUNC("Renderer::WaitAndRender");
		auto& performanceTimers = Application::Get().m_PerformanceTimers;

		// Wait for kick, then set render thread to busy
		{
			LUX_PROFILE_SCOPE("Wait");
			Timer waitTimer;
			renderThread->WaitAndSet(RenderThread::State::Kick, RenderThread::State::Busy);
			performanceTimers.RenderThreadWaitTime = waitTimer.ElapsedMillis();
		}

		Timer workTimer;
		s_CommandQueue[GetRenderQueueIndex()]->Execute();

		// Rendering has completed, set state to idle
		renderThread->Set(RenderThread::State::Idle);

		performanceTimers.RenderThreadWorkTime = workTimer.ElapsedMillis();
	}

	void Renderer::SwapQueues()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		s_RenderCommandQueueSubmissionIndex = (s_RenderCommandQueueSubmissionIndex + 1) % s_RenderCommandQueueCount;
	}

	void Renderer::SubmitBackgroundThreadWork(std::function<void()>&& func)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		std::scoped_lock lock(s_BackgroundThreadSubmitMutex);
		s_BackgroundThreadSubmitQueue.push_back(std::move(func));
	}

	void Renderer::ExecuteBackgroundThreadSubmits()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		LUX_CORE_ASSERT(Application::IsMainThread(), "ExecuteBackgroundThreadSubmits must run on the main thread");

		std::vector<std::function<void()>> pending;
		{
			std::scoped_lock lock(s_BackgroundThreadSubmitMutex);
			if (s_BackgroundThreadSubmitQueue.empty())
				return;
			pending.swap(s_BackgroundThreadSubmitQueue);
		}

		// Now on the main thread: replay through the normal lock-free submission path.
		for (auto& func : pending)
			Submit(std::move(func));
	}

	// ── Batched resource uploads ─────────────────────────────────────────────
	// One shared command list accumulates initial-data uploads from any thread;
	// FlushResourceUploads submits it once. See the declaration in Renderer.h for
	// the ordering guarantee (flush runs before every RenderCommandBuffer submit).

	bool Renderer::UseAsyncTransferQueue()
	{
		if (!s_AsyncTransferEnabled.load(std::memory_order_relaxed))
			return false;
		return HasDedicatedTransferQueue();
	}

	bool Renderer::HasDedicatedTransferQueue()
	{
		// RHIDevice has a copy queue only when the device has a dedicated transfer family.
		return RHIDevice::IsInitialized() && RHIDevice::GetQueue(GPUQueue::Copy);
	}

	void Renderer::SetAsyncTransferQueueEnabled(bool enabled)
	{
		s_AsyncTransferEnabled.store(enabled, std::memory_order_relaxed);
	}

	bool Renderer::IsAsyncTransferQueueEnabled()
	{
		return s_AsyncTransferEnabled.load(std::memory_order_relaxed);
	}

	void Renderer::RecordResourceUpload(const std::function<void(UploadContext&)>& record)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		std::scoped_lock lock(s_ResourceUploadMutex);
		if (!s_ResourceUploadBatch)
			s_ResourceUploadBatch = lnew ResourceUploadBatch();
		ResourceUploadBatch& batch = *s_ResourceUploadBatch;

		if (!s_ResourceUploadOpen)
		{
			// The queue is chosen per batch, so a live toggle of async transfer applies from the
			// next one.
			if (UseAsyncTransferQueue())
			{
				if (!batch.CopyCommandBuffers)
					batch.CopyCommandBuffers = CreateScope<CommandBufferPool>(GPUQueue::Copy, 1, "Upload batch (copy)");
				batch.Pool = batch.CopyCommandBuffers.get();
			}
			else
			{
				batch.Pool = &batch.GraphicsCommandBuffers;
			}

			// Null, logged by the pool, when NRI fails: the batch then records nothing.
			batch.CommandBuffer = batch.Pool->Begin();
			batch.Emitter.SetCommandBuffer(batch.CommandBuffer);
			batch.Emitter.SetQueue(batch.Pool->GetQueue());
			batch.Tracker.Begin(&batch.Emitter);
			s_ResourceUploadOpen = true;
		}

		if (!batch.CommandBuffer)
			return;

		UploadContext context(*batch.CommandBuffer, batch.Tracker, batch.Emitter, batch.Staging);
		record(context);
	}

	void Renderer::FlushResourceUploads()
	{
		std::scoped_lock lock(s_ResourceUploadMutex);
		if (!s_ResourceUploadOpen)
			return;

		LUX_PROFILE_SCOPE("Renderer::FlushResourceUploads");
		ResourceUploadBatch& batch = *s_ResourceUploadBatch;
		s_ResourceUploadOpen = false;
		// Every uploaded resource goes back to its resting state, where the command buffers that
		// read it start.
		batch.Tracker.End();
		batch.Emitter.SetCommandBuffer(nullptr);
		nri::CommandBuffer* commandBuffer = std::exchange(batch.CommandBuffer, nullptr);
		if (!commandBuffer || !batch.Pool->End(*commandBuffer))
			return;

		const GPUQueue queue = batch.Pool->GetQueue();
		RHIQueueTimeline::Submission submission;
		submission.CommandBuffers = { &commandBuffer, 1 };
		// Waits added for the queue belong to the command buffer this flush runs ahead of.
		submission.TakesAddedWaits = false;
		const uint64_t value = RHIQueueTimeline::Submit(queue, submission);
		if (value)
			batch.Pool->MarkSubmitted(*commandBuffer, value);

		// On the transfer queue, consumers (graphics/compute) wait for this value before reading
		// the uploaded resources — see RenderCommandBuffer::RT_Submit. On the graphics queue,
		// submission order is enough.
		if (queue == GPUQueue::Copy && value)
			s_LastUploadInstance.store(value, std::memory_order_release);

		// The submission is on the queue: the staging memory comes back once this frame retires.
		batch.Staging.Retire();
	}

	bool Renderer::ConsumePendingUpload(GPUQueue consumingQueue, uint64_t& outInstance)
	{
		const uint64_t last = s_LastUploadInstance.load(std::memory_order_acquire);
		if (last == 0)
			return false; // no async upload has been submitted (or fallback mode)

		auto& waited = s_QueueWaitedUploadInstance[(size_t)consumingQueue];
		if (waited.load(std::memory_order_relaxed) >= last)
			return false; // this queue already waits for this upload (or a newer one)

		waited.store(last, std::memory_order_relaxed);
		outInstance = last;
		return true;
	}

	uint32_t Renderer::GetRenderQueueIndex()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		return (s_RenderCommandQueueSubmissionIndex + 1) % s_RenderCommandQueueCount;
	}

	uint32_t Renderer::GetRenderQueueSubmissionIndex()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		return s_RenderCommandQueueSubmissionIndex;
	}

	void Renderer::BeginRenderPass(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<RenderPass> renderPass, bool explicitClear)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		Renderer::Submit([renderCommandBuffer, renderPass, explicitClear]() mutable
			{
				renderCommandBuffer->RT_BeginMarker(renderPass->GetSpecification().DebugName);

				Ref<Framebuffer> framebuffer = renderPass->GetSpecification().Pipeline->GetSpecification().TargetFramebuffer;
				const FramebufferSpecification& framebufferSpec = framebuffer->GetSpecification();
				const auto& attachmentSpecs = framebufferSpec.Attachments.Attachments;

				// Per-attachment LoadOp wins over the framebuffer-wide setting, so one attachment
				// can keep its contents (e.g. a shared image another pass already wrote) while
				// the rest clear. Depth is the last attachment, so color index i is attachments[i].
				const uint32_t colorAttachmentCount = static_cast<uint32_t>(framebuffer->GetColorAttachmentCount());
				std::array<bool, MaxRenderTargets> clearColor = {};
				for (uint32_t i = 0; i < colorAttachmentCount && i < clearColor.size(); i++)
				{
					const AttachmentLoadOp loadOp = i < attachmentSpecs.size() ? attachmentSpecs[i].LoadOp : AttachmentLoadOp::Inherit;
					clearColor[i] = loadOp == AttachmentLoadOp::Clear
						|| (loadOp == AttachmentLoadOp::Inherit && (explicitClear || framebufferSpec.ClearColorOnLoad));
				}
				const bool clearDepth = framebuffer->HasDepthAttachment() && (explicitClear || framebufferSpec.ClearDepthOnLoad);

				// The clears are the pass's load ops.
				renderPass->Prepare();
				RT_BeginRenderPass(*renderCommandBuffer, *renderPass, clearColor, clearDepth);
			});
	}

	void Renderer::SwitchRenderPassPipeline(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<RenderPass> renderPass, Ref<Pipeline> pipeline)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		Renderer::Submit([renderCommandBuffer, renderPass, pipeline]() mutable
			{
				renderPass->Prepare();
				RT_SwitchRenderPassPipeline(*renderCommandBuffer, *renderPass, pipeline.Raw());
			});
	}

	void Renderer::SetFragmentShadingRate(Ref<RenderCommandBuffer> renderCommandBuffer, FragmentShadingRate rate)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		LUX_CORE_VERIFY(renderCommandBuffer);

		// Inside a render pass only: every pass begins at 1x1, as NVRHI's did.
		Renderer::Submit([renderCommandBuffer, rate]() mutable
		{
			if (renderCommandBuffer->RT_InNRIRenderPass())
				renderCommandBuffer->RT_SetNRIShadingRate(MakeFragmentShadingRate(rate));
		});
	}

	void Renderer::EndRenderPass(Ref<RenderCommandBuffer> renderCommandBuffer)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		Renderer::Submit([renderCommandBuffer]() mutable
			{
				renderCommandBuffer->RT_EndNRIRenderPass();
				renderCommandBuffer->RT_EndMarker();
			});
	}

	// Viewport and scissor apply inside a render pass only: every pass begins with the full
	// framebuffer, as NVRHI's did.
	void Renderer::SetViewport(Ref<RenderCommandBuffer> renderCommandBuffer, uint32_t x, uint32_t y, uint32_t width, uint32_t height)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		Renderer::Submit([renderCommandBuffer, x, y, width, height]() mutable
			{
				if (renderCommandBuffer->RT_InNRIRenderPass())
				{
					renderCommandBuffer->RT_SetNRIViewport({ static_cast<float>(x), static_cast<float>(y), static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f, false });
				}
			});
	}

	void Renderer::SetScissor(Ref<RenderCommandBuffer> renderCommandBuffer, uint32_t x, uint32_t y, uint32_t width, uint32_t height)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		Renderer::Submit([renderCommandBuffer, x, y, width, height]() mutable
			{
				if (renderCommandBuffer->RT_InNRIRenderPass())
				{
					renderCommandBuffer->RT_SetNRIScissor({ static_cast<int16_t>(x), static_cast<int16_t>(y), static_cast<nri::Dim_t>(width), static_cast<nri::Dim_t>(height) });
				}
			});
	}

	void Renderer::BeginComputePass(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<ComputePass> computePass)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		LUX_CORE_ASSERT(computePass, "ComputePass cannot be null!");

		Renderer::Submit([renderCommandBuffer, computePass]() mutable
			{
				renderCommandBuffer->RT_BeginMarker(computePass->GetSpecification().DebugName);
				computePass->Prepare();
			});
	}

	void Renderer::EndComputePass(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<ComputePass> computePass)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		Renderer::Submit([renderCommandBuffer, computePass]() mutable
			{
				renderCommandBuffer->RT_EndMarker();
			});
	}
	void Renderer::DispatchCompute(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<ComputePass> computePass, Ref<Material> material, const glm::uvec3& workGroups, Buffer constants)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		Buffer pushConstantBuffer;
		if (constants)
			pushConstantBuffer = Buffer::Copy(constants);

		Renderer::Submit([renderCommandBuffer, computePass, material, workGroups, pushConstantBuffer]() mutable
			{
				RT_RecordDispatch(*renderCommandBuffer, *computePass, material.Raw(), workGroups, pushConstantBuffer);
				pushConstantBuffer.Release();
			});
	}

	void Renderer::DispatchComputeIndirect(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<ComputePass> computePass, Ref<StorageBufferSet> arguments, uint64_t offset, Buffer constants)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		Buffer pushConstantBuffer;
		if (constants)
			pushConstantBuffer = Buffer::Copy(constants);

		Renderer::Submit([renderCommandBuffer, computePass, arguments, offset, pushConstantBuffer]() mutable
			{
				Ref<StorageBuffer> buffer = arguments->RT_Get();
				if (buffer && buffer->GetRHIBuffer())
					RT_RecordDispatch(*renderCommandBuffer, *computePass, nullptr, {}, pushConstantBuffer, false, buffer.Raw(), offset);
				pushConstantBuffer.Release();
			});
	}

	void Renderer::BeginGPUPerfMarker(Ref<RenderCommandBuffer> renderCommandBuffer, std::string_view label, const glm::vec4& markerColor)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		constexpr size_t inlineCapacity = 32;
		if (label.size() < inlineCapacity)
		{
			std::array<char, inlineCapacity> copy{};
			if (!label.empty())
				std::memcpy(copy.data(), label.data(), label.size());
			Renderer::Submit([renderCommandBuffer, copy, size = label.size()]() mutable
				{
					renderCommandBuffer->RT_BeginMarker(copy.data(), size);
					renderCommandBuffer->RT_BeginTimerQuery(std::string_view(copy.data(), size));
				});
			return;
		}

		Renderer::Submit([renderCommandBuffer, copy = std::string(label)]() mutable
			{
				renderCommandBuffer->RT_BeginMarker(copy);
				renderCommandBuffer->RT_BeginTimerQuery(copy);
			});
	}

	void Renderer::EndGPUPerfMarker(Ref<RenderCommandBuffer> renderCommandBuffer)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		Renderer::Submit([renderCommandBuffer]() mutable
			{
				renderCommandBuffer->RT_EndTimerQuery();
				renderCommandBuffer->RT_EndMarker();
			});
	}

	void Renderer::RT_BeginGPUPerfMarker(Ref<RenderCommandBuffer> renderCommandBuffer, const std::string& label, const glm::vec4& markerColor)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		renderCommandBuffer->RT_BeginMarker(label);
		renderCommandBuffer->RT_BeginTimerQuery(label);
	}

	void Renderer::RT_BeginGPUPerfMarker(Ref<RenderCommandBuffer> renderCommandBuffer, const char* label, const glm::vec4& markerColor)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		const std::string_view name(label);
		renderCommandBuffer->RT_BeginMarker(label, name.size());
		renderCommandBuffer->RT_BeginTimerQuery(name);
	}

	void Renderer::RT_EndGPUPerfMarker(Ref<RenderCommandBuffer> renderCommandBuffer)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		renderCommandBuffer->RT_EndTimerQuery();
		renderCommandBuffer->RT_EndMarker();
	}

	void Renderer::BeginFrame()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		s_Data->DrawInstanceCount = 0;
		s_Data->DrawCallCount = 0;
	}

	void Renderer::EndFrame()
	{
		LUX_PROFILE_FUNCTION_AUTO;

	}
	/*
	void Renderer::SetSceneEnvironment(Ref<SceneRenderer> sceneRenderer, Ref<Environment> environment, Ref<Image2D> shadow, Ref<Image2D> spotShadow)
	{
		LUX_PROFILE_FUNCTION_AUTO;

	}*/

	namespace
	{
		Ref<ComputePass> GetEnvironmentPass(const std::string& shaderName)
		{
			std::scoped_lock lock(s_EnvironmentPassesMutex);
			Ref<ComputePass>& pass = s_EnvironmentPasses[shaderName];
			if (!pass)
			{
				ComputePassSpecification spec;
				spec.Pipeline = PipelineCompute::Create(Renderer::GetShaderLibrary()->Get(shaderName));
				spec.DebugName = shaderName;
				pass = ComputePass::Create(spec);
				pass->SetInput("r_DefaultSampler", Renderer::GetDefaultSampler());
				pass->SetInput("r_PointSampler", Renderer::GetPointSampler());
				pass->SetInput("r_LinearSampler", Renderer::GetClampSampler());
			}
			return pass;
		}

		void RunEnvironmentPass(const Ref<ComputePass>& pass, const Ref<Material>& material, const glm::uvec3& workGroups, Buffer constants = {})
		{
			Ref<RenderCommandBuffer> commandBuffer = RenderCommandBuffer::Create(1, pass->GetSpecification().DebugName + "-Compute");
			commandBuffer->Begin();
			Renderer::BeginComputePass(commandBuffer, pass);
			Renderer::DispatchCompute(commandBuffer, pass, material, workGroups, constants);
			Renderer::EndComputePass(commandBuffer, pass);
			commandBuffer->End();
			commandBuffer->Submit();
		}

		// Fills every mip of `filtered` below 0 with `source` convolved for that mip's roughness (specular image-based
		// lighting). `source` needs its box-filtered mips; both cubes have the same size.
		void FilterEnvironmentMips(const Ref<TextureCube>& source, const Ref<TextureCube>& filtered, uint32_t samples)
		{
			Ref<ComputePass> pass = GetEnvironmentPass("EnvironmentMipFilter");
			Ref<RenderCommandBuffer> commandBuffer = RenderCommandBuffer::Create(1, "EnvironmentMipFilter-Compute");
			commandBuffer->Begin();
			Renderer::BeginComputePass(commandBuffer, pass);

			const uint32_t mipCount = filtered->GetMipLevelCount();
			const float deltaRoughness = 1.0f / glm::max(static_cast<float>(mipCount) - 1.0f, 1.0f);
			for (uint32_t mip = 1; mip < mipCount; mip++)
			{
				ImageViewSpecification outputViewSpec;
				outputViewSpec.Image = filtered->GetImage();
				outputViewSpec.Mip = mip;
				outputViewSpec.MipCount = 1;
				outputViewSpec.Layer = 0;
				outputViewSpec.LayerCount = 6;
				outputViewSpec.Dimension = TextureDimension::TextureCube;
				outputViewSpec.DebugName = std::format("EnvMipFilter-Output-Mip{}", mip);

				Ref<Material> material = Material::Create(pass->GetShader());
				material->Set("outputTexture", ImageView::Create(outputViewSpec));
				material->Set("inputTexture", source);

				struct
				{
					float Roughness;
					uint32_t Samples;
				} constants{ static_cast<float>(mip) * deltaRoughness, samples };

				// EnvironmentMipFilter.glsl: 32x32 threads per group.
				const uint32_t groups = glm::max(1u, (filtered->GetWidth() >> mip) / 32);
				Renderer::DispatchCompute(commandBuffer, pass, material, { groups, groups, 6 }, Buffer(&constants, sizeof(constants)));

				Renderer::Submit([commandBuffer]() mutable
					{
						commandBuffer->RT_CommitBarriers();
					});
			}

			Renderer::EndComputePass(commandBuffer, pass);
			commandBuffer->End();
			commandBuffer->Submit();
		}

		// `source` needs box-filtered mips, not the roughness-filtered ones: the light of the whole hemisphere is summed
		// from one of them.
		Ref<TextureCube> CreateEnvironmentIrradianceMap(const Ref<TextureCube>& source, const char* debugName)
		{
			constexpr uint32_t irradianceMapSize = 32;
			constexpr uint32_t sourceFaceSize = 32;

			TextureSpecification irradianceSpec;
			irradianceSpec.DebugName = debugName;
			irradianceSpec.Format = ImageFormat::RGBA32F;
			irradianceSpec.Width = irradianceMapSize;
			irradianceSpec.Height = irradianceMapSize;
			irradianceSpec.Storage = true;
			Ref<TextureCube> irradianceMap = TextureCube::Create(irradianceSpec);

			Ref<ComputePass> pass = GetEnvironmentPass("EnvironmentIrradiance");
			Ref<Material> material = Material::Create(pass->GetShader());
			material->Set("o_IrradianceMap", irradianceMap);
			material->Set("u_RadianceMap", source);

			uint32_t sourceMip = 0;
			while ((source->GetWidth() >> sourceMip) > sourceFaceSize && sourceMip + 1 < source->GetMipLevelCount())
				sourceMip++;

			// EnvironmentIrradiance.glsl: 8x8 threads per group.
			RunEnvironmentPass(pass, material, { irradianceMapSize / 8, irradianceMapSize / 8, 6 }, Buffer(&sourceMip, sizeof(sourceMip)));

			irradianceMap->GenerateMips();
			return irradianceMap;
		}
	}

	std::pair<Ref<TextureCube>, Ref<TextureCube>> Renderer::CreateEnvironmentMap(const std::string& filepath)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		if (!Renderer::GetConfig().ComputeEnvironmentMaps)
			return { Renderer::GetBlackCubeTexture(), Renderer::GetBlackCubeTexture() };

		// Load the HDR equirectangular texture
		TextureSpecification equirectSpec;
		equirectSpec.DebugName = "EnvEquirect";
		equirectSpec.FlipVertically = false;
		Ref<Texture2D> envEquirect = Texture2D::Create(equirectSpec, filepath);
		if (!envEquirect || !envEquirect->Loaded())
		{
			LUX_CORE_ERROR("Failed to load environment map: {}", filepath);
			return { Renderer::GetBlackCubeTexture(), Renderer::GetBlackCubeTexture() };
		}
		LUX_CORE_ASSERT(envEquirect->GetFormat() == ImageFormat::RGBA32F, "Environment texture is not HDR!");

		return CreateEnvironmentMap(envEquirect);
	}

	std::pair<Ref<TextureCube>, Ref<TextureCube>> Renderer::CreateEnvironmentMap(Ref<Texture2D> envEquirect)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		if (!Renderer::GetConfig().ComputeEnvironmentMaps)
			return { Renderer::GetBlackCubeTexture(), Renderer::GetBlackCubeTexture() };

		if (!envEquirect || !envEquirect->Loaded())
		{
			LUX_CORE_ERROR("Failed to load environment map from packed texture data");
			return { Renderer::GetBlackCubeTexture(), Renderer::GetBlackCubeTexture() };
		}

		if (envEquirect->GetFormat() != ImageFormat::RGBA32F)
		{
			LUX_CORE_ERROR("Environment texture is not HDR!");
			return { Renderer::GetBlackCubeTexture(), Renderer::GetBlackCubeTexture() };
		}

		// A panorama this small (a reflection probe bake is 1024x512) has no detail for a large cube, and a
		// scene holds several. A multiple of 32 for the conversion's dispatch.
		const uint32_t cubemapSize = envEquirect->GetWidth() <= 1024
			? glm::min(Renderer::GetConfig().EnvironmentMapResolution, 256u)
			: Renderer::GetConfig().EnvironmentMapResolution;

		// Create cubemap textures
		TextureSpecification cubemapSpec;
		cubemapSpec.Format = ImageFormat::RGBA16F;
		cubemapSpec.Width = cubemapSize;
		cubemapSpec.Height = cubemapSize;
		cubemapSpec.Storage = true;

		cubemapSpec.DebugName = "EnvUnfiltered";
		Ref<TextureCube> envUnfiltered = TextureCube::Create(cubemapSpec);

		cubemapSpec.DebugName = "EnvFiltered";
		Ref<TextureCube> envFiltered = TextureCube::Create(cubemapSpec);

		// The unfiltered cube is the source of both convolutions; mip 0 of the filtered one is what a perfect mirror reflects.
		Ref<ComputePass> equirectToCubePass = GetEnvironmentPass("EquirectangularToCubeMap");
		for (const Ref<TextureCube>& cube : { envUnfiltered, envFiltered })
		{
			Ref<Material> material = Material::Create(equirectToCubePass->GetShader());
			material->Set("o_CubeMap", cube);
			material->Set("u_EquirectangularTex", envEquirect);
			// EquirectangularToCubeMap.glsl: 32x32 threads per group.
			RunEnvironmentPass(equirectToCubePass, material, { cubemapSize / 32, cubemapSize / 32, 6 });
		}
		envUnfiltered->GenerateMips();

		constexpr uint32_t filterSamples = 1024;
		FilterEnvironmentMips(envUnfiltered, envFiltered, filterSamples);

		Ref<TextureCube> irradianceMap = CreateEnvironmentIrradianceMap(envUnfiltered, "EnvironmentIrradiance");
		if (!irradianceMap)
			return { Renderer::GetBlackCubeTexture(), Renderer::GetBlackCubeTexture() };

		return { envFiltered, irradianceMap };
	}

	Ref<Environment> Renderer::CreateSkyEnvironment(const glm::vec3& sunDirection, float turbidity, bool atmosphericSunlight)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		if (!Renderer::GetConfig().ComputeEnvironmentMaps)
			return GetEmptyEnvironment();

		// A clear sky has no detail finer than this; only photographs need the configured size.
		const uint32_t cubemapSize = glm::min(Renderer::GetConfig().EnvironmentMapResolution, 512u);

		TextureSpecification cubemapSpec;
		cubemapSpec.Format = ImageFormat::RGBA16F;
		cubemapSpec.Width = cubemapSize;
		cubemapSpec.Height = cubemapSize;
		cubemapSpec.Storage = true;
		cubemapSpec.DebugName = "SkySource";
		Ref<TextureCube> source = TextureCube::Create(cubemapSpec);
		cubemapSpec.DebugName = "SkyRadiance";
		Ref<TextureCube> radiance = TextureCube::Create(cubemapSpec);

		constexpr uint32_t multiScatteringSize = 32;
		ImageSpecification multiScatteringSpec;
		multiScatteringSpec.Format = ImageFormat::RGBA16F;
		multiScatteringSpec.Usage = ImageUsage::Storage;
		multiScatteringSpec.Width = multiScatteringSize;
		multiScatteringSpec.Height = multiScatteringSize;
		multiScatteringSpec.DebugName = "SkyMultiScattering";
		Ref<Image2D> multiScattering = Image2D::Create(multiScatteringSpec);
		multiScattering->Invalidate();

		{
			Ref<ComputePass> pass = GetEnvironmentPass("AtmosphereMultiScattering");
			Ref<Material> material = Material::Create(pass->GetShader());
			material->Set("o_MultiScattering", multiScattering);
			// AtmosphereMultiScattering.glsl: 8x8 threads per group.
			RunEnvironmentPass(pass, material, { multiScatteringSize / 8, multiScatteringSize / 8, 1 }, Buffer(&turbidity, sizeof(turbidity)));
		}

		{
			Ref<ComputePass> pass = GetEnvironmentPass("AtmosphereSky");
			Ref<Material> material = Material::Create(pass->GetShader());
			material->Set("o_Source", source);
			material->Set("o_Filtered", radiance);
			material->Set("u_MultiScattering", multiScattering);

			struct SkyConstants
			{
				glm::vec3 SunDirection;
				float Turbidity;
				float Airglow;
			};
			SkyConstants constants{ sunDirection, turbidity, atmosphericSunlight ? 0.0f : 1.0f };
			// AtmosphereSky.glsl: 8x8 threads per group.
			RunEnvironmentPass(pass, material, { cubemapSize / 8, cubemapSize / 8, 6 }, Buffer(&constants, sizeof(constants)));
		}
		source->GenerateMips();

		constexpr uint32_t filterSamples = 128;
		FilterEnvironmentMips(source, radiance, filterSamples);

		Ref<Environment> environment = Ref<Environment>::Create(radiance, CreateEnvironmentIrradianceMap(source, "SkyIrradiance"));
		environment->Sky = Environment::ClearSky{ sunDirection, turbidity, atmosphericSunlight };
		return environment;
	}

	void Renderer::RenderQuad(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<Pipeline> pipeline, Ref<Material> material, const glm::mat4& transform)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		LUX_CORE_VERIFY(renderCommandBuffer);
		LUX_CORE_VERIFY(pipeline);

		Renderer::Submit([renderCommandBuffer, pipeline, material, transform]() mutable
			{
				LUX_PROFILE_FUNC("VulkanRenderer::RenderQuad");

				const Buffer uniformStorageBuffer = material->GetUniformStorageBuffer();

				IndexedDraw draw;
				draw.MaterialSet = RT_GetMaterialDescriptorSet(pipeline->GetShader(), material.Raw());
				draw.Vertices = s_RendererData->QuadVertexBuffer.Raw();
				draw.Indices = s_RendererData->QuadIndexBuffer.Raw();
				draw.Constants = uniformStorageBuffer.Data;
				draw.ConstantsSize = static_cast<uint32_t>(uniformStorageBuffer.Size);
				draw.IndexCount = s_RendererData->QuadIndexBuffer->GetCount();
				RT_DrawIndexed(*renderCommandBuffer, draw);
			});
	}

	void Renderer::RenderGeometry(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<Pipeline> pipeline, Ref<Material> material, Ref<VertexBuffer> vertexBuffer, Ref<IndexBuffer> indexBuffer, const glm::mat4& transform, uint32_t indexCount /*= 0*/, uint32_t firstIndex /*= 0*/)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		Renderer::Submit([renderCommandBuffer, pipeline, material, vertexBuffer, indexBuffer, transform, indexCount, firstIndex]() mutable
			{
				IndexedDraw draw;
				draw.MaterialSet = RT_GetMaterialDescriptorSet(pipeline->GetShader(), material.Raw());
				draw.Vertices = vertexBuffer.Raw();
				draw.Indices = indexBuffer.Raw();
				draw.Constants = &transform;
				draw.ConstantsSize = sizeof(glm::mat4);
				draw.IndexCount = indexCount;
				draw.FirstIndex = firstIndex;
				RT_DrawIndexed(*renderCommandBuffer, draw);
			});
	}

	void Renderer::RenderInstancedGeometry(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<Pipeline> pipeline, Ref<Material> material, Ref<VertexBuffer> vertexBuffer, Ref<IndexBuffer> indexBuffer, Ref<VertexBuffer> instanceBuffer, uint32_t indexCount, uint32_t firstInstance, uint32_t instanceCount, const std::array<glm::vec4, 2>& constants)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		Renderer::Submit([renderCommandBuffer, pipeline, material, vertexBuffer, indexBuffer, instanceBuffer, indexCount, firstInstance, instanceCount, constants]() mutable
			{
				IndexedDraw draw;
				draw.MaterialSet = RT_GetMaterialDescriptorSet(pipeline->GetShader(), material.Raw());
				draw.Vertices = vertexBuffer.Raw();
				draw.Attributes = instanceBuffer.Raw();
				draw.Indices = indexBuffer.Raw();
				draw.Constants = &constants;
				draw.ConstantsSize = sizeof(constants);
				draw.IndexCount = indexCount;
				draw.InstanceCount = instanceCount;
				draw.FirstInstance = firstInstance;
				RT_DrawIndexed(*renderCommandBuffer, draw);
			});
	}

	BoundDescriptorSet Renderer::RT_GetMaterialDescriptorSet(const Ref<Shader>& pipelineShader, Material* material)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		if (!material)
			return {};

		material->Prepare();
		if (!material->IsDescriptorSetCompatible(pipelineShader, 0))
			return {};
		return material->GetDescriptorSet(Renderer::RT_GetCurrentFrameIndex());
	}

	bool Renderer::RT_BeginRenderPass(RenderCommandBuffer& renderCommandBuffer, RenderPass& renderPass, const std::array<bool, MaxRenderTargets>& clearColor, bool clearDepth)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		Ref<Pipeline> pipeline = renderPass.GetPipeline();
		Ref<Framebuffer> framebuffer = pipeline->GetSpecification().TargetFramebuffer;
		const std::string& passName = renderPass.GetSpecification().DebugName;

		// The runtime records its frame before the render thread knows whether acquire succeeded.
		const bool hasAttachments = framebuffer->HasNRIAttachments();
		if (framebuffer->GetSpecification().SwapChainTarget && !hasAttachments)
			return false;

		RenderCommandBuffer::NRIRenderPassDesc desc;
		const char* problem = !hasAttachments ? "its framebuffer has no NRI attachments"
			: framebuffer->HasStaleAttachments() ? "its framebuffer has stale attachments"
			: RT_FillNRIPassPipeline(renderPass, *pipeline, desc);

		if (problem)
		{
			ReportSkipped(pipeline.Raw(), passName, problem);
			return false;
		}

		// The framebuffer's attachments, required as render targets when the pass opens, and its clears.
		const std::vector<ClearValue>& clearValues = framebuffer->GetClearValues();
		const TextureSubresourceRange attachmentRange = framebuffer->GetAttachmentRange();
		desc.ColorAttachmentCount = static_cast<uint32_t>(framebuffer->GetColorAttachmentCount());
		for (uint32_t i = 0; i < desc.ColorAttachmentCount; i++)
		{
			const ClearColorValue& clear = clearValues[i].Color;
			desc.ColorAttachments[i] = { framebuffer->GetNRIColorAttachment(i), framebuffer->GetColorAttachmentTexture(i), attachmentRange };
			desc.ClearColor[i] = clearColor[i];
			desc.ClearColorValues[i] = { clear.float32[0], clear.float32[1], clear.float32[2], clear.float32[3] };
		}
		if (framebuffer->HasDepthAttachment())
		{
			desc.DepthAttachment = { framebuffer->GetNRIDepthAttachment(), framebuffer->GetDepthAttachmentTexture(), attachmentRange };
			desc.ClearDepth = clearDepth;
			desc.ClearDepthValue = clearValues.back().DepthStencil.Depth;
		}

		// The full-framebuffer viewport and the 1x1 shading rate every pass begins with.
		const uint32_t width = framebuffer->GetWidth();
		const uint32_t height = framebuffer->GetHeight();
		const nri::Viewport viewport = { 0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f, false };
		const nri::Rect scissor = { 0, 0, static_cast<nri::Dim_t>(width), static_cast<nri::Dim_t>(height) };
		return renderCommandBuffer.RT_BeginNRIRenderPass(desc, passName, viewport, scissor, MakeFragmentShadingRate(FragmentShadingRate::Rate1x1));
	}

	bool Renderer::RT_SwitchRenderPassPipeline(RenderCommandBuffer& renderCommandBuffer, const RenderPass& renderPass, const Pipeline* pipeline)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		Ref<Pipeline> passPipeline = renderPass.GetPipeline();
		const Pipeline& target = pipeline ? *pipeline : *passPipeline;
		LUX_CORE_ASSERT(target.GetShader() == passPipeline->GetShader(), "Pipeline '{}' does not use the shader of pass '{}'",
			target.GetSpecification().DebugName, renderPass.GetSpecification().DebugName);
		if (!renderCommandBuffer.RT_InNRIRenderPass())
			return false;

		RenderCommandBuffer::NRIRenderPassDesc desc;
		if (const char* problem = RT_FillNRIPassPipeline(renderPass, target, desc))
		{
			ReportSkipped(&target, target.GetSpecification().DebugName, problem);
			return false;
		}

		renderCommandBuffer.RT_SwitchNRIRenderPassPipeline(desc);
		return true;
	}

	bool Renderer::RT_DrawIndexed(RenderCommandBuffer& renderCommandBuffer, const IndexedDraw& draw)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		if (!renderCommandBuffer.RT_InNRIRenderPass())
			return false;

		// Set 0 belongs to the draw: its material's, or else the pass's own.
		const RenderCommandBuffer::NRIRenderPassDesc& pass = renderCommandBuffer.RT_GetNRIRenderPass();
		const bool drawSetUnbound = pass.DrawSetIndex != RHIShader::k_NoNRISet && !draw.MaterialSet.Set && !pass.DescriptorSets[pass.DrawSetIndex].Set;
		const bool haveVertices = draw.SkinnedVertices ? draw.SkinnedVertices->GetRHIBuffer() != nullptr : (draw.Vertices && draw.Vertices->GetRHIBuffer());
		const char* problem = drawSetUnbound ? "a draw leaves set 0 unbound"
			: !haveVertices || !draw.Indices || !draw.Indices->GetRHIBuffer() ? "a draw's vertex or index buffer has no NRI buffer"
			: pass.AttributeStride && (!draw.Attributes || !draw.Attributes->GetRHIBuffer()) ? "a draw has no vertex attribute buffer for a pipeline that reads one"
			: draw.IndirectArguments && !draw.IndirectArguments->GetRHIBuffer() ? "a draw's indirect arguments have no NRI buffer"
			: nullptr;
		if (problem)
		{
			ReportSkipped(pass.Pipeline, renderCommandBuffer.RT_GetNRIRenderPassName(), problem);
			return false;
		}

		RenderCommandBuffer::NRIDrawBindings bindings;
		bindings.DrawSet = draw.MaterialSet;
		bindings.VertexBuffer = draw.SkinnedVertices ? &draw.SkinnedVertices->GetBuffer() : &draw.Vertices->GetBuffer();
		bindings.VertexBufferOffset = draw.SkinnedVertices ? draw.SkinnedVertexByteOffset : 0;
		bindings.AttributeBuffer = pass.AttributeStride ? &draw.Attributes->GetBuffer() : nullptr;
		bindings.IndexBuffer = &draw.Indices->GetBuffer();
		bindings.IndexBuffer16 = draw.Indices->Is16Bit();
		bindings.IndirectArguments = draw.IndirectArguments ? &draw.IndirectArguments->GetBuffer() : nullptr;
		bindings.RootConstants = draw.Constants;
		bindings.RootConstantsSize = draw.ConstantsSize;
		nri::CommandBuffer* commandBuffer = renderCommandBuffer.RT_BeginNRIDraw(bindings);
		if (!commandBuffer)
			return false;

		const NRIInterface& api = RHIDevice::API();
		if (draw.IndirectArguments)
		{
			api.CmdDrawIndexedIndirect(*commandBuffer, *draw.IndirectArguments->GetRHIBuffer(), draw.IndirectOffset, draw.IndirectCount, sizeof(DrawIndexedIndirectCommand), nullptr, 0);
			return true;
		}

		nri::DrawIndexedDesc drawDesc = {};
		drawDesc.indexNum = draw.IndexCount;
		drawDesc.instanceNum = draw.InstanceCount;
		drawDesc.baseInstance = draw.FirstInstance;
		drawDesc.baseIndex = draw.FirstIndex;
		drawDesc.baseVertex = draw.VertexOffset;
		api.CmdDrawIndexed(*commandBuffer, drawDesc);
		return true;
	}

	bool Renderer::RT_DrawMeshTasks(RenderCommandBuffer& renderCommandBuffer, const BoundDescriptorSet& meshletSet, const void* constants, uint32_t constantsSize, const glm::uvec3& groups)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		if (!renderCommandBuffer.RT_InNRIRenderPass())
			return false;

		const RenderCommandBuffer::NRIRenderPassDesc& pass = renderCommandBuffer.RT_GetNRIRenderPass();
		const NRIInterface& api = RHIDevice::API();
		const char* problem = !api.CmdDrawMeshTasks ? "NRI has no mesh shader interface"
			: pass.DrawSetIndex == RHIShader::k_NoNRISet ? "its mesh shader has no NRI set 0"
			: !meshletSet.Set ? "a mesh has no meshlet set"
			: nullptr;
		if (problem)
		{
			ReportSkipped(pass.Pipeline, renderCommandBuffer.RT_GetNRIRenderPassName(), problem);
			return false;
		}

		RenderCommandBuffer::NRIDrawBindings bindings;
		bindings.DrawSet = meshletSet;
		bindings.RootConstants = constants;
		bindings.RootConstantsSize = constantsSize;
		nri::CommandBuffer* commandBuffer = renderCommandBuffer.RT_BeginNRIDraw(bindings);
		if (!commandBuffer)
			return false;

		api.CmdDrawMeshTasks(*commandBuffer, { groups.x, groups.y, groups.z });
		return true;
	}

	void Renderer::ClearImage(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<StorageImageClear> clear, const glm::vec4& clearColor)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		LUX_CORE_VERIFY(renderCommandBuffer);
		LUX_CORE_VERIFY(clear);

		Renderer::Submit([renderCommandBuffer, clear, clearColor]() mutable
			{
				renderCommandBuffer->RT_BeginMarker("ClearImage: " + clear->GetDebugName());
				clear->RT_Record(*renderCommandBuffer, clearColor);
				renderCommandBuffer->RT_EndMarker();
			});
	}

	void Renderer::CopyImage(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<Image2D> sourceImage, Ref<Image2D> destinationImage, uint32_t layerMask)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		LUX_CORE_VERIFY(renderCommandBuffer);
		LUX_CORE_VERIFY(sourceImage);
		LUX_CORE_VERIFY(destinationImage);

		Renderer::Submit([renderCommandBuffer, sourceImage, destinationImage, layerMask]() mutable
		{
			const ImageInfo& source = sourceImage->GetImageInfo();
			const ImageInfo& destination = destinationImage->GetImageInfo();
			if (!source.RHITexture || !destination.RHITexture)
				return;

			const uint32_t copyWidth = std::min(sourceImage->GetWidth(), destinationImage->GetWidth());
			const uint32_t copyHeight = std::min(sourceImage->GetHeight(), destinationImage->GetHeight());
			if (copyWidth == 0 || copyHeight == 0)
				return;

			const uint32_t sourceLayerCount = glm::max(1u, sourceImage->GetSpecification().Layers);
			const uint32_t destinationLayerCount = glm::max(1u, destinationImage->GetSpecification().Layers);
			const uint32_t copyLayerCount = glm::min(sourceLayerCount, destinationLayerCount);

			const TextureSubresourceRange layers{ 0, 1, 0, copyLayerCount };
			renderCommandBuffer->RT_RequireTextureState(source.Tracked, layers, ResourceState::CopySource);
			renderCommandBuffer->RT_RequireTextureState(destination.Tracked, layers, ResourceState::CopyDest);
			nri::CommandBuffer* commandBuffer = renderCommandBuffer->RT_BeginNRITransfer();
			if (!commandBuffer)
				return;

			const NRIInterface& api = RHIDevice::API();
			for (uint32_t layer = 0; layer < copyLayerCount; layer++)
			{
				if (layer < 32 && (layerMask & (1u << layer)) == 0)
					continue;
				nri::TextureRegionDesc region = {};
				region.width = static_cast<nri::Dim_t>(copyWidth);
				region.height = static_cast<nri::Dim_t>(copyHeight);
				region.depth = 1;
				region.layerOffset = static_cast<nri::Dim_t>(layer);
				region.planes = nri::PlaneBits::ALL;
				api.CmdCopyTexture(*commandBuffer, *destination.RHITexture, &region, *source.RHITexture, &region);
			}
			renderCommandBuffer->RT_EndNRISegment();
		});
	}

	void Renderer::RT_DispatchCompute(RenderCommandBuffer& renderCommandBuffer, const ComputePass& computePass, const glm::uvec3& workGroups, const Buffer& constants)
	{
		RT_RecordDispatch(renderCommandBuffer, computePass, nullptr, workGroups, constants);
	}

	void Renderer::RT_DispatchRays(RenderCommandBuffer& renderCommandBuffer, const ComputePass& rayPass, const glm::uvec3& dimensions, const Buffer& constants)
	{
		RT_RecordDispatch(renderCommandBuffer, rayPass, nullptr, dimensions, constants, true);
	}

	void Renderer::RT_CopyImage(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<Image2D> sourceImage, Ref<Image2D> destinationImage)
	{
		const ImageInfo& source = sourceImage->GetImageInfo();
		const ImageInfo& destination = destinationImage->GetImageInfo();
		if (!source.RHITexture || !destination.RHITexture)
			return;

		const uint32_t copyWidth = std::min(sourceImage->GetWidth(), destinationImage->GetWidth());
		const uint32_t copyHeight = std::min(sourceImage->GetHeight(), destinationImage->GetHeight());
		if (copyWidth == 0 || copyHeight == 0)
			return;

		const TextureSubresourceRange layers{ 0, 1, 0, 1 };
		renderCommandBuffer->RT_RequireTextureState(source.Tracked, layers, ResourceState::CopySource);
		renderCommandBuffer->RT_RequireTextureState(destination.Tracked, layers, ResourceState::CopyDest);
		nri::CommandBuffer* commandBuffer = renderCommandBuffer->RT_BeginNRITransfer();
		if (!commandBuffer)
			return;

		nri::TextureRegionDesc region = {};
		region.width = static_cast<nri::Dim_t>(copyWidth);
		region.height = static_cast<nri::Dim_t>(copyHeight);
		region.depth = 1;
		region.planes = nri::PlaneBits::ALL;
		RHIDevice::API().CmdCopyTexture(*commandBuffer, *destination.RHITexture, &region, *source.RHITexture, &region);
		renderCommandBuffer->RT_EndNRISegment();
	}

	void Renderer::BlitImage(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<Image2D> sourceImage, Ref<Image2D> destinationImage)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		//s_RendererAPI->BlitImage(renderCommandBuffer, sourceImage, destinationImage);
	}

	void Renderer::SubmitFullscreenQuad(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<Pipeline> pipeline, Ref<Material> material)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		LUX_CORE_VERIFY(renderCommandBuffer);
		LUX_CORE_VERIFY(pipeline);

		Renderer::Submit([renderCommandBuffer, pipeline, material]() mutable
			{
				LUX_PROFILE_FUNC("VulkanRenderer::SubmitFullscreenQuad");

				if (material)
					RT_SubmitFullscreenQuad(*renderCommandBuffer, *pipeline, *material);
			});
	}

	void Renderer::RT_SubmitFullscreenQuad(RenderCommandBuffer& renderCommandBuffer, const Pipeline& pipeline, Material& material)
	{
		const Buffer uniformStorageBuffer = material.GetUniformStorageBuffer();
		IndexedDraw draw;
		draw.MaterialSet = RT_GetMaterialDescriptorSet(pipeline.GetShader(), &material);
		draw.Vertices = s_RendererData->QuadVertexBuffer.Raw();
		draw.Indices = s_RendererData->QuadIndexBuffer.Raw();
		draw.Constants = uniformStorageBuffer.Data;
		draw.ConstantsSize = static_cast<uint32_t>(uniformStorageBuffer.Size);
		draw.IndexCount = s_RendererData->QuadIndexBuffer->GetCount();
		RT_DrawIndexed(renderCommandBuffer, draw);
	}

	void Renderer::SubmitFullscreenQuadWithOverrides(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<Pipeline> pipeline, Ref<Material> material, Buffer vertexShaderOverrides, Buffer fragmentShaderOverrides)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		LUX_CORE_VERIFY(renderCommandBuffer);
		LUX_CORE_VERIFY(pipeline);

		Buffer vertexPushConstantBuffer;
		if (vertexShaderOverrides)
			vertexPushConstantBuffer = Buffer::Copy(vertexShaderOverrides);

		Buffer fragmentPushConstantBuffer;
		if (fragmentShaderOverrides)
			fragmentPushConstantBuffer = Buffer::Copy(fragmentShaderOverrides);

		Renderer::Submit([renderCommandBuffer, pipeline, material, vertexPushConstantBuffer, fragmentPushConstantBuffer]() mutable
			{
				LUX_PROFILE_FUNC("VulkanRenderer::SubmitFullscreenQuadWithOverrides");

				if (material == nullptr)
				{
					vertexPushConstantBuffer.Release();
					fragmentPushConstantBuffer.Release();
					return;
				}

				// Build combined push constants: vertex overrides first, then fragment overrides
				Buffer combinedPushConstants;
				uint64_t offset = 0;

				if (vertexPushConstantBuffer || fragmentPushConstantBuffer)
				{
					uint64_t totalSize = vertexPushConstantBuffer.Size + fragmentPushConstantBuffer.Size;
					combinedPushConstants.Allocate(totalSize);

					if (vertexPushConstantBuffer)
					{
						combinedPushConstants.Write(vertexPushConstantBuffer.Data, vertexPushConstantBuffer.Size, offset);
						offset += vertexPushConstantBuffer.Size;
					}

					if (fragmentPushConstantBuffer)
					{
						combinedPushConstants.Write(fragmentPushConstantBuffer.Data, fragmentPushConstantBuffer.Size, offset);
						offset += fragmentPushConstantBuffer.Size;
					}
				}

				IndexedDraw draw;
				draw.MaterialSet = RT_GetMaterialDescriptorSet(pipeline->GetShader(), material.Raw());
				draw.Vertices = s_RendererData->QuadVertexBuffer.Raw();
				draw.Indices = s_RendererData->QuadIndexBuffer.Raw();
				draw.Constants = combinedPushConstants.Data;
				draw.ConstantsSize = static_cast<uint32_t>(offset);
				draw.IndexCount = s_RendererData->QuadIndexBuffer->GetCount();
				RT_DrawIndexed(*renderCommandBuffer, draw);

				combinedPushConstants.Release();
				vertexPushConstantBuffer.Release();
				fragmentPushConstantBuffer.Release();
		});
	}

	Ref<Texture2D> Renderer::GetWhiteTexture()
	{
		return s_Data->WhiteTexture;
	}

	Ref<Texture2D> Renderer::GetBlackTexture()
	{
		return s_Data->BlackTexture;
	}

	Ref<Texture2D> Renderer::GetHilbertLut()
	{
		return s_Data->HilbertLut;
	}

	Ref<Texture2D> Renderer::GetBRDFLutTexture()
	{
		return s_Data->BRDFLutTexture;
	}

	Ref<Texture2D> Renderer::GetLTCMatrixTexture()
	{
		return s_Data->LTCMatrixTexture;
	}

	Ref<Texture2D> Renderer::GetLTCAmplitudeTexture()
	{
		return s_Data->LTCAmplitudeTexture;
	}
	
	Ref<TextureCube> Renderer::GetBlackCubeTexture()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		return s_Data->BlackCubeTexture;
	}

	Ref<Material> Renderer::GetDefaultWhiteMaterial()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		return s_Data->DefaultWhiteMaterial;
	}

	
	Ref<Environment> Renderer::GetEmptyEnvironment()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		return s_Data->EmptyEnvironment;
	}

	Ref<Environment> Renderer::GetDefaultEnvironment()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		if (!s_Data->DefaultEnvironment)
		{
			constexpr float defaultTurbidity = 2.0f;
			const glm::vec3 defaultSunDirection = Environment::SunDirectionFromAngles(0.25f, 0.9f);

			s_Data->DefaultEnvironment = CreateSkyEnvironment(defaultSunDirection, defaultTurbidity);
			if (!s_Data->DefaultEnvironment)
				s_Data->DefaultEnvironment = GetEmptyEnvironment();
		}

		return s_Data->DefaultEnvironment ? s_Data->DefaultEnvironment : GetEmptyEnvironment();
	}

	RenderCommandQueue& Renderer::GetRenderCommandQueue()
	{
		return *s_CommandQueue[s_RenderCommandQueueSubmissionIndex];
	}

	RenderCommandQueueStats Renderer::GetRenderCommandQueueStats()
	{
		if (!s_CommandQueue[0] || !s_CommandQueue[1])
			return {};

		RenderCommandQueueStats stats = s_CommandQueue[GetRenderQueueIndex()]->GetStats();
		const RenderCommandQueueStats other = s_CommandQueue[GetRenderQueueSubmissionIndex()]->GetStats();
		stats.MaxCommandCount = std::max(stats.MaxCommandCount, other.MaxCommandCount);
		stats.MaxBytes = std::max(stats.MaxBytes, other.MaxBytes);
		stats.MaxPageCount = std::max(stats.MaxPageCount, other.MaxPageCount);
		return stats;
	}

	uint32_t Renderer::RT_GetCurrentFrameIndex()
	{
		return static_cast<uint32_t>(s_RTFrameNumber % s_Config.FramesInFlight);
	}

	uint64_t Renderer::RT_GetFrameNumber()
	{
		return s_RTFrameNumber;
	}

	void Renderer::RT_EnqueueResourceFree(std::function<void()> release, size_t captureBytes)
	{
		s_ResourceFreeQueue.Enqueue(s_RTFrameNumber, std::move(release), captureBytes);
	}

	void Renderer::RT_BeginFrame()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		const uint32_t slotCount = s_Config.FramesInFlight;

		// Close the ending frame: the graphics queue's latest value covers everything submitted to
		// it while the frame was current.
		s_FrameCompletionValues[s_RTFrameNumber % slotCount] = RHIQueueTimeline::GetSubmittedValue(GPUQueue::Graphics);

		s_RTFrameNumber++;
		if (s_RTFrameNumber < slotCount)
			return;

		// This frame reuses the slot of frame N - FramesInFlight. Present() keeps at most two frames
		// on the GPU, so the wait normally returns at once; it only blocks after frames that skipped
		// Present()'s pacing.
		const uint64_t retiringFrame = s_RTFrameNumber - slotCount;
		RHIQueueTimeline::Wait(GPUQueue::Graphics, s_FrameCompletionValues[retiringFrame % slotCount]);
		// A budget, not everything: a scene change leaves thousands of releases behind (88 ms measured in one frame).
		// The rest retire over the next frames; the queue is also drained whole at shutdown.
		constexpr double k_RetireBudgetMs = 2.0;
		s_ResourceFreeQueue.RT_Retire(retiringFrame, k_RetireBudgetMs);

#ifdef LUX_DEBUG
		// Pending releases should fall back to ~0 a few frames after activity stops.
		static Timer s_PendingLogTimer;
		static size_t s_LastLoggedPending = 0;
		const size_t pending = s_ResourceFreeQueue.GetPendingCount();
		if (pending != s_LastLoggedPending && s_PendingLogTimer.Elapsed() >= 1.0f)
		{
			LUX_CORE_TRACE_TAG("Renderer", "GPU deletion queue: {} pending ({})", pending, Utils::BytesToString(s_ResourceFreeQueue.GetPendingBytes()));
			s_LastLoggedPending = pending;
			s_PendingLogTimer.Reset();
		}
#endif
	}


	const std::unordered_map<std::string, std::string>& Renderer::GetGlobalShaderMacros()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		return s_Data->GlobalShaderMacros;
	}

	RendererConfig& Renderer::GetConfig()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		return s_Config;
	}

	void Renderer::SetConfig(const RendererConfig& config)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		s_Config = config;
	}

	bool Renderer::SupportsMeshShaders()
	{
		static const bool s_Supported = RHIDevice::GetDesc().features.meshShader;
		return s_Supported;
	}

	// Main thread (Threading.md § Main): walks the shader sources and reads CPU-side renderer
	// state. The refresh action and Renderer::Init are the only callers, both on main.
	ShaderPackStamp Renderer::CaptureShaderPackEnvironment(ShaderPackKind kind)
	{
		ShaderPackStamp stamp;
		stamp.m_Kind = kind == ShaderPackKind::Engine ? "Engine" : "Export";
		// The sources and the generated material-graph include, hashed by content (ShaderPack.cpp). An
		// engine pack never depends on a project, so it is judged against the no-graph include; an export
		// is judged against the include it shipped with (the live file, written by its editor's project).
		// An export pack is judged by the engine version instead (a Dist game ships no sources), so its
		// stamp records no source identity.
		stamp.m_EngineVersion = LUX_VERSION;
		if (kind == ShaderPackKind::Engine)
			stamp.m_ShaderInputs = ShaderPack::ComputeShaderInputIdentity(MaterialGraphRegistry::GetEmptyIncludeText());
		// The macros are the other input to the SPIR-V: Renderer::Init expands the AO / GTAO /
		// reflection settings into the shader sources (Renderer.cpp:468-470) and SceneRenderer
		// re-sets them live from panel properties (SceneRenderer.cpp:1168-1172), so a session that
		// changes them must not be described by the previous pack. Sorted so the chain is byte
		// identical across launches - the stamp is compared by equality, and unordered iteration
		// would make every launch look stale.
		// Snapshot the pairs before formatting: the map is mutated while panels run, so this
		// describes the moment being stamped rather than a live view that could change mid-loop.
		std::vector<std::string> macroLines;
		macroLines.reserve(Renderer::GetGlobalShaderMacros().size());
		for (const auto& [name, value] : Renderer::GetGlobalShaderMacros())
			macroLines.push_back(name + "=" + value);
		std::ranges::sort(macroLines);
		for (const std::string& line : macroLines)
			stamp.m_Macros += line + ";";
		// The GPU identity is recorded where it is read: VulkanDevice.cpp:462-464 captures vendor
		// and driver from the single getProperties() call, so the stamp costs no second driver
		// query here.
		// A null device manager would mean Renderer::Init ran before Window::Init created the
		// device (Application.cpp:91 Window::Init -> :105 Renderer::Init), an invariant of startup:
		// stamping zeros would let a pack look current against no identity at all, so this is
		// verified rather than defaulted.
		const VulkanDevice* device = Application::Get().GetWindow().GetDeviceManager();
		LUX_CORE_VERIFY(device != nullptr, "Renderer::Init ran before the render device was created");
		if (device != nullptr)
		{
			stamp.m_RendererName = device->GetRendererString();
			stamp.m_VendorID = device->GetVendorID();
			stamp.m_DriverVersion = device->GetDriverVersion();
		}
		return stamp;
	}


	bool Renderer::SupportsVariableRateShading()
	{
		// Attachment shading rates (and the combiners), NRI's tier 2.
		static const bool s_Supported = RHIDevice::GetDesc().tiers.shadingRate >= 2;
		return s_Supported;
	}

	void Renderer::AcknowledgeParsedGlobalMacros(const std::unordered_set<std::string>& macros, Ref<Shader> shader)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		for (const std::string& macro : macros)
		{
			s_GlobalShaderInfo.ShaderGlobalMacrosMap[macro][shader->GetHash()] = shader;
		}
	}

	void Renderer::SetMacroInShader(Ref<Shader> shader, const std::string& name, const std::string& value)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		shader->SetMacro(name, value);
		ShaderPermutationKey key;
		key.ShaderName = shader->GetName();
		key.Macros.emplace_back(name, value);
		s_GlobalShaderInfo.PermutationCache.Add(key);
		s_GlobalShaderInfo.DirtyShaders[shader->GetHash()] = shader;
	}

	void Renderer::SetGlobalMacroInShaders(const std::string& name, const std::string& value)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		if (s_Data->GlobalShaderMacros.find(name) != s_Data->GlobalShaderMacros.end())
		{
			if (s_Data->GlobalShaderMacros.at(name) == value)
				return;
		}

		s_Data->GlobalShaderMacros[name] = value;

		// No compiler: the shaders keep the variant the pack was built with. Say so once per value.
		const std::string wanted = name + "=" + value + ";";
		if (!ShaderCompiler::IsAvailable() && !s_PackedShaderMacros.empty() && s_PackedShaderMacros.find(wanted) == std::string::npos
			&& s_ReportedMacroMismatches.insert(wanted).second)
			LUX_CORE_WARN_TAG("Renderer", "{} asks for shader variant {}={}, which the shader pack does not hold (built with {}); this build cannot compile it, so the packed variant stays",
				name, name, value, s_PackedShaderMacros);

		if (s_GlobalShaderInfo.ShaderGlobalMacrosMap.find(name) == s_GlobalShaderInfo.ShaderGlobalMacrosMap.end())
		{
			// Not an error: a global macro is frequently set before the shaders that
			// consume it are registered (e.g. the AO/GTAO macros at startup). The
			// value is cached in the permutation map and applied when those shaders
			// load, so this is a trace, not a warning — it was firing every launch.
			LUX_CORE_TRACE_TAG("Renderer", "No shaders with {} macro found (set before any consumer registered)", name);
			return;
		}

		LUX_CORE_ASSERT(s_GlobalShaderInfo.ShaderGlobalMacrosMap.find(name) != s_GlobalShaderInfo.ShaderGlobalMacrosMap.end(), "Macro has not been passed from any shader!");
		// A shader that consumed the macro may have been destroyed since (a library reload): forget it.
		std::erase_if(s_GlobalShaderInfo.ShaderGlobalMacrosMap.at(name), [](const auto& entry) { return !entry.second.IsValid(); });
		for (auto& [hash, shader] : s_GlobalShaderInfo.ShaderGlobalMacrosMap.at(name))
		{
			Ref<Shader> strong = shader.Lock();
			if (!strong)
				continue;

			ShaderPermutationKey key;
			key.ShaderName = strong->GetName();
			key.Macros.emplace_back(name, value);
			s_GlobalShaderInfo.PermutationCache.Add(key);
			s_GlobalShaderInfo.DirtyShaders[hash] = shader;
		}
	}

	uint32_t Renderer::GetShaderPermutationCacheSize()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		return s_GlobalShaderInfo.PermutationCache.GetPermutationCount();
	}

	bool Renderer::UpdateDirtyShaders()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		// TODO(Yan): how is this going to work for dist?
		bool updatedAnyShaders = s_GlobalShaderInfo.DirtyShaders.size();
		const size_t dirtyCount = s_GlobalShaderInfo.DirtyShaders.size();
		const auto reloadStart = std::chrono::steady_clock::now();
		for (const auto& [hash, shader] : s_GlobalShaderInfo.DirtyShaders)
		{
			// Destroyed after it was marked: nothing left to reload. A macro change recompiles with the cache on:
			// the compiler hashes what it will compile, macros included, so an unchanged stage is read, not rebuilt.
			if (Ref<Shader> strong = shader.Lock())
				strong->RT_Reload(false);
		}
		s_GlobalShaderInfo.DirtyShaders.clear();
		if (dirtyCount > 0)
		{
			const double reloadMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - reloadStart).count();
			LUX_CORE_INFO_TAG("Renderer", "[ShaderReload] {} shader(s) marked dirty; starting their recompile took {:.1f} ms on the main thread", dirtyCount, reloadMs);
		}

		// Recompiles that finished on the worker land here, a whole batch at once.
		if (ShaderCompiler::IsAvailable() && ShaderCompiler::Get().ApplyRecompiles && ShaderCompiler::Get().ApplyRecompiles() > 0)
			updatedAnyShaders = true;

		return updatedAnyShaders;
	}

	GPUMemoryStats Renderer::GetGPUMemoryStats()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		// Driver-reported device-local usage and budget (VK_EXT_memory_budget, through NRI). It is
		// process-wide, so it covers allocations outside NRI's (Tracy's query pool) too.
		GPUMemoryStats result;
		if (!RHIDevice::IsInitialized())
			return result;

		nri::VideoMemoryInfo info = {};
		if (RHIDevice::API().QueryVideoMemoryInfo(RHIDevice::Get(), nri::MemoryLocation::DEVICE, info) == nri::Result::SUCCESS)
		{
			result.Used = info.usageSize;
			result.TotalAvailable = info.budgetSize;
		}
		else
		{
			result.TotalAvailable = RHIDevice::GetDesc().adapterDesc.videoMemorySize;
		}
		return result;
	}

	Ref<Sampler> Renderer::GetClampSampler()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		if (!s_RendererData->SamplerClamp)
			s_RendererData->SamplerClamp = Sampler::Create();

		return s_RendererData->SamplerClamp;
	}

	Ref<Sampler> Renderer::GetPointSampler()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		if (!s_RendererData->SamplerPoint)
		{
			SamplerSpecification spec;
			spec.MinFilter = spec.MagFilter = spec.MipFilter = false;
			s_RendererData->SamplerPoint = Sampler::Create(spec);
		}

		return s_RendererData->SamplerPoint;
	}

	Ref<Sampler> Renderer::GetRepeatSampler()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		if (!s_RendererData->SamplerRepeat)
		{
			SamplerSpecification spec;
			spec.AddressMode = TextureWrap::Repeat;
			spec.MaxAnisotropy = 16.0f;
			s_RendererData->SamplerRepeat = Sampler::Create(spec);
		}

		return s_RendererData->SamplerRepeat;
	}

	Ref<Sampler> Renderer::GetShadowSampler()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		if (!s_RendererData->SamplerShadow)
		{
			SamplerSpecification spec;
			spec.MipFilter = false;
			spec.DepthCompare = true;
			s_RendererData->SamplerShadow = Sampler::Create(spec);
		}

		return s_RendererData->SamplerShadow;
	}

	int Renderer::GetDrawcallCount()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		return s_Data->DrawCallCount;
	}

	int Renderer::GetInstanceCount()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		return s_Data->DrawInstanceCount;
	}

}

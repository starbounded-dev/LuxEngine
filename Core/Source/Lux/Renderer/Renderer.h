// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev



#pragma once

#include "RenderCommandQueue.h"
#include "Lux/Core/SimulationThread.h"
#include "RenderCommandBuffer.h"
#include "Pipeline.h"
#include "PipelineCompute.h"
#include "Mesh.h"
#include "UniformBufferSet.h"
#include "StorageBufferSet.h"

#include "Lux/Core/Application.h"
#include "Lux/Core/RenderThread.h"

#include "RendererCapabilities.h"
#include "RendererConfig.h"
#include "ShaderPack.h"

#include "GPUStats.h"

#include <functional>
#include <string_view>
#include "Material.h"
#include "SceneEnvironment.h"
#include "Texture.h"

#include "Lux/Scene/Scene.h"

namespace Lux {

	class ShaderLibrary;
	class RenderPass;
	class ComputePass;
	class StorageImageClear;
	class UploadContext;

	// Unified draw command for mesh rendering - consolidates parameters for all mesh draw variants
	struct MeshDrawCommand
	{
		Ref<MeshSource> MeshSource;

		// For MaterialTable path. Can be null for a mesh draw with material override
		Ref<MaterialTable> MaterialTable;

		uint32_t SubmeshIndex = 0;
		uint32_t ObjectIndexBase = 0;
		uint32_t InstanceCount = 1;

		//for rigged meshes
		uint32_t BoneTransformsOffset = 0;
		uint32_t BoneTransformsStride = 0;

		bool IsRigged = false;
	};

	enum class FragmentShadingRate : uint8_t
	{
		Rate1x1 = 0,
		Rate1x2,
		Rate2x1,
		Rate2x2,
		Rate2x4,
		Rate4x2,
		Rate4x4
	};
	
#if LUX_ENABLE_PROFILING
	// The queue can execute next frame. Decide whether to record zones at replay time.
	#define LUX_PROFILE_RENDER_BATCH(label) \
		do { \
			static constexpr tracy::SourceLocationData location{ label, TracyFunction, TracyFile, TracyLine, 0 }; \
			if (TracyIsConnected) \
				::Lux::Renderer::BeginProfileBatch(&location); \
		} while (false)
#else
	#define LUX_PROFILE_RENDER_BATCH(label)
#endif

	class Renderer
	{
	public:
		typedef void(*RenderCommandFn)(void*);

		static void Init();
		static void Shutdown();

		static RendererCapabilities& GetCapabilities() { static RendererCapabilities caps; return caps; }

		static Ref<ShaderLibrary> GetShaderLibrary();

		template<typename FuncT>
		static void Submit(FuncT&& func)
		{
			// Nested work must complete before the next recorded command, also when Single mode
			// executes the queue on main. Otherwise shader layouts can change a frame before their
			// dependent pipelines and passes are rebuilt.
			if (RenderCommandQueue::IsExecuting() || RenderThread::IsCurrentThreadRT())
			{
				func();
				return;
			}

			// Fast path: the application/main thread is the sole owner of the submission command queue,
			// so it can fill it lock-free. This is the overwhelmingly common case.
			if (Application::IsMainThread() || SimulationThread::OwnsSubmission())
			{
				auto renderCmd = [](void* ptr) {
					auto pFunc = (FuncT*)ptr;
					(*pFunc)();

					// NOTE: Instead of destroying we could try and enforce all items to be trivally destructible
					// however some items like uniforms which contain std::strings still exist for now
					// static_assert(std::is_trivially_destructible_v<FuncT>, "FuncT must be trivially destructible");
					pFunc->~FuncT();
					};
				auto storageBuffer = GetRenderCommandQueue().Allocate(renderCmd, sizeof(func), alignof(FuncT));
				new (storageBuffer) FuncT(std::forward<FuncT>(func));
				return;
			}

			// A background thread (e.g. the asset worker creating GPU resources for a streamed texture or
			// mesh): the render command queue is a single-producer structure, so we must not write it from
			// here. Defer to a thread-safe queue that the main thread drains and re-submits in
			// single-producer context (see ExecuteBackgroundThreadSubmits, called once per frame).
			SubmitBackgroundThreadWork(std::function<void()>(std::forward<FuncT>(func)));
		}

		// Thread-safe entry point for render work originating off the main/render threads. The work is
		// queued and replayed on the main thread via ExecuteBackgroundThreadSubmits().
		static void SubmitBackgroundThreadWork(std::function<void()>&& func);

		// Drains the background-thread submission queue and re-submits it on the main thread. MUST be
		// called from the main thread, once per frame, before the frame's render work is submitted.
		static void ExecuteBackgroundThreadSubmits();

		// ── Batched resource uploads ──────────────────────────────────────────
		// Buffer/texture constructors record their initial-data uploads into one
		// shared command list instead of creating and submitting a dedicated
		// command list per resource (a vkQueueSubmit per mesh/texture is a load
		// hitch and contends the graphics queue against the render thread). The
		// batch is flushed automatically before every RenderCommandBuffer
		// submission (see RT_Submit), so uploads always reach the GPU queue ahead
		// of any command list that could consume them. Thread-safe; the record
		// callback runs synchronously, so callers may free their CPU data on
		// return (UploadContext stages it at record time). The callback must not
		// record another upload (the batch lock is held).
		static void RecordResourceUpload(const std::function<void(UploadContext&)>& record);
		static void FlushResourceUploads();

		// Async transfer queue: when enabled AND the device has a dedicated transfer
		// queue, the upload batch is submitted on the copy queue so streaming/asset
		// loads don't stall the graphics queue. Toggle is live (Renderer.AsyncTransferQueue).
		static void SetAsyncTransferQueueEnabled(bool enabled);
		static bool IsAsyncTransferQueueEnabled();
		// Whether the device has a dedicated transfer queue (otherwise async transfer is a no-op).
		static bool HasDedicatedTransferQueue();

		// Effective mode: the setting is on AND a dedicated transfer queue exists.
		static bool UseAsyncTransferQueue();
		// True once Shutdown has drained the queues (the device is idle).
		static bool IsShutDown();
		// If an async upload flush happened that consumingQueue hasn't yet waited on,
		// returns true and sets outInstance to the copy-queue execution instance to
		// wait on. Records the wait so it isn't re-issued. See RenderCommandBuffer::RT_Submit.
		static bool ConsumePendingUpload(GPUQueue consumingQueue, uint64_t& outInstance);

		// Releases GPU objects once the GPU has finished every frame that could still use them (see
		// RT_BeginFrame). The release is always queued on the render thread, at the point in the
		// command stream where the object stops being used. `func` must be copyable. After Shutdown
		// the device is idle and the queues are gone, so the release runs at once.
		template<typename FuncT>
		static void SubmitResourceFree(FuncT&& func)
		{
			constexpr size_t captureBytes = sizeof(std::decay_t<FuncT>);
			if (IsShutDown())
			{
				func();
				return;
			}

			if (RenderCommandQueue::IsExecuting() || RenderThread::IsCurrentThreadRT())
			{
				RT_EnqueueResourceFree(std::function<void()>(std::forward<FuncT>(func)), captureBytes);
				return;
			}

			Submit([func = std::forward<FuncT>(func)]() mutable
				{
					RT_EnqueueResourceFree(std::function<void()>(std::move(func)), captureBytes);
				});
		}

		/*static void* Submit(RenderCommandFn fn, unsigned int size)
		{
			return s_Instance->m_CommandQueue.Allocate(fn, size);
		}*/

		static void WaitAndRender(RenderThread* renderThread);
		static void SwapQueues();

		static void RenderThreadFunc(RenderThread* renderThread);
		static uint32_t GetRenderQueueIndex();
		static uint32_t GetRenderQueueSubmissionIndex();

		// ~Actual~ Renderer here... TODO: remove confusion later

		// Render Pass API
		static void BeginRenderPass(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<RenderPass> renderPass, bool explicitClear = false);
		// Inside an open pass: the draws that follow use `pipeline` (null: `renderPass`'s own) with
		// `renderPass`'s descriptor sets. See RT_SwitchRenderPassPipeline.
		static void SwitchRenderPassPipeline(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<RenderPass> renderPass, Ref<Pipeline> pipeline = nullptr);
		static void EndRenderPass(Ref<RenderCommandBuffer> renderCommandBuffer);

		// Dynamic viewport/scissor control
		static void SetViewport(Ref<RenderCommandBuffer> renderCommandBuffer, uint32_t x, uint32_t y, uint32_t width, uint32_t height);
		static void SetScissor(Ref<RenderCommandBuffer> renderCommandBuffer, uint32_t x, uint32_t y, uint32_t width, uint32_t height);
		static void SetFragmentShadingRate(Ref<RenderCommandBuffer> renderCommandBuffer, FragmentShadingRate rate);

		// Compute Pass API
		static void BeginComputePass(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<ComputePass> computePass);
		static void EndComputePass(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<ComputePass> computePass);
		static void DispatchCompute(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<ComputePass> computePass, Ref<Material> material, const glm::uvec3& workGroups, Buffer constants = Buffer());
		// The workgroup counts are the three uints at `offset` in this frame's `arguments` (made with DrawIndirect).
		static void DispatchComputeIndirect(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<ComputePass> computePass, Ref<StorageBufferSet> arguments, uint64_t offset, Buffer constants = Buffer());

		static void BeginGPUPerfMarker(Ref<RenderCommandBuffer> renderCommandBuffer, std::string_view label, const glm::vec4& markerColor = {});
		static void EndGPUPerfMarker(Ref<RenderCommandBuffer> renderCommandBuffer);

		static void RT_BeginGPUPerfMarker(Ref<RenderCommandBuffer> renderCommandBuffer, const std::string& label, const glm::vec4& markerColor = {});
		static void RT_BeginGPUPerfMarker(Ref<RenderCommandBuffer> renderCommandBuffer, const char* label, const glm::vec4& markerColor = {});
		static void RT_EndGPUPerfMarker(Ref<RenderCommandBuffer> renderCommandBuffer);

		static void BeginFrame();
		static void EndFrame();
		
		//static void SetSceneEnvironment(Ref<SceneRenderer> sceneRenderer, Ref<Environment> environment, Ref<Image2D> shadow, Ref<Image2D> spotShadow);
		static std::pair<Ref<TextureCube>, Ref<TextureCube>> CreateEnvironmentMap(const std::string& filepath);
		static std::pair<Ref<TextureCube>, Ref<TextureCube>> CreateEnvironmentMap(Ref<Texture2D> equirectangularTexture);
		// A clear daytime, sunset or night sky with the light it gives. `sunDirection` points towards the sun and is
		// normalized; `turbidity` is haze (1 none, 2 clear, 10 thick). The maps leave the sun's disc out.
		static Ref<Environment> CreateSkyEnvironment(const glm::vec3& sunDirection, float turbidity);

		static void RenderQuad(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<Pipeline> pipeline, Ref<Material> material, const glm::mat4& transform);
		static void SubmitFullscreenQuad(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<Pipeline> pipeline, Ref<Material> material);
		static void SubmitFullscreenQuadWithOverrides(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<Pipeline> pipeline, Ref<Material> material, Buffer vertexShaderOverrides, Buffer fragmentShaderOverrides);
		// `indexCount` indices of a shared quad drawn `instanceCount` times from `firstInstance`. The per-instance data is
		// `instanceBuffer`, which the pipeline reads as its (instanced) AttributeLayout; `constants` are the root constants.
		static void RenderInstancedGeometry(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<Pipeline> pipeline, Ref<Material> material, Ref<VertexBuffer> vertexBuffer, Ref<IndexBuffer> indexBuffer, Ref<VertexBuffer> instanceBuffer, uint32_t indexCount, uint32_t firstInstance, uint32_t instanceCount, const std::array<glm::vec4, 2>& constants);
		static void RenderGeometry(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<Pipeline> pipeline, Ref<Material> material, Ref<VertexBuffer> vertexBuffer, Ref<IndexBuffer> indexBuffer, const glm::mat4& transform, uint32_t indexCount = 0, uint32_t firstIndex = 0);
		// Render thread: `material`'s set 0, prepared for this frame, when its layout matches
		// `pipelineShader`'s set 0. Empty otherwise (or without a material); a draw then keeps the
		// pass's own set 0.
		static BoundDescriptorSet RT_GetMaterialDescriptorSet(const Ref<Shader>& pipelineShader, Material* material);

		// One indexed draw (NRI migration Phase 10).
		struct IndexedDraw
		{
			// The draw's set 0, a material's (RT_GetMaterialDescriptorSet); empty keeps the pass's own.
			BoundDescriptorSet MaterialSet;
			const VertexBuffer* Vertices = nullptr;
			// Instead of `Vertices`: a storage buffer made with StorageBufferSpecification::VertexBuffer (the skinning
			// pass's output), bound from this byte offset so the draw's index and attribute streams keep their
			// own vertex numbering.
			const StorageBuffer* SkinnedVertices = nullptr;
			uint64_t SkinnedVertexByteOffset = 0;
			// The mesh's attribute stream (MeshSource::GetAttributeBuffer); needed by pipelines with one.
			const VertexBuffer* Attributes = nullptr;
			const IndexBuffer* Indices = nullptr;
			const void* Constants = nullptr;
			uint32_t ConstantsSize = 0;
			uint32_t IndexCount = 0;
			uint32_t InstanceCount = 1;
			uint32_t FirstInstance = 0;
			uint32_t FirstIndex = 0;
			int32_t VertexOffset = 0;
			// When set, the arguments are the DrawIndexedIndirectCommand at IndirectOffset instead.
			const StorageBuffer* IndirectArguments = nullptr;
			uint64_t IndirectOffset = 0;
			uint32_t IndirectCount = 1;
		};
		// Render thread. Opens `renderPass` (already prepared) as an NRI render pass, clearing the
		// attachments flagged. False, with nothing recorded, when the pass cannot be recorded (logged
		// once per pipeline); its draws are then skipped, as RT_DrawIndexed skips them outside a pass.
		static bool RT_BeginRenderPass(RenderCommandBuffer& renderCommandBuffer, RenderPass& renderPass, const std::array<bool, MaxRenderTargets>& clearColor, bool clearDepth);
		// Render thread, inside a pass begun with RT_BeginRenderPass: the draws that follow bind
		// `pipeline` (null: `renderPass`'s own) with `renderPass`'s descriptor sets (prepared), in the
		// open pass's attachments, viewport and scissor. A pass's variant pipelines (no culling, alpha
		// tested) switch this way without splitting its rendering scope, so `pipeline` must use
		// `renderPass`'s shader, and both must render to the open pass's attachment formats. False,
		// with nothing changed, when the pipeline cannot be bound (logged once per pipeline), or outside
		// a pass, as RT_DrawIndexed: a pass that failed to open was reported when it did.
		static bool RT_SwitchRenderPassPipeline(RenderCommandBuffer& renderCommandBuffer, const RenderPass& renderPass, const Pipeline* pipeline = nullptr);
		// Render thread, inside a pass begun with RT_BeginRenderPass: records `draw`. False, with
		// nothing recorded, outside such a pass or when the draw cannot be recorded (logged once per
		// pipeline).
		static bool RT_DrawIndexed(RenderCommandBuffer& renderCommandBuffer, const IndexedDraw& draw);
		static void RT_SubmitFullscreenQuad(RenderCommandBuffer& renderCommandBuffer, const Pipeline& pipeline, Material& material);
		// The same for a mesh-task draw, with `meshletSet` at set 0.
		static bool RT_DrawMeshTasks(RenderCommandBuffer& renderCommandBuffer, const BoundDescriptorSet& meshletSet, const void* constants, uint32_t constantsSize, const glm::uvec3& groups);
		// Clears a storage image mip prepared by `clear` (see StorageImageClear).
		static void ClearImage(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<StorageImageClear> clear, const glm::vec4& clearColor);
		// layerMask picks the array layers to copy, one bit each.
		static void CopyImage(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<Image2D> sourceImage, Ref<Image2D> destinationImage, uint32_t layerMask = ~0u);
		static void BlitImage(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<Image2D> sourceImage, Ref<Image2D> destinationImage);
		// Render thread only: records a compute dispatch / an image copy at once, for passes whose inputs the
		// render thread decides (the path tracer). The main-thread versions queue the same work.
		static void RT_DispatchCompute(RenderCommandBuffer& renderCommandBuffer, const ComputePass& computePass, const glm::uvec3& workGroups, const Buffer& constants);
		static void RT_DispatchRays(RenderCommandBuffer& renderCommandBuffer, const ComputePass& rayPass, const glm::uvec3& dimensions, const Buffer& constants);
		static void RT_CopyImage(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<Image2D> sourceImage, Ref<Image2D> destinationImage);

		static Ref<Texture2D> GetWhiteTexture();
		static Ref<Texture2D> GetBlackTexture();
		static Ref<Texture2D> GetHilbertLut();
		static Ref<Texture2D> GetBRDFLutTexture();
		// Linearly Transformed Cosines tables for area lights (64x64 RGBA16F, Core/vendor/ltc).
		static Ref<Texture2D> GetLTCMatrixTexture();
		static Ref<Texture2D> GetLTCAmplitudeTexture();
		static Ref<TextureCube> GetBlackCubeTexture();
		static Ref<Material> GetDefaultWhiteMaterial();
		static Ref<Environment> GetEmptyEnvironment();
		static Ref<Environment> GetDefaultEnvironment();

		static void RegisterShaderDependency(Ref<Shader> shader, PipelineCompute* computePipeline);
		static void RegisterShaderDependency(Ref<Shader> shader, Pipeline* pipeline);
		static void RegisterShaderDependency(Ref<Shader> shader, Material* material);
		static void RegisterShaderDependency(Ref<Shader> shader, RenderPass* renderPass);
		static void RegisterShaderDependency(Ref<Shader> shader, ComputePass* computePass);
		static void OnShaderReloaded(size_t hash);

		// Returns a process-wide cached compute pipeline for the given shader,
		// creating it on first use. Used by Texture GenerateMips so the
		// LinearSample / LinearSampleUInt / LinearSampleSRGB mip generator is built once instead of
		// once per texture (was hundreds of redundant pipeline builds at load).
		static Ref<PipelineCompute> GetOrCreateMipGenPipeline(Ref<Shader> shader);

		// Cross-queue ordering: make the next submission on waitQueue wait until
		// the given execution instance (from RenderCommandBuffer::GetLastExecutionInstance,
		// an RHIQueueTimeline value) on executionQueue has completed. Must be
		// called on the render thread, between the two queues' submits. Used to build
		// async-compute overlap (e.g. graphics waits for the compute light-cull).
		static void QueueWaitForCommandList(GPUQueue waitQueue, GPUQueue executionQueue, uint64_t instance);

		// Main thread: the slot the frame being built uses (Application's frame counter).
		static uint32_t GetCurrentFrameIndex();
		// Render thread: the per-frame resource slot, RT_GetFrameNumber() % FramesInFlight. Not the
		// swapchain image (that is RHISwapChain::GetCurrentBackBufferIndex), which is not
		// sequential under MAILBOX. RT_BeginFrame guarantees the GPU has finished the frame that
		// last used this slot.
		static uint32_t RT_GetCurrentFrameIndex();
		// Render thread: monotonic render frame number, advanced by RT_BeginFrame.
		static uint64_t RT_GetFrameNumber();

		static RendererConfig& GetConfig();
		static void SetConfig(const RendererConfig& config);

		// True when the device supports mesh/task shaders (VK_EXT_mesh_shader).
		static bool SupportsMeshShaders();
		// True when the active graphics device exposes variable-rate fragment shading.
		static bool SupportsVariableRateShading();

		// Render thread, once per frame before anything renders (Application's BeginFrame lambda).
		// Closes the ending frame behind a graphics-queue event, advances the frame number, waits
		// until the GPU has finished frame N - FramesInFlight (whose slot this frame reuses), and
		// runs the releases queued up to that frame.
		static void RT_BeginFrame();
		static void RT_EnqueueResourceFree(std::function<void()> release, size_t captureBytes);

		// Add known macro from shader.
		static const std::unordered_map<std::string, std::string>& GetGlobalShaderMacros();
		static void AcknowledgeParsedGlobalMacros(const std::unordered_set<std::string>& macros, Ref<Shader> shader);
		static void SetMacroInShader(Ref<Shader> shader, const std::string& name, const std::string& value = "");
		static void SetGlobalMacroInShaders(const std::string& name, const std::string& value = "");
		static uint32_t ReloadShaders(bool forceCompile = true);
		static uint32_t WarmUpShaderPipelines();
		// The environment a shader pack authored now would describe: the shader sources and the
		// generated material-graph include (content identity), the global macros expanded into them,
		// and the GPU that compiled them. Paired with ShaderPack::WriteStampedPack (author) and
		// ShaderPack::Evaluate (consume), so authoring and validation describe one environment through
		// one function - there is no second place that could quietly disagree about what is current.
		// Main thread only: it walks the file system and reads CPU-side renderer state (Threading.md
		// § Main reserves long blocking work - file I/O - for main). Called from Renderer::Init just
		// before a pack is consumed, and from the Application Settings refresh action; never from the
		// render thread. A Dist config has no shader compiler (Renderer/Shader.h:16), so a consumer
		// that finds a mismatch cannot recover by rebuilding - it can only refuse, which is what
		// Renderer::Init does with LUX_CORE_VERIFY (Assert.h:25 makes VERIFY unconditional in every
		// config, Building.md § Configurations).
		// kind picks the material-graph include it is judged against: Engine, the no-graph text;
		// Export, the include file beside the running build (the one an export ships).
		[[nodiscard]] static ShaderPackStamp CaptureShaderPackEnvironment(ShaderPackKind kind);
		static uint32_t GetShaderPermutationCacheSize();
		// Returns true if any shader is actually updated.
		static bool UpdateDirtyShaders();

		static GPUMemoryStats GetGPUMemoryStats();

		static Ref<Sampler> GetClampSampler();
		static Ref<Sampler> GetPointSampler();
		static Ref<Sampler> GetRepeatSampler();
		// Linear depth-comparison sampler for shadow maps (r_ShadowSampler): hardware 2x2 PCF.
		static Ref<Sampler> GetShadowSampler();
		static Ref<Sampler> GetDefaultSampler() { return GetClampSampler(); }

		static int GetDrawcallCount();
		static int GetInstanceCount();

		// Render command queue usage of the last executed frame, with the high-water marks of both
		// queues. Any thread.
		static RenderCommandQueueStats GetRenderCommandQueueStats();
#if LUX_ENABLE_PROFILING
		static void BeginProfileBatch(const tracy::SourceLocationData* location);
#endif
	private:
		static RenderCommandQueue& GetRenderCommandQueue();
	};

	namespace Utils {

		inline void DumpGPUInfo()
		{
			auto& caps = Renderer::GetCapabilities();
			LUX_CORE_TRACE_TAG("Renderer", "GPU Info:");
			LUX_CORE_TRACE_TAG("Renderer", "  Vendor: {0}", caps.Vendor);
			LUX_CORE_TRACE_TAG("Renderer", "  Device: {0}", caps.Device);
			LUX_CORE_TRACE_TAG("Renderer", "  Version: {0}", caps.Version);
		}

	}

}

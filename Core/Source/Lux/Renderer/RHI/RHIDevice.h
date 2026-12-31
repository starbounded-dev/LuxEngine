// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Renderer/RHI/RHITypes.h"

#include <NRI.h>
#include <Extensions/NRIDeviceCreation.h>
#include <Extensions/NRIHelper.h>
#include <Extensions/NRIMeshShader.h>
#include <Extensions/NRIRayTracing.h>
#include <Extensions/NRISwapChain.h>
#include <Extensions/NRIWrapperVK.h>

#include "Lux/Core/Ref.h"

#include <array>
#include <atomic>
#include <functional>
#include <shared_mutex>
#include <string>
#include <vector>

// Reserved for a Direct3D backend (Conventions.md § The DX11/DX12 folders are intentional): it would
// come through NRI's D3D11/D3D12 support (NRI_ENABLE_D3D11_SUPPORT / NRI_ENABLE_D3D12_SUPPORT, left
// out of the fork's premake), as a branch of RHIDevice. Neither macro is defined today.
#if LUX_HAS_DX11 || LUX_HAS_DX12
#include <DXGI.h>
#endif
#if LUX_HAS_DX11
#include <d3d11.h>
#endif
#if LUX_HAS_DX12
#include <d3d12.h>
#endif

namespace Lux {

	class RHIShader;

#if LUX_HAS_DX11 || LUX_HAS_DX12
	// The swapchain usage and feature level the old D3D device managers took (reserved).
	struct RHID3DDeviceParameters
	{
		DXGI_USAGE SwapChainUsage = DXGI_USAGE_SHADER_INPUT | DXGI_USAGE_RENDER_TARGET_OUTPUT;
		D3D_FEATURE_LEVEL FeatureLevel = D3D_FEATURE_LEVEL_11_1;
	};
#endif

	// Every NRI interface Lux uses, filled once by RHIDevice::Init (the layout NRI's samples use).
	// MeshShaderInterface stays zeroed when the device has no mesh shaders; RayTracingInterface when
	// it has no acceleration structures (check RHIDevice::SupportsRayQuery).
	struct NRIInterface
		: nri::CoreInterface
		, nri::HelperInterface
		, nri::WrapperVKInterface
		, nri::SwapChainInterface
		, nri::MeshShaderInterface
		, nri::RayTracingInterface
	{
	};

	nri::QueueType ToNRIQueueType(GPUQueue queue);

	// The Vulkan device RHIDevice wraps, as VulkanDevice created it. Handles are the raw
	// VkInstance, VkPhysicalDevice and VkDevice.
	struct RHIDeviceCreateInfo
	{
		void* Instance = nullptr;
		void* PhysicalDevice = nullptr;
		void* Device = nullptr;
		// The device is used at Vulkan 1.<MinorVersion>; NRI needs 2 or higher.
		uint32_t MinorVersion = 0;
		// Queue family per GPUQueue; -1 when that queue was not created.
		std::array<int32_t, static_cast<size_t>(GPUQueue::Count)> QueueFamilies = { -1, -1, -1 };
		std::vector<std::string> InstanceExtensions;
		std::vector<std::string> DeviceExtensions;
		bool EnableValidation = false;
		bool FragmentStorageAtomics = false;
		uint32_t MaxIndirectDraws = 1;
	};

	// The NRI device. It wraps the VkDevice that VulkanDevice creates (so Aftermath and the
	// Tracy context see the same device) and never owns the native device, queues or instance.
	// Destruction order: RHIDevice, then vkDestroyDevice.
	//
	// Threading: Init, RunSelfTest and Shutdown run on the main thread from Window::Init and
	// Window::Shutdown, while the render thread submits nothing. The accessors are read-only after
	// Init. NRI queue submissions and presents hold RenderCommandBuffer::LockQueue.
	class RHIDevice
	{
	public:
		static bool Init(const RHIDeviceCreateInfo& createInfo);
#if LUX_HAS_DX11
		static bool InitD3D11(const RHID3DDeviceParameters& parameters); // reserved, not implemented
#endif
#if LUX_HAS_DX12
		static bool InitD3D12(const RHID3DDeviceParameters& parameters); // reserved, not implemented
#endif
		static void Shutdown();

		static bool IsInitialized();
		static nri::Device& Get();
		static const NRIInterface& API();
		// Null when the queue was not created (no dedicated compute or transfer family).
		static nri::Queue* GetQueue(GPUQueue queue);
		static const nri::DeviceDesc& GetDesc();
		// True when acceleration structures AND ray queries can be used (NRI tier 2+), so shaders may use
		// GL_EXT_ray_query. Ray tracing is opt-in everywhere; the raster renderer never needs it.
		static bool SupportsRayQuery();
		static bool SupportsShaderExecutionReordering();
		static bool SupportsFragmentStorageAtomics();
		// D32 attachment and sampled-image support. Returns 1 if the device cannot provide this count.
		static uint32_t ResolveVisibilitySamples(uint32_t requested);
		static uint32_t MaxIndirectDraws();

		// The persistent pipeline cache (Vulkan VkPipelineCache through NRI), loaded from
		// FileSystem::GetPersistentStoragePath()/PipelineCache at Init. Pass it as the "cache" of every
		// pipeline description: the large ray-query compute pipelines take tens of seconds to compile on
		// a cold start and are near-instant from the cache. Null when the device does not support it.
		static nri::PipelineCache* GetPipelineCache();
		// Reports how long one pipeline took to create. A slow one (>= 250 ms) saves the cache to disk at
		// once, so the work survives a hang, a crash or a killed editor; Shutdown saves it too.
		static void NotePipelineCreated(double milliseconds);
		// Writes the cache to disk if it grew. Skips (without waiting) while another thread is creating a
		// pipeline, so a background compile never stalls the caller; Shutdown flushes with a blocking wait.
		static void FlushPipelineCache();
		// Held (shared) by anything that creates a pipeline with the cache: a flush reads the cache blob,
		// which NRI requires to happen with no creation in flight. Many creations may overlap.
		[[nodiscard]] static std::shared_lock<std::shared_mutex> LockPipelineCreation();
		// Held (exclusive) while an NRI object a background pipeline creation reads is destroyed (a shader's
		// pipeline layout): waits for the creations in flight.
		[[nodiscard]] static std::unique_lock<std::shared_mutex> LockPipelineCreationExclusive();
		// The same without waiting: the lock is not owned when a creation is in flight.
		[[nodiscard]] static std::unique_lock<std::shared_mutex> TryLockPipelineCreationExclusive();

		// Whether a graphics pipeline (re)creation may run on a worker instead of the render thread. Off for
		// the first frames, so the first image is complete, and in golden captures (synchronous warm-up).
		// While one compiles, the pass that uses it is skipped (Pipeline::IsNRIPipelinePending).
		static bool AsyncPipelineCreation();
		// From now on, not only after the first frames. For a player that keeps presenting while it loads.
		static void ForceAsyncPipelineCreation();
		// Pipelines still queued or compiling on the background pool (not the ray-tracing warmups).
		static uint32_t PendingPipelineCount();
		// Runs `job` on one of a few shared worker threads, in the order submitted: the pipeline creations that
		// must not stall the render thread (they take seconds on a cold driver cache). A job must not wait for
		// another job. Long compiles that would hold a worker for a minute use WarmComputePipeline instead.
		static void EnqueueBackgroundCompile(std::function<void()> job);
		// Jobs queued or running, and compute warm-ups running: zero when no compile is in the background.
		static uint32_t BackgroundCompileCount();
		static void NoteFramePresented();

		// Background compile of a compute pipeline. The first-time driver compile of the path tracer's
		// ray-query shaders takes 15 to 35 s each; run on the calling thread it froze the editor. This starts
		// a worker that creates the pipeline from the shader's SPIR-V and layout, with the pipeline cache,
		// then drops it, so the creation the renderer does afterwards is a cache hit. Call it every frame
		// until it returns Ready and draw the fallback meanwhile. Any thread; the shader must have been
		// fully created (pipeline layout included). Shader hot reload still compiles synchronously.
		enum class PipelineWarmState : uint8_t { Compiling, Ready, Failed };
		static PipelineWarmState WarmComputePipeline(const Ref<RHIShader>& shader);
		// Background compiles still running. The editor shows a status line while it is above zero.
		static uint32_t WarmingPipelineCount();
		// Golden capture and tests count frames from launch, so they compile inline and get Ready at once.
		static void SetSynchronousPipelineWarmup(bool synchronous);

		// Creates, records and submits a little work through NRI on the shared device (buffer,
		// texture, view, barrier, zero fill, fence wait) and destroys it again. Logs the outcome.
		static bool RunSelfTest();
	};

}

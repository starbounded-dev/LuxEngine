// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "RHIDevice.h"

#include "Lux/Renderer/RenderCommandBuffer.h"
#include "Lux/Renderer/RHI/RHIResources.h"
#include "Lux/Renderer/RHI/RHIShader.h"
#include "Lux/Utilities/FileSystem.h"

#include <vulkan/vulkan_core.h>

#include <filesystem>
#include <format>
#include <atomic>
#include <cstdlib>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <thread>
#include <fstream>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace Lux {

	namespace {

		struct RHIDeviceData
		{
			nri::Device* Device = nullptr;
			NRIInterface API = {};
			bool ShaderExecutionReordering = false;
			bool FragmentStorageAtomics = false;
			uint32_t VisibilitySamples = 1;
			uint32_t MaxIndirectDraws = 1;
			std::array<nri::Queue*, static_cast<size_t>(GPUQueue::Count)> Queues = {};
			nri::PipelineCache* PipelineCache = nullptr;
			std::filesystem::path PipelineCachePath;
			uint64_t PipelineCacheSavedSize = 0;
			std::shared_mutex PipelineCacheMutex;

			// Background pipeline compiles (WarmComputePipeline), one worker thread each.
			struct WarmEntry
			{
				std::atomic<uint8_t> State{ 0 }; // 0 compiling, 1 ready, 2 failed
				std::thread Worker;
			};
			std::mutex WarmMutex;
			// Keyed by what is compiled (the SPIR-V and the name), not by the shader object: a reload gives the same
			// shader new code, which is a new compile, and an object freed and reallocated is not the old one.
			// Entries are kept until Shutdown (a worker may still be running), a few bytes each.
			std::unordered_map<uint64_t, std::unique_ptr<WarmEntry>> Warm;
			bool SynchronousWarmup = false;

			// The shared pipeline-compile pool (EnqueueBackgroundCompile). Threads start as work arrives, up to PoolSize.
			std::mutex PoolMutex;
			std::condition_variable PoolWake;
			std::deque<std::function<void()>> PoolJobs;
			std::vector<std::thread> PoolThreads;
			uint32_t PoolIdle = 0;
			std::atomic<uint32_t> PoolPending{ 0 }; // queued or running
			bool PoolStop = false;
			std::atomic<uint32_t> FramesPresented{ 0 };
			std::atomic<bool> ForceAsync{ false };
		};

		// A blob bigger than this is dropped on load: the cache only ever grows, and a runaway one
		// would cost more to read than the compiles it saves.
		constexpr uint64_t k_MaxPipelineCacheBytes = 512ull * 1024 * 1024;

		RHIDeviceData* s_Data = nullptr;

		// Indexed by GPUQueue.
		constexpr std::array<nri::QueueType, static_cast<size_t>(GPUQueue::Count)> k_QueueTypes = {
			nri::QueueType::GRAPHICS, nri::QueueType::COMPUTE, nri::QueueType::COPY
		};
		static_assert(static_cast<size_t>(GPUQueue::Graphics) == 0 && static_cast<size_t>(GPUQueue::Compute) == 1 && static_cast<size_t>(GPUQueue::Copy) == 2);

		constexpr uint64_t k_SelfTestBufferSize = 64 * 1024;
		constexpr nri::Dim_t k_SelfTestTextureSize = 4;

		void NRI_CALL OnNRIMessage(nri::Message messageType, const char* file, uint32_t line, const char* message, void* userArg)
		{
			switch (messageType)
			{
				case nri::Message::INFO:
					LUX_CORE_INFO_TAG("Renderer", "[NRI] {}", message);
					break;
				case nri::Message::WARNING:
					LUX_CORE_WARN_TAG("Renderer", "[NRI] {}", message);
					break;
				default:
					LUX_CORE_ERROR_TAG("Renderer", "[NRI] {} ({}:{})", message, file, line);
					break;
			}
		}

		// NRI calls this after reporting an error. Its default raises SIGTRAP, which ends a process
		// with no debugger attached; break like a failed assert instead (Debug only).
		void NRI_CALL OnNRIAbort(void* userArg)
		{
			LUX_CORE_ASSERT(false, "NRI reported an error (see the [NRI] line above)");
		}

		bool Succeeded(nri::Result result, const char* step)
		{
			if (result == nri::Result::SUCCESS)
				return true;

			LUX_CORE_ERROR_TAG("Renderer", "[RHI] NRI self-test failed: {} returned {}", step, static_cast<int32_t>(result));
			return false;
		}

		void LogDeviceDesc(const nri::DeviceDesc& desc)
		{
			LUX_CORE_INFO_TAG("Renderer", "[RHI] NRI v{} on {}: queues graphics {} / compute {} / copy {}",
				desc.nriVersion, desc.adapterDesc.name,
				desc.adapterDesc.queueNum[static_cast<size_t>(nri::QueueType::GRAPHICS)],
				desc.adapterDesc.queueNum[static_cast<size_t>(nri::QueueType::COMPUTE)],
				desc.adapterDesc.queueNum[static_cast<size_t>(nri::QueueType::COPY)]);
			LUX_CORE_INFO_TAG("Renderer", "[RHI]   tiers: bindless {}, resourceBinding {}, shadingRate {}, rayTracing {}",
				desc.tiers.bindless, desc.tiers.resourceBinding, desc.tiers.shadingRate, desc.tiers.rayTracing);
			LUX_CORE_INFO_TAG("Renderer", "[RHI]   features: meshShader {}, enhancedBarriers {}, timestamp {}, pipelineStatistics {}, viewportOriginBottomLeft {}, rootConstantsOffset {}",
				static_cast<bool>(desc.features.meshShader), static_cast<bool>(desc.features.enhancedBarriers),
				static_cast<bool>(desc.features.timestamp), static_cast<bool>(desc.features.pipelineStatistics),
				static_cast<bool>(desc.features.viewportOriginBottomLeft), static_cast<bool>(desc.features.rootConstantsOffset));
		}

	}

	nri::QueueType ToNRIQueueType(GPUQueue queue)
	{
		LUX_CORE_ASSERT(queue < GPUQueue::Count);
		return k_QueueTypes[static_cast<size_t>(queue)];
	}

	namespace
	{
		void CreatePipelineCache(const NRIInterface& api, nri::Device& device)
		{
			const nri::DeviceDesc& desc = api.GetDeviceDesc(device);
			if (!desc.features.pipelineCache || !api.CreatePipelineCache)
				return;
			// Diagnostic switch: LUX_NO_PIPELINE_CACHE=1 compiles every pipeline from scratch and never touches the file.
			if (const char* disabled = std::getenv("LUX_NO_PIPELINE_CACHE"); disabled && disabled[0] == '1')
				return;

			// One file per adapter and driver: Vulkan rejects a blob from another driver anyway, this only
			// keeps a second GPU from overwriting the first one's cache.
			const std::string file = std::format("vk-{:04x}-{:04x}-{:08x}.cache", static_cast<uint32_t>(desc.adapterDesc.vendor),
				desc.adapterDesc.deviceId, desc.adapterDesc.driverVersion);
			s_Data->PipelineCachePath = FileSystem::GetPersistentStoragePath() / "PipelineCache" / file;

			std::vector<char> blob;
			std::error_code error;
			const uint64_t onDisk = std::filesystem::is_regular_file(s_Data->PipelineCachePath, error) ? std::filesystem::file_size(s_Data->PipelineCachePath, error) : 0;
			if (onDisk > 0 && onDisk <= k_MaxPipelineCacheBytes)
			{
				std::ifstream stream(s_Data->PipelineCachePath, std::ios::binary);
				blob.resize(static_cast<size_t>(onDisk));
				if (!stream.read(blob.data(), static_cast<std::streamsize>(blob.size())))
					blob.clear();
			}

			nri::PipelineCacheDesc cacheDesc = {};
			cacheDesc.data = blob.empty() ? nullptr : blob.data();
			cacheDesc.size = blob.size();
			nri::Result result = api.CreatePipelineCache(device, cacheDesc, s_Data->PipelineCache);
			if (result == nri::Result::OUT_OF_DATE)
			{
				LUX_CORE_INFO_TAG("Renderer", "[RHI] The pipeline cache is from another driver or build; starting over with an empty one");
				if (s_Data->PipelineCache)
					api.DestroyPipelineCache(s_Data->PipelineCache);
				s_Data->PipelineCache = nullptr;
				blob.clear();
				cacheDesc = {};
				result = api.CreatePipelineCache(device, cacheDesc, s_Data->PipelineCache);
			}
			if (result != nri::Result::SUCCESS)
			{
				LUX_CORE_WARN_TAG("Renderer", "[RHI] No pipeline cache; pipelines compile from scratch every run");
				s_Data->PipelineCache = nullptr;
				return;
			}
			s_Data->PipelineCacheSavedSize = blob.size();
			LUX_CORE_INFO_TAG("Renderer", "[RHI] Pipeline cache: {:.2f} MiB loaded from {}", static_cast<double>(blob.size()) / (1024.0 * 1024.0),
				s_Data->PipelineCachePath.filename().string());
		}
	}

	bool RHIDevice::Init(const RHIDeviceCreateInfo& createInfo)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		LUX_CORE_VERIFY(!s_Data, "RHIDevice is already initialized");

		std::vector<nri::QueueFamilyVKDesc> queueFamilies;
		for (size_t i = 0; i < k_QueueTypes.size(); i++)
		{
			if (createInfo.QueueFamilies[i] < 0)
				continue;

			nri::QueueFamilyVKDesc& family = queueFamilies.emplace_back();
			family.queueNum = 1;
			family.queueType = k_QueueTypes[i];
			family.familyIndex = static_cast<uint32_t>(createInfo.QueueFamilies[i]);
		}

		std::vector<const char*> instanceExtensions;
		for (const std::string& extension : createInfo.InstanceExtensions)
			instanceExtensions.push_back(extension.c_str());

		std::vector<const char*> deviceExtensions;
		for (const std::string& extension : createInfo.DeviceExtensions)
			deviceExtensions.push_back(extension.c_str());

		nri::DeviceCreationVKDesc desc = {};
		desc.callbackInterface.MessageCallback = OnNRIMessage;
		desc.callbackInterface.AbortExecution = OnNRIAbort;
		desc.vkBindingOffsets = {};
		desc.vkExtensions.instanceExtensions = instanceExtensions.data();
		desc.vkExtensions.instanceExtensionNum = static_cast<uint32_t>(instanceExtensions.size());
		desc.vkExtensions.deviceExtensions = deviceExtensions.data();
		desc.vkExtensions.deviceExtensionNum = static_cast<uint32_t>(deviceExtensions.size());
		desc.vkInstance = createInfo.Instance;
		desc.vkDevice = createInfo.Device;
		desc.vkPhysicalDevice = createInfo.PhysicalDevice;
		desc.queueFamilies = queueFamilies.data();
		desc.queueFamilyNum = static_cast<uint32_t>(queueFamilies.size());
		desc.minorVersion = static_cast<uint8_t>(createInfo.MinorVersion);
		desc.enableNRIValidation = createInfo.EnableValidation;

		nri::Device* device = nullptr;
		if (nri::nriCreateDeviceFromVKDevice(desc, device) != nri::Result::SUCCESS)
		{
			LUX_CORE_ERROR_TAG("Renderer", "[RHI] Failed to wrap the Vulkan device in NRI");
			return false;
		}

		s_Data = lnew RHIDeviceData();
		s_Data->Device = device;

		NRIInterface& api = s_Data->API;
		bool interfacesFound = nri::nriGetInterface(*device, NRI_INTERFACE(nri::CoreInterface), static_cast<nri::CoreInterface*>(&api)) == nri::Result::SUCCESS
			&& nri::nriGetInterface(*device, NRI_INTERFACE(nri::HelperInterface), static_cast<nri::HelperInterface*>(&api)) == nri::Result::SUCCESS
			&& nri::nriGetInterface(*device, NRI_INTERFACE(nri::WrapperVKInterface), static_cast<nri::WrapperVKInterface*>(&api)) == nri::Result::SUCCESS
			&& nri::nriGetInterface(*device, NRI_INTERFACE(nri::SwapChainInterface), static_cast<nri::SwapChainInterface*>(&api)) == nri::Result::SUCCESS;
		// Optional: failure only leaves the interface zeroed (SupportsRayQuery() is false).
		if (interfacesFound && api.GetDeviceDesc(*device).tiers.rayTracing >= 2)
			nri::nriGetInterface(*device, NRI_INTERFACE(nri::RayTracingInterface), static_cast<nri::RayTracingInterface*>(&api));
		if (interfacesFound && api.GetDeviceDesc(*device).features.meshShader)
			interfacesFound = nri::nriGetInterface(*device, NRI_INTERFACE(nri::MeshShaderInterface), static_cast<nri::MeshShaderInterface*>(&api)) == nri::Result::SUCCESS;

		if (!interfacesFound)
		{
			LUX_CORE_ERROR_TAG("Renderer", "[RHI] NRI is missing a required interface");
			Shutdown();
			return false;
		}
		s_Data->FragmentStorageAtomics = createInfo.FragmentStorageAtomics;
		s_Data->MaxIndirectDraws = createInfo.MaxIndirectDraws;
		// Query once at device creation. Coverage depth is sampled by a shader, never
		// resolved by the fixed-function depth resolve extension.
		const auto depthSupport = api.GetFormatSupport(*device, nri::Format::D32_SFLOAT);
		constexpr auto required = nri::FormatSupportBits::DEPTH_STENCIL_ATTACHMENT | nri::FormatSupportBits::TEXTURE;
		if ((depthSupport & required) == static_cast<uint32_t>(required))
		{
			if (depthSupport & nri::FormatSupportBits::MULTISAMPLE_2X)
				s_Data->VisibilitySamples |= 2u;
			if (depthSupport & nri::FormatSupportBits::MULTISAMPLE_4X)
				s_Data->VisibilitySamples |= 4u;
			if (depthSupport & nri::FormatSupportBits::MULTISAMPLE_8X)
				s_Data->VisibilitySamples |= 8u;
		}
#if defined(VK_EXT_ray_tracing_invocation_reorder)
		s_Data->ShaderExecutionReordering = api.CreateRayTracingPipeline && api.CmdDispatchRays &&
			std::find(createInfo.DeviceExtensions.begin(), createInfo.DeviceExtensions.end(),
				VK_EXT_RAY_TRACING_INVOCATION_REORDER_EXTENSION_NAME) != createInfo.DeviceExtensions.end();
#endif

		CreatePipelineCache(api, *device);

		for (size_t i = 0; i < k_QueueTypes.size(); i++)
		{
			if (createInfo.QueueFamilies[i] >= 0 && api.GetQueue(*device, k_QueueTypes[i], 0, s_Data->Queues[i]) != nri::Result::SUCCESS)
				s_Data->Queues[i] = nullptr;
		}

		if (!s_Data->Queues[static_cast<size_t>(GPUQueue::Graphics)])
		{
			LUX_CORE_ERROR_TAG("Renderer", "[RHI] NRI has no graphics queue");
			Shutdown();
			return false;
		}

		LogDeviceDesc(api.GetDeviceDesc(*device));
		return true;
	}

	void RHIDevice::Shutdown()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		if (!s_Data)
			return;

		// A worker is inside a driver call that cannot be cancelled; the device must outlive it. What is only
		// queued is dropped: nothing will draw with it.
		{
			{
				std::scoped_lock lock(s_Data->PoolMutex);
				s_Data->PoolJobs.clear();
				s_Data->PoolStop = true;
			}
			s_Data->PoolWake.notify_all();
			for (std::thread& thread : s_Data->PoolThreads)
				thread.join();
			s_Data->PoolThreads.clear();
		}
		for (auto& [shader, entry] : s_Data->Warm)
		{
			if (entry->Worker.joinable())
				entry->Worker.join();
		}
		s_Data->Warm.clear();

		FlushPipelineCache();
		if (s_Data->PipelineCache)
			s_Data->API.DestroyPipelineCache(s_Data->PipelineCache);
		s_Data->PipelineCache = nullptr;

		if (const size_t leaked = ReportLiveNRIResources())
			LUX_CORE_ERROR_TAG("Renderer", "[RHI] {} NRI texture(s)/buffer(s) outlive the device", leaked);
		nri::nriDestroyDevice(s_Data->Device);
		ldelete s_Data;
		s_Data = nullptr;
	}

	bool RHIDevice::IsInitialized()
	{
		return s_Data != nullptr;
	}

	nri::Device& RHIDevice::Get()
	{
		LUX_CORE_ASSERT(s_Data, "RHIDevice is not initialized");
		return *s_Data->Device;
	}

	const NRIInterface& RHIDevice::API()
	{
		LUX_CORE_ASSERT(s_Data, "RHIDevice is not initialized");
		return s_Data->API;
	}

	nri::Queue* RHIDevice::GetQueue(GPUQueue queue)
	{
		LUX_CORE_ASSERT(s_Data, "RHIDevice is not initialized");
		return s_Data->Queues[static_cast<size_t>(queue)];
	}

	nri::PipelineCache* RHIDevice::GetPipelineCache()
	{
		return s_Data ? s_Data->PipelineCache : nullptr;
	}

	void RHIDevice::NotePipelineCreated(double milliseconds)
	{
		if (milliseconds >= 250.0)
			FlushPipelineCache();
	}

	void RHIDevice::FlushPipelineCache()
	{
		if (!s_Data || !s_Data->PipelineCache)
			return;

		// A flush must not overlap a creation using the cache (NRI), and must not make the caller wait out a
		// 35 s compile: skip when one is running. Shutdown has joined every worker first, so it gets the lock.
		std::unique_lock lock(s_Data->PipelineCacheMutex, std::try_to_lock);
		if (!lock.owns_lock())
			return;

		uint64_t size = 0;
		if (s_Data->API.GetPipelineCacheData(*s_Data->PipelineCache, nullptr, size) != nri::Result::SUCCESS || size == 0 || size == s_Data->PipelineCacheSavedSize)
			return;

		std::vector<char> blob(static_cast<size_t>(size));
		if (s_Data->API.GetPipelineCacheData(*s_Data->PipelineCache, blob.data(), size) != nri::Result::SUCCESS || size == 0)
			return;

		std::error_code error;
		std::filesystem::create_directories(s_Data->PipelineCachePath.parent_path(), error);
		if (FileSystem::WriteFileAtomically(s_Data->PipelineCachePath, std::string_view(blob.data(), static_cast<size_t>(size)), true))
		{
			s_Data->PipelineCacheSavedSize = size;
			LUX_CORE_INFO_TAG("Renderer", "[RHI] Pipeline cache saved: {:.2f} MiB", static_cast<double>(size) / (1024.0 * 1024.0));
		}
	}

	std::shared_lock<std::shared_mutex> RHIDevice::LockPipelineCreation()
	{
		static std::shared_mutex s_NoDevice;
		return std::shared_lock<std::shared_mutex>(s_Data ? s_Data->PipelineCacheMutex : s_NoDevice);
	}

	std::unique_lock<std::shared_mutex> RHIDevice::TryLockPipelineCreationExclusive()
	{
		static std::shared_mutex s_NoDevice;
		return std::unique_lock<std::shared_mutex>(s_Data ? s_Data->PipelineCacheMutex : s_NoDevice, std::try_to_lock);
	}

	std::unique_lock<std::shared_mutex> RHIDevice::LockPipelineCreationExclusive()
	{
		static std::shared_mutex s_NoDevice;
		return std::unique_lock<std::shared_mutex>(s_Data ? s_Data->PipelineCacheMutex : s_NoDevice);
	}

	bool RHIDevice::AsyncPipelineCreation()
	{
		// LUX_ASYNC_PIPELINES=1 forces it from the first frame (tests of the adoption path).
		static const bool s_Forced = []() { const char* value = std::getenv("LUX_ASYNC_PIPELINES"); return value && value[0] == '1'; }();
		return s_Data && (s_Forced || (!s_Data->SynchronousWarmup
			&& (s_Data->ForceAsync.load(std::memory_order_relaxed) || s_Data->FramesPresented.load(std::memory_order_relaxed) >= 3)));
	}

	void RHIDevice::ForceAsyncPipelineCreation()
	{
		if (s_Data)
			s_Data->ForceAsync.store(true, std::memory_order_relaxed);
	}

	uint32_t RHIDevice::PendingPipelineCount()
	{
		return s_Data ? s_Data->PoolPending.load(std::memory_order_acquire) : 0;
	}

	void RHIDevice::NoteFramePresented()
	{
		if (s_Data && s_Data->FramesPresented.load(std::memory_order_relaxed) < 1000)
			s_Data->FramesPresented.fetch_add(1, std::memory_order_relaxed);
	}

	void RHIDevice::SetSynchronousPipelineWarmup(bool synchronous)
	{
		if (s_Data)
			s_Data->SynchronousWarmup = synchronous;
	}

	void RHIDevice::EnqueueBackgroundCompile(std::function<void()> job)
	{
		if (!s_Data)
		{
			job();
			return;
		}

		const uint32_t poolSize = std::clamp(std::thread::hardware_concurrency() / 2, 2u, 8u);
		{
			std::scoped_lock lock(s_Data->PoolMutex);
			s_Data->PoolJobs.push_back(std::move(job));
			s_Data->PoolPending.fetch_add(1, std::memory_order_acq_rel);
			// A thread for every queued job that has no idle one to take it, up to the pool size.
			if (s_Data->PoolIdle < s_Data->PoolJobs.size() && s_Data->PoolThreads.size() < poolSize)
			{
				s_Data->PoolThreads.emplace_back([data = s_Data]()
				{
					std::unique_lock lock(data->PoolMutex);
					for (;;)
					{
						if (data->PoolJobs.empty())
						{
							if (data->PoolStop)
								return;
							data->PoolIdle++;
							data->PoolWake.wait(lock);
							data->PoolIdle--;
							continue;
						}
						std::function<void()> next = std::move(data->PoolJobs.front());
						data->PoolJobs.pop_front();
						lock.unlock();
						next();
						data->PoolPending.fetch_sub(1, std::memory_order_acq_rel);
						lock.lock();
					}
				});
			}
		}
		s_Data->PoolWake.notify_one();
	}

	uint32_t RHIDevice::BackgroundCompileCount()
	{
		if (!s_Data)
			return 0;
		return s_Data->PoolPending.load(std::memory_order_acquire) + WarmingPipelineCount();
	}

	uint32_t RHIDevice::WarmingPipelineCount()
	{
		if (!s_Data)
			return 0;
		std::scoped_lock lock(s_Data->WarmMutex);
		uint32_t count = 0;
		for (const auto& [shader, entry] : s_Data->Warm)
			if (entry->State.load(std::memory_order_acquire) == 0)
				count++;
		return count;
	}

	RHIDevice::PipelineWarmState RHIDevice::WarmComputePipeline(const Ref<RHIShader>& shader)
	{
		if (!s_Data || !shader)
			return PipelineWarmState::Failed;

		nri::PipelineLayout* layout = shader->GetNRIPipelineLayout();
		const std::vector<uint32_t>& spirv = shader->GetSPIRV(ShaderStage::Compute);
		// A ray-generation shader (the path tracer's reordering pipeline) warms its ray-tracing pipeline instead.
		constexpr std::array rtStages = { ShaderStage::RayGeneration, ShaderStage::Miss, ShaderStage::ClosestHit };
		const bool rayTracing = spirv.empty() && !shader->GetSPIRV(ShaderStage::RayGeneration).empty() && s_Data->API.CreateRayTracingPipeline;
		if (!layout || (spirv.empty() && !rayTracing))
			return PipelineWarmState::Failed;
		std::array<std::vector<uint32_t>, 3> rtCode;
		if (rayTracing)
		{
			for (size_t i = 0; i < rtStages.size(); i++)
			{
				rtCode[i] = shader->GetSPIRV(rtStages[i]);
				if (rtCode[i].empty())
					return PipelineWarmState::Failed;
			}
		}

		// FNV-1a over the code and the name.
		uint64_t key = 1469598103934665603ull;
		for (const uint32_t word : spirv)
			key = (key ^ word) * 1099511628211ull;
		for (const auto& code : rtCode)
			for (const uint32_t word : code)
				key = (key ^ word) * 1099511628211ull;
		for (const char character : shader->GetName())
			key = (key ^ static_cast<uint8_t>(character)) * 1099511628211ull;

		RHIDeviceData::WarmEntry* entry = nullptr;
		{
			std::scoped_lock lock(s_Data->WarmMutex);
			auto it = s_Data->Warm.find(key);
			if (it != s_Data->Warm.end())
			{
				const uint8_t state = it->second->State.load(std::memory_order_acquire);
				return state == 0 ? PipelineWarmState::Compiling : (state == 1 ? PipelineWarmState::Ready : PipelineWarmState::Failed);
			}
			entry = s_Data->Warm.emplace(key, std::make_unique<RHIDeviceData::WarmEntry>()).first->second.get();
		}

		// The worker owns a copy of everything it reads and holds no Ref: the shader may be reloaded, or freed,
		// while a compile that cannot be cancelled is still running.
		const auto compile = [name = shader->GetName(), code = spirv, rtCode = std::move(rtCode), rayTracing, layout, entry]()
		{
			if (rayTracing)
			{
				constexpr std::array nriStages = { nri::StageBits::RAYGEN_SHADER, nri::StageBits::MISS_SHADER, nri::StageBits::CLOSEST_HIT_SHADER };
				std::array<nri::ShaderDesc, 3> shaders = {};
				std::array<nri::ShaderGroupDesc, 3> groups = {};
				for (uint32_t i = 0; i < 3; i++)
				{
					shaders[i] = { nriStages[i], rtCode[i].data(), rtCode[i].size() * sizeof(uint32_t), "main" };
					groups[i].shaderIndices[0] = i + 1;
				}
				const nri::ShaderLibraryDesc library{ shaders.data(), 3 };
				nri::RayTracingPipelineDesc desc = {};
				desc.pipelineLayout = layout;
				desc.shaderLibrary = &library;
				desc.shaderGroups = groups.data();
				desc.shaderGroupNum = 3;
				desc.recursionMaxDepth = 1;
				desc.rayPayloadMaxSize = 2 * sizeof(glm::uvec4);
				desc.rayHitAttributeMaxSize = sizeof(glm::vec2);
				desc.cache = s_Data->PipelineCache;
				nri::Pipeline* pipeline = nullptr;
				const auto start = std::chrono::steady_clock::now();
				bool ok;
				{
					auto creation = LockPipelineCreation();
					ok = s_Data->API.CreateRayTracingPipeline(*s_Data->Device, desc, pipeline) == nri::Result::SUCCESS;
				}
				const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
				if (pipeline)
					s_Data->API.DestroyPipeline(pipeline);
				if (seconds >= 1.0)
					LUX_CORE_INFO_TAG("Renderer", "[PipelineWarmup] {} compiled in {:.1f} s", name, seconds);
				NotePipelineCreated(seconds * 1000.0);
				entry->State.store(ok ? 1 : 2, std::memory_order_release);
				return;
			}

			nri::ComputePipelineDesc desc = {};
			desc.pipelineLayout = layout;
			desc.shader.stage = nri::StageBits::COMPUTE_SHADER;
			desc.shader.bytecode = code.data();
			desc.shader.size = code.size() * sizeof(uint32_t);
			desc.shader.entryPointName = "main";
			desc.cache = s_Data->PipelineCache;

			nri::Pipeline* pipeline = nullptr;
			const auto start = std::chrono::steady_clock::now();
			bool ok;
			{
				auto creation = LockPipelineCreation();
				ok = s_Data->API.CreateComputePipeline(*s_Data->Device, desc, pipeline) == nri::Result::SUCCESS;
			}
			const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
			if (pipeline)
				s_Data->API.DestroyPipeline(pipeline);
			if (seconds >= 1.0)
				LUX_CORE_INFO_TAG("Renderer", "[PipelineWarmup] {} compiled in {:.1f} s", name, seconds);
			NotePipelineCreated(seconds * 1000.0);
			entry->State.store(ok ? 1 : 2, std::memory_order_release);
		};

		if (s_Data->SynchronousWarmup)
		{
			compile();
			return entry->State.load(std::memory_order_acquire) == 1 ? PipelineWarmState::Ready : PipelineWarmState::Failed;
		}

		LUX_CORE_INFO_TAG("Renderer", "[PipelineWarmup] compiling {} in the background", shader->GetName());
		entry->Worker = std::thread(compile);
		return PipelineWarmState::Compiling;
	}

	bool RHIDevice::SupportsRayQuery()
	{
		return s_Data && s_Data->API.GetDeviceDesc(*s_Data->Device).tiers.rayTracing >= 2 && s_Data->API.CreateAccelerationStructure != nullptr;
	}

	bool RHIDevice::SupportsShaderExecutionReordering()
	{
		return s_Data && s_Data->ShaderExecutionReordering;
	}

	uint32_t RHIDevice::MaxIndirectDraws()
	{
		return s_Data ? s_Data->MaxIndirectDraws : 1u;
	}

	uint32_t RHIDevice::ResolveVisibilitySamples(uint32_t requested)
	{
		if (!s_Data || (requested != 2 && requested != 4 && requested != 8))
			return 1;
		// The requested count, or the most the device has below it.
		uint32_t samples = requested;
		while (samples > 1 && !(s_Data->VisibilitySamples & samples))
			samples /= 2;
		return samples;
	}

	bool RHIDevice::SupportsFragmentStorageAtomics()
	{
		return s_Data && s_Data->FragmentStorageAtomics;
	}

	const nri::DeviceDesc& RHIDevice::GetDesc()
	{
		LUX_CORE_ASSERT(s_Data, "RHIDevice is not initialized");
		return s_Data->API.GetDeviceDesc(*s_Data->Device);
	}

	bool RHIDevice::RunSelfTest()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		LUX_CORE_VERIFY(s_Data, "RHIDevice is not initialized");

		const NRIInterface& api = s_Data->API;
		nri::Device& device = *s_Data->Device;
		nri::Queue& queue = *s_Data->Queues[static_cast<size_t>(GPUQueue::Graphics)];

		nri::Buffer* buffer = nullptr;
		nri::Texture* texture = nullptr;
		nri::Descriptor* textureView = nullptr;
		nri::CommandAllocator* commandAllocator = nullptr;
		nri::CommandBuffer* commandBuffer = nullptr;
		nri::Fence* fence = nullptr;

		// Every step logs its own failure; whatever was created is destroyed below on every path.
		const bool passed = [&]()
		{
			nri::BufferDesc bufferDesc = {};
			bufferDesc.size = k_SelfTestBufferSize;
			bufferDesc.usage = nri::BufferUsageBits::SHADER_RESOURCE_STORAGE;
			if (!Succeeded(api.CreateCommittedBuffer(device, nri::MemoryLocation::DEVICE, 0.0f, bufferDesc, buffer), "CreateCommittedBuffer"))
				return false;

			nri::TextureDesc textureDesc = {};
			textureDesc.type = nri::TextureType::TEXTURE_2D;
			textureDesc.usage = nri::TextureUsageBits::SHADER_RESOURCE;
			textureDesc.format = nri::Format::RGBA8_UNORM;
			textureDesc.width = k_SelfTestTextureSize;
			textureDesc.height = k_SelfTestTextureSize;
			textureDesc.depth = 1;
			textureDesc.mipNum = 1;
			textureDesc.layerNum = 1;
			textureDesc.sampleNum = 1;
			if (!Succeeded(api.CreateCommittedTexture(device, nri::MemoryLocation::DEVICE, 0.0f, textureDesc, texture), "CreateCommittedTexture"))
				return false;

			nri::TextureViewDesc viewDesc = {};
			viewDesc.texture = texture;
			viewDesc.type = nri::TextureView::TEXTURE;
			viewDesc.format = nri::Format::RGBA8_UNORM;
			viewDesc.mipNum = nri::REMAINING;
			viewDesc.layerNum = nri::REMAINING;
			if (!Succeeded(api.CreateTextureView(viewDesc, textureView), "CreateTextureView"))
				return false;

			if (!Succeeded(api.CreateCommandAllocator(queue, commandAllocator), "CreateCommandAllocator")
				|| !Succeeded(api.CreateCommandBuffer(*commandAllocator, commandBuffer), "CreateCommandBuffer")
				|| !Succeeded(api.CreateFence(device, 0, fence), "CreateFence"))
				return false;

			if (!Succeeded(api.BeginCommandBuffer(*commandBuffer, nullptr), "BeginCommandBuffer"))
				return false;

			nri::TextureBarrierDesc textureBarrier = {};
			textureBarrier.texture = texture;
			textureBarrier.before = { nri::AccessBits::NONE, nri::Layout::UNDEFINED, nri::StageBits::NONE };
			textureBarrier.after = { nri::AccessBits::SHADER_RESOURCE, nri::Layout::SHADER_RESOURCE, nri::StageBits::FRAGMENT_SHADER };
			textureBarrier.mipNum = nri::REMAINING;
			textureBarrier.layerNum = nri::REMAINING;

			nri::BarrierDesc barrierDesc = {};
			barrierDesc.textures = &textureBarrier;
			barrierDesc.textureNum = 1;
			api.CmdBarrier(*commandBuffer, barrierDesc);
			api.CmdZeroBuffer(*commandBuffer, *buffer, 0, nri::WHOLE_SIZE);

			if (!Succeeded(api.EndCommandBuffer(*commandBuffer), "EndCommandBuffer"))
				return false;

			nri::FenceSubmitDesc signal = {};
			signal.fence = fence;
			signal.value = 1;

			nri::QueueSubmitDesc submitDesc = {};
			submitDesc.commandBuffers = &commandBuffer;
			submitDesc.commandBufferNum = 1;
			submitDesc.signalFences = &signal;
			submitDesc.signalFenceNum = 1;

			// Every submission holds the queue lock (RHIQueueTimeline).
			RenderCommandBuffer::LockQueue();
			const nri::Result submitResult = api.QueueSubmit(queue, submitDesc);
			RenderCommandBuffer::UnlockQueue();
			if (!Succeeded(submitResult, "QueueSubmit"))
				return false;

			api.Wait(*fence, 1);
			return true;
		}();

		if (fence)
			api.DestroyFence(fence);
		if (commandBuffer)
			api.DestroyCommandBuffer(commandBuffer);
		if (commandAllocator)
			api.DestroyCommandAllocator(commandAllocator);
		if (textureView)
			api.DestroyDescriptor(textureView);
		if (texture)
			api.DestroyTexture(texture);
		if (buffer)
			api.DestroyBuffer(buffer);

		if (passed)
			LUX_CORE_INFO_TAG("Renderer", "[RHI] NRI self-test passed");
		return passed;
	}

}

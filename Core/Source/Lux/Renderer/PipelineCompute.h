// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Core/Base.h"
#include "Lux/Renderer/Shader.h"
#include "Lux/Renderer/RenderCommandBuffer.h"
#include "Lux/Renderer/StorageBuffer.h"
#include "Lux/Renderer/StorageBufferSet.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

namespace nri {
	struct Pipeline;
	struct DispatchRaysDesc;
}

namespace Lux {

	class PipelineCompute : public RefCounted
	{
	public:
		static Ref<PipelineCompute> Create(Ref<Shader> computeShader) { return Ref<PipelineCompute>::Create(computeShader); }

		void BufferMemoryBarrier(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<StorageBuffer> storageBuffer, ResourceAccessFlags fromAccess, ResourceAccessFlags toAccess);
		void BufferMemoryBarrier(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<StorageBuffer> storageBuffer, PipelineStage fromStage, ResourceAccessFlags fromAccess, PipelineStage toStage, ResourceAccessFlags toAccess);

		// Resolve frame-indexed buffers on the render thread, matching the descriptors.
		void BufferMemoryBarrier(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<StorageBufferSet> storageBuffers, ResourceAccessFlags fromAccess, ResourceAccessFlags toAccess);
		void BufferMemoryBarrier(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<StorageBufferSet> storageBuffers, PipelineStage fromStage, ResourceAccessFlags fromAccess, PipelineStage toStage, ResourceAccessFlags toAccess);

		void ImageMemoryBarrier(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<Image2D> image, ResourceAccessFlags fromAccess, ResourceAccessFlags toAccess);
		void ImageMemoryBarrier(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<Image2D> image, PipelineStage fromStage, ResourceAccessFlags fromAccess, PipelineStage toStage, ResourceAccessFlags toAccess);

		void CreatePipeline();

		// The compute pipeline over the shader's NRI layout, recreated by CreatePipeline. Null if NRI
		// rejected it (logged). After the first frames a recreation (a shader reload) compiles on a worker
		// (RHIDevice::AsyncPipelineCreation): this is null, and IsNRIPipelinePending true, until it is done; the
		// first call after that adopts it. The pass that dispatches it is skipped meanwhile, without an error.
		// The first creation stays synchronous. A ray-generation pipeline compiles on the worker too; its shader binding
		// table is built when it is adopted.
		nri::Pipeline* GetNRIPipeline() const
		{
			if (m_AsyncPending.load(std::memory_order_acquire))
				const_cast<PipelineCompute*>(this)->AdoptAsyncPipeline();
			return m_NRIPipeline.load(std::memory_order_acquire);
		}
		bool IsNRIPipelinePending() const { return m_AsyncPending.load(std::memory_order_acquire) && !GetNRIPipeline(); }
		// Defined in PipelineCompute.cpp: one creation (public only so its free helper can name it).
		struct BuildData;
		struct AsyncBuild;
		nri::DispatchRaysDesc GetRayTracingDispatch(const glm::uvec3& dimensions) const;
		Ref<Shader> GetShader() const { return m_Shader; }
	public:
		PipelineCompute(Ref<Shader> computeShader);
		~PipelineCompute();
	private:
		void RT_CreatePipeline(bool allowAsync);
		static void RT_BufferMemoryBarrier(Ref<RenderCommandBuffer> renderCommandBuffer, Ref<StorageBuffer> storageBuffer, ResourceAccessFlags toAccess, const std::string& markerName);
		void CreateNRIPipeline(bool allowAsync);
		void CreateNRIRayTracingPipeline(const RHIShader& shader, bool allowAsync);
		// The half of a ray-generation pipeline that needs the render thread: the shader binding table.
		bool BuildShaderBindingTable(const std::string& name, uint32_t groupCount);
		void ReleaseNRIPipeline();
		void AdoptBuilt(BuildData& build);
		void AdoptAsyncPipeline();
		void AbandonAsyncBuild();
	private:
		Ref<Shader> m_Shader;
		std::atomic<nri::Pipeline*> m_NRIPipeline{ nullptr };
		std::atomic<bool> m_AsyncPending{ false };
		std::mutex m_AsyncMutex;
		std::shared_ptr<AsyncBuild> m_Async;
		NRIBuffer m_ShaderBindingTable;
		uint64_t m_ShaderBindingTableOffset = 0;
		uint32_t m_ShaderBindingTableStride = 0;
	};

}

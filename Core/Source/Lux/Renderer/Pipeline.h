// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Core/Ref.h"

#include "Lux/Renderer/VertexBuffer.h"
#include "Lux/Renderer/Shader.h"
#include "Lux/Renderer/UniformBuffer.h"
#include "Lux/Renderer/IndexBuffer.h"
#include "Lux/Renderer/Framebuffer.h"
#include "Lux/Renderer/Material.h"

#include "PipelineSpecification.h"


#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

namespace nri {
	struct Pipeline;
}

namespace Lux {

	class Pipeline : public RefCounted
	{
	public:
		static Ref<Pipeline> Create(const PipelineSpecification& spec) { return Ref<Pipeline>::Create(spec); }

		PipelineSpecification& GetSpecification() { return m_Specification; }
		const PipelineSpecification& GetSpecification() const { return m_Specification; }

		// The NRI pipeline: built from the specification over the shader's NRI layout, for the target
		// framebuffer's formats, and recreated by Invalidate. A shader with a mesh stage makes a
		// mesh-shader pipeline. Null if NRI cannot express or create it (logged).
		// After the first frames a (re)creation compiles on a worker (RHIDevice::AsyncPipelineCreation): this is
		// null, and IsNRIPipelinePending true, until it is done; the first call after that adopts it. The pass
		// that records with it is skipped meanwhile, without an error.
		nri::Pipeline* GetNRIPipeline() const
		{
			if (m_AsyncPending.load(std::memory_order_acquire))
				const_cast<Pipeline*>(this)->AdoptAsyncPipeline();
			return m_NRIPipeline.load(std::memory_order_acquire);
		}
		bool IsNRIPipelinePending() const { return m_AsyncPending.load(std::memory_order_acquire) && !GetNRIPipeline(); }
		bool IsMeshletPipeline() const { return m_IsMeshletPipeline && GetNRIPipeline(); }

		// Defined in Pipeline.cpp: the state of one pipeline creation (public only so its free helper can name it).
		struct BuildData;
		struct AsyncBuild;
		// Whether the NRI pipeline takes its shading rate dynamically, and the stride of vertex buffer
		// `slot` (NRI vertex strides are dynamic, set with the buffers).
		bool HasNRIDynamicShadingRate() const { return m_NRIDynamicShadingRate; }
		uint32_t GetNRIVertexStride(uint32_t slot) const { return slot < m_NRIVertexStrides.size() ? m_NRIVertexStrides[slot] : 0; }

		void Invalidate();
		void RT_Invalidate();

		Ref<Shader> GetShader() const { return m_Specification.Shader; }

		// Line pipelines take their width when a pass opens (the NRI fork's LUX-1).
		bool IsDynamicLineWidth() const;

	public:
		Pipeline(const PipelineSpecification& spec);

		virtual ~Pipeline();
	private:
		void ReleaseNRIPipeline();
		void AdoptBuilt(BuildData& build);
		void AdoptAsyncPipeline();
		void ReapRetiredBuilds(bool wait);
	private:
		std::atomic<nri::Pipeline*> m_NRIPipeline{ nullptr };
		std::atomic<bool> m_AsyncPending{ false };
		std::mutex m_AsyncMutex;
		std::shared_ptr<AsyncBuild> m_Async;
		std::vector<std::shared_ptr<AsyncBuild>> m_Retired;
		bool m_IsMeshletPipeline = false;
		bool m_NRIDynamicShadingRate = false;
		std::array<uint32_t, MaxVertexAttributes> m_NRIVertexStrides = {};
		PipelineSpecification m_Specification;
	};

}

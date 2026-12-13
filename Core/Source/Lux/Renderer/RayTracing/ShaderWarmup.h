// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

// The first compile of a ray-query compute pipeline takes seconds to minutes in the driver
// (RTGITraceReSTIR: 106 s cold). Run on the thread that draws, it froze the editor each time a
// ray-tracing option was first switched on. RayTracingShadersReady starts that compile on a worker
// (RHIDevice::WarmComputePipeline, which fills the persistent pipeline cache) and says whether it
// has finished, so an Ensure function can return false, with no failure latched, until then and
// keep drawing without the feature. Once it is ready, the pipeline the Ensure function creates is a cache hit.

#include "Lux/Renderer/RHI/RHIDevice.h"
#include "Lux/Renderer/RHI/RHIShader.h"
#include "Lux/Renderer/Renderer.h"
#include "Lux/Renderer/Shader.h"

#include <initializer_list>

namespace Lux {

	// Names must already be loaded into the shader library. True when none is still compiling.
	inline bool RayTracingShadersReady(std::initializer_list<const char*> names)
	{
		auto library = Renderer::GetShaderLibrary();
		bool ready = true;
		for (const char* name : names)
		{
			if (!library->GetShaders().contains(name))
				continue;
			if (RHIDevice::WarmComputePipeline(library->Get(name).As<RHIShader>()) == RHIDevice::PipelineWarmState::Compiling)
				ready = false;
		}
		return ready;
	}

}

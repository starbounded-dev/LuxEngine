// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Renderer/ComputePass.h"
#include "Lux/Renderer/Image.h"
#include "Lux/Renderer/RenderCommandBuffer.h"
#include "Lux/Renderer/StorageBufferSet.h"

#include <glm/glm.hpp>

namespace Lux {

	// The Navier-Stokes solver of CloudFluid.glsl: one cloud at a time, a few time steps per frame, so growing a
	// cloud does not stall a frame. Publish writes the result into that cloud's slab of the shape atlas; a cloud
	// that keeps evolving would call Step and Publish every frame instead. The grids exist only while a cloud grows.
	class CloudFluidSim
	{
	public:
		struct Settings
		{
			uint32_t CloudIndex = 0; // entry in CloudData
			uint32_t Seed = 1;
			uint32_t Steps = 120;
			float Turbulence = 0.5f;
		};

		// cloudBuffer and ellipsoidBuffer are CloudDensity.glslh's; shapeVolume is the atlas to publish into.
		CloudFluidSim(const Ref<StorageBufferSet>& cloudBuffer, const Ref<StorageBufferSet>& ellipsoidBuffer, const Ref<Image2D>& shapeVolume);

		void Begin(const Settings& settings);
		void Cancel();
		void SetCloudIndex(uint32_t index) { m_Settings.CloudIndex = index; } // it moves when other clouds come and go
		// Main thread. Records up to maxSteps steps, and publishes once the last one is done.
		// Returns true on the call that publishes.
		bool Advance(Ref<RenderCommandBuffer> commandBuffer, uint32_t maxSteps);
		bool IsActive() const { return m_Active; }

	private:
		Ref<StorageBufferSet> m_CloudBuffer;
		Ref<StorageBufferSet> m_EllipsoidBuffer;
		Ref<Image2D> m_ShapeVolume;
		Ref<StorageBuffer> m_State; // only while growing
		Ref<PipelineCompute> m_Pipeline; // built once; the pass and grids come and go
		Ref<ComputePass> m_Pass;
		Settings m_Settings;
		uint32_t m_Step = 0;
		bool m_Active = false;
		bool m_Initialized = false;
	};

}

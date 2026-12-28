// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "CloudGPUData.h"

#include "Lux/Renderer/ComputePass.h"
#include "Lux/Renderer/Image.h"
#include "Lux/Renderer/RenderCommandBuffer.h"
#include "Lux/Renderer/StorageBufferSet.h"

#include <span>

namespace Lux {

	// The GPU data every cloud pass reads: the cloud and ellipsoid buffers and the noise volume. SceneRenderer
	// owns one only while the scene has clouds, so a scene without them costs nothing.
	class CloudRenderer : public RefCounted
	{
	public:
		CloudRenderer();

		// Main thread, once per frame before any pass that reads the data. windTime is seconds of wind drift.
		void Update(Ref<RenderCommandBuffer> commandBuffer, const std::vector<SceneRendererCloud>& clouds, float windTime);

		// Binds CloudData, CloudEllipsoidData, u_CloudNoise and r_RepeatSampler (CloudDensity.glslh).
		void Bind(Ref<ComputePass> pass) const;

		bool IsValid() const { return m_Valid; }
		uint32_t GetCloudCount() const { return m_CloudCount; }
		const Ref<Image2D>& GetNoiseVolume() const { return m_NoiseVolume; }

		// The packed clouds and ellipsoids with no wind drift, for accumulation signatures; hash GetWindTime too.
		std::span<const uint8_t> GetSignatureData() const { return m_SignatureData; }
		float GetWindTime() const { return m_WindTime; }

	private:
		Ref<StorageBufferSet> m_CloudBuffer;
		Ref<StorageBufferSet> m_EllipsoidBuffer;
		Ref<Image2D> m_NoiseVolume;
		Ref<ComputePass> m_NoiseBakePass;
		std::vector<uint8_t> m_SignatureData;
		uint32_t m_CloudCount = 0;
		float m_WindTime = 0.0f;
		bool m_NoiseBaked = false;
		bool m_Valid = false;
	};

}

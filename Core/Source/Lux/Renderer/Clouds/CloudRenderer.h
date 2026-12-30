// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "CloudFluidSim.h"
#include "CloudGPUData.h"

#include "Lux/Renderer/ComputePass.h"
#include "Lux/Renderer/Image.h"
#include "Lux/Renderer/RenderCommandBuffer.h"
#include "Lux/Renderer/StorageBufferSet.h"

#include <array>
#include <memory>
#include <span>

namespace Lux {

	// The GPU data every cloud pass reads: the cloud and ellipsoid buffers and the noise volume. SceneRenderer
	// owns one only while the scene has clouds, so a scene without them costs nothing.
	class CloudRenderer : public RefCounted
	{
	public:
		CloudRenderer();

		// Main thread, once per frame before any pass that reads the data. windTime is seconds of wind drift;
		// sunDirection points toward the sun. Rebuilds the light volumes whose inputs changed, this frame.
		void Update(Ref<RenderCommandBuffer> commandBuffer, const std::vector<SceneRendererCloud>& clouds, const CloudLayerSettings& layers, float windTime,
			const glm::vec3& sunDirection, uint32_t lightVolumeSize, const glm::vec4& view, const CloudRawEdits& raw);

		// What the shaders were last given, for the cloud panel.
		const GPUCloudLayers& GetLayerData() const { return m_LayerData; }
		const std::vector<std::pair<uint64_t, GPUCloud>>& GetCloudData() const { return m_CloudData; }

		// CloudDensity.glslh's CloudData.
		const Ref<StorageBufferSet>& GetCloudBuffer() const { return m_CloudBuffer; }
		// CloudLayer.glslh's CloudLayerData.
		const Ref<StorageBufferSet>& GetLayerBuffer() const { return m_LayerBuffer; }

		// Binds CloudData, CloudEllipsoidData, u_CloudNoise and r_RepeatSampler (CloudDensity.glslh).
		void Bind(Ref<ComputePass> pass) const;

		// Optical depth toward the sun, MaxClouds volumes stacked along z (CloudSunlight.glslh).
		const Ref<Image2D>& GetLightVolume() const { return m_LightVolume; }
		bool IsValid() const { return m_Valid; }
		// The sky layers' cached lighting (CloudLightCache.glslh), and whether it has been filled.
		const Ref<Image2D>& GetLightCache() const { return m_LightCache; }
		bool HasLightCache() const { return m_LightCacheReady; }
		uint32_t GetCloudCount() const { return m_CloudCount; }
		const Ref<Image2D>& GetNoiseVolume() const { return m_NoiseVolume; }

		// The packed clouds and ellipsoids with no wind drift, for accumulation signatures; hash GetWindTime too.
		std::span<const uint8_t> GetSignatureData() const { return m_SignatureData; }
		float GetWindTime() const { return m_WindTime; }

	private:
		void AdvanceFluid(Ref<RenderCommandBuffer> commandBuffer, const std::vector<SceneRendererCloud>& clouds, std::span<const int32_t> slots);

		Ref<StorageBufferSet> m_CloudBuffer;
		Ref<StorageBufferSet> m_EllipsoidBuffer;
		Ref<StorageBufferSet> m_LayerBuffer;
		Ref<Image2D> m_NoiseVolume;
		Ref<ComputePass> m_NoiseBakePass;
		Ref<Image2D> m_ShapeVolume; // each cloud's ellipsoid union, stacked along z
		Ref<ComputePass> m_ShapeBakePass;
		std::array<uint64_t, MaxClouds> m_ShapeHashes{};
		// A cloud keeps its atlas slot while it lives, so removing another does not grow it again.
		std::array<uint64_t, MaxClouds> m_SlotEntity{};
		std::array<bool, MaxClouds> m_SlotUsed{};
		std::unique_ptr<CloudFluidSim> m_Fluid;
		std::vector<uint32_t> m_FluidQueue; // slots waiting to grow
		int32_t m_FluidSlot = -1;           // the slot growing now
		uint32_t m_FluidPublishes = 0;
		Ref<Image2D> m_LightVolume;
		Ref<ComputePass> m_LightBakePass;
		std::array<uint64_t, MaxClouds> m_LightHashes{}; // the inputs each volume was baked from
		Ref<Image2D> m_LightCache;
		Ref<ComputePass> m_LightCachePass;
		uint64_t m_LightCacheHash = 0; // the layers it was filled from
		glm::vec3 m_LightCacheSun{ 0.0f }; // the sun at the last full refill
		uint32_t m_LightCacheRow = 0;
		glm::vec2 m_LightCacheCamera{ 0.0f };
		bool m_LightCacheReady = false;
		std::vector<uint8_t> m_SignatureData;
		uint32_t m_CloudCount = 0;
		GPUCloudLayers m_LayerData;
		std::vector<std::pair<uint64_t, GPUCloud>> m_CloudData;
		float m_WindTime = 0.0f;
		bool m_NoiseBaked = false;
		bool m_Valid = false;
	};

}

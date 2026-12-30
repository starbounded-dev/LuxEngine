// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "CloudRenderer.h"

#include "Lux/Renderer/Renderer.h"

#include <cstring>

namespace Lux {

	static constexpr uint32_t CloudNoiseSize = 64;
	static constexpr uint32_t CloudShapeSize = 64;

	static_assert(sizeof(GPUCloudEllipsoid) == 32);

	// CloudLightCache.glslh's sizes.
	static constexpr uint32_t LightCacheSize = 192, LightCacheHeights = 24, LightCacheRowsPerFrame = 8;

	CloudRenderer::CloudRenderer()
	{
		auto library = Renderer::GetShaderLibrary();
		if (!library->GetShaders().contains("CloudNoiseBake") || !library->GetShaders().contains("CloudLightVolume") || !library->GetShaders().contains("CloudShapeBake"))
		{
			LUX_CORE_ERROR_TAG("Renderer", "Clouds are unavailable because a cloud shader is missing");
			return;
		}

		StorageBufferSpecification bufferSpec;
		bufferSpec.DebugName = "Clouds";
		m_CloudBuffer = StorageBufferSet::Create(bufferSpec, CloudBufferHeaderSize + MaxClouds * sizeof(GPUCloud));
		bufferSpec.DebugName = "CloudEllipsoids";
		m_EllipsoidBuffer = StorageBufferSet::Create(bufferSpec, MaxClouds * MaxCloudEllipsoids * sizeof(GPUCloudEllipsoid));

		bufferSpec.DebugName = "CloudLayers";
		m_LayerBuffer = StorageBufferSet::Create(bufferSpec, sizeof(GPUCloudLayers));

		ImageSpecification noiseSpec;
		noiseSpec.DebugName = "CloudNoise";
		noiseSpec.Dimension = TextureDimension::Texture3D;
		noiseSpec.Format = ImageFormat::RED8UN;
		noiseSpec.Usage = ImageUsage::Storage;
		noiseSpec.Width = noiseSpec.Height = noiseSpec.Depth = CloudNoiseSize;
		m_NoiseVolume = Image2D::Create(noiseSpec);
		m_NoiseVolume->Invalidate();

		ComputePassSpecification passSpec;
		passSpec.DebugName = "CloudNoiseBake";
		passSpec.Pipeline = PipelineCompute::Create(library->Get("CloudNoiseBake"));
		m_NoiseBakePass = ComputePass::Create(passSpec);
		m_NoiseBakePass->SetInput("o_CloudNoise", m_NoiseVolume);
		if (!m_NoiseBakePass->Validate())
		{
			LUX_CORE_ERROR_TAG("Renderer", "CloudNoiseBake inputs do not match the compute pass");
			return;
		}
		m_NoiseBakePass->Bake();

		ImageSpecification shapeSpec;
		shapeSpec.DebugName = "CloudShape";
		shapeSpec.Dimension = TextureDimension::Texture3D;
		shapeSpec.Format = ImageFormat::RED8UN;
		shapeSpec.Usage = ImageUsage::Storage;
		shapeSpec.Width = shapeSpec.Height = CloudShapeSize;
		shapeSpec.Depth = CloudShapeSize * MaxClouds;
		m_ShapeVolume = Image2D::Create(shapeSpec);
		m_ShapeVolume->Invalidate();

		passSpec.DebugName = "CloudShapeBake";
		passSpec.Pipeline = PipelineCompute::Create(library->Get("CloudShapeBake"));
		m_ShapeBakePass = ComputePass::Create(passSpec);
		m_ShapeBakePass->SetInput("CloudData", m_CloudBuffer);
		m_ShapeBakePass->SetInput("CloudEllipsoidData", m_EllipsoidBuffer);
		m_ShapeBakePass->SetInput("o_CloudShapeVolume", m_ShapeVolume);
		m_ShapeBakePass->SetInput("u_CloudNoise", m_NoiseVolume);
		m_ShapeBakePass->SetInput("r_RepeatSampler", Renderer::GetRepeatSampler());
		if (!m_ShapeBakePass->Validate())
		{
			LUX_CORE_ERROR_TAG("Renderer", "CloudShapeBake inputs do not match the compute pass");
			return;
		}
		m_ShapeBakePass->Bake();
		m_Fluid = std::make_unique<CloudFluidSim>(m_CloudBuffer, m_EllipsoidBuffer, m_ShapeVolume);

		passSpec.DebugName = "CloudLightVolume";
		passSpec.Pipeline = PipelineCompute::Create(library->Get("CloudLightVolume"));
		m_LightBakePass = ComputePass::Create(passSpec);
		ImageSpecification cacheSpec;
		cacheSpec.DebugName = "CloudLightCache";
		cacheSpec.Dimension = TextureDimension::Texture3D;
		cacheSpec.Format = ImageFormat::RG16F;
		cacheSpec.Usage = ImageUsage::Storage;
		cacheSpec.Width = cacheSpec.Height = LightCacheSize;
		cacheSpec.Depth = LightCacheHeights * 3u;
		m_LightCache = Image2D::Create(cacheSpec);
		m_LightCache->Invalidate();
		passSpec.DebugName = "CloudLightCache";
		passSpec.Pipeline = PipelineCompute::Create(library->Get("CloudLightCache"));
		m_LightCachePass = ComputePass::Create(passSpec);
		m_LightCachePass->SetInput("CloudLayerData", m_LayerBuffer);
		m_LightCachePass->SetInput("u_CloudNoise", m_NoiseVolume);
		m_LightCachePass->SetInput("r_RepeatSampler", Renderer::GetRepeatSampler());
		m_LightCachePass->SetInput("o_CloudLightCache", m_LightCache);
		if (!m_LightCachePass->Validate())
		{
			LUX_CORE_ERROR_TAG("Renderer", "CloudLightCache inputs do not match the compute pass");
			return;
		}
		m_LightCachePass->Bake();
		m_Valid = true;
	}

	void CloudRenderer::Update(Ref<RenderCommandBuffer> commandBuffer, const std::vector<SceneRendererCloud>& clouds, const CloudLayerSettings& layers, float windTime,
		const glm::vec3& sunDirection, uint32_t lightVolumeSize, const glm::vec4& view, const CloudRawEdits& raw)
	{
		if (!m_Valid)
			return;

		const uint32_t size = std::clamp(lightVolumeSize, 8u, 64u);
		if (!m_LightVolume || m_LightVolume->GetWidth() != size)
		{
			ImageSpecification spec;
			spec.DebugName = "CloudLightVolume";
			spec.Dimension = TextureDimension::Texture3D;
			spec.Format = ImageFormat::RED16F; // optical depth: half precision is plenty
			spec.Usage = ImageUsage::Storage;
			spec.Width = spec.Height = size;
			spec.Depth = size * MaxClouds;
			const bool first = !m_LightVolume;
			m_LightVolume = Image2D::Create(spec);
			m_LightVolume->Invalidate();
			m_LightBakePass->SetInput("o_CloudLightVolume", m_LightVolume);
			if (first)
			{
				Bind(m_LightBakePass);
				if (!m_LightBakePass->Validate())
				{
					LUX_CORE_ERROR_TAG("Renderer", "CloudLightVolume inputs do not match the compute pass");
					m_Valid = false;
					return;
				}
				m_LightBakePass->Bake();
			}
			m_LightHashes.fill(0);
		}
		const bool shapeReady = !m_ShapeBakePass->GetPipeline()->IsNRIPipelinePending();
		const bool lightReady = shapeReady && !m_LightBakePass->GetPipeline()->IsNRIPipelinePending();
		std::vector<uint32_t> reshape;
		const glm::vec3 sun = glm::dot(sunDirection, sunDirection) > 0.0f ? glm::normalize(sunDirection) : glm::vec3(0.0f, 1.0f, 0.0f);
		std::vector<uint32_t> rebuild;

		m_CloudCount = static_cast<uint32_t>(std::min<size_t>(clouds.size(), MaxClouds));
		m_WindTime = windTime;

		std::vector<uint8_t> cloudBytes(CloudBufferHeaderSize + m_CloudCount * sizeof(GPUCloud));
		const glm::uvec4 header(m_CloudCount, 0u, 0u, 0u);
		std::memcpy(cloudBytes.data(), &header, sizeof(header));

		std::vector<GPUCloudEllipsoid> ellipsoids, unused;
		m_SignatureData.clear();

		std::array<int32_t, MaxClouds> slots;
		slots.fill(-1);
		std::array<bool, MaxClouds> taken{};
		for (uint32_t i = 0; i < m_CloudCount; i++)
			for (uint32_t slot = 0; slot < MaxClouds && slots[i] < 0; slot++)
				if (!taken[slot] && m_SlotUsed[slot] && m_SlotEntity[slot] == clouds[i].EntityID)
				{
					slots[i] = static_cast<int32_t>(slot);
					taken[slot] = true;
				}
		for (uint32_t i = 0; i < m_CloudCount; i++)
		{
			if (slots[i] >= 0)
				continue;
			uint32_t slot = 0;
			while (slot < MaxClouds && (taken[slot] || m_SlotUsed[slot]))
				slot++;
			if (slot == MaxClouds)
				for (slot = 0; taken[slot]; slot++) {}
			slots[i] = static_cast<int32_t>(slot);
			taken[slot] = true;
			m_SlotEntity[slot] = clouds[i].EntityID;
		}
		m_SlotUsed = taken;
		m_CloudData.clear();
		for (uint32_t i = 0; i < m_CloudCount; i++)
		{
			const uint32_t slot = static_cast<uint32_t>(slots[i]);
			GPUCloud packed = PackCloud(clouds[i], windTime, slot, ellipsoids);
			GPUCloud still = PackCloud(clouds[i], 0.0f, slot, unused);
			if (const auto edit = raw.Clouds.find(clouds[i].EntityID); edit != raw.Clouds.end())
			{
				std::memcpy(&packed.ExtentsSoftness, edit->second.data(), sizeof(edit->second));
				std::memcpy(&still.ExtentsSoftness, edit->second.data(), sizeof(edit->second));
			}
			m_CloudData.emplace_back(clouds[i].EntityID, packed);
			std::memcpy(cloudBytes.data() + CloudBufferHeaderSize + i * sizeof(GPUCloud), &packed, sizeof(packed));

			// Position and wind are left out: the volume is in the cloud's own space and uses the average noise.
			uint64_t hash = 14695981039346656037ull;
			const auto add = [&hash](const void* data, size_t length)
			{
				for (size_t b = 0; b < length; b++)
					hash = (hash ^ static_cast<const uint8_t*>(data)[b]) * 1099511628211ull;
			};
			const glm::mat3 rotationScale(still.WorldToLocal);
			const glm::vec3 localSun = rotationScale * sun;
			add(&localSun, sizeof(localSun));
			add(&still.ExtentsSoftness, sizeof(glm::vec4) * 3); // extents, softness, scattering, absorption, erosion
			add(ellipsoids.data() + packed.Range.x, packed.Range.y * sizeof(GPUCloudEllipsoid));
			// The shape depends on less than the light: the box, the softness, the ellipsoids and the slab.
			uint64_t shapeHash = 14695981039346656037ull;
			const auto addShape = [&shapeHash](const void* data, size_t length)
			{
				for (size_t b = 0; b < length; b++)
					shapeHash = (shapeHash ^ static_cast<const uint8_t*>(data)[b]) * 1099511628211ull;
			};
			addShape(&still.ExtentsSoftness, sizeof(still.ExtentsSoftness));
			addShape(ellipsoids.data() + packed.Range.x, packed.Range.y * sizeof(GPUCloudEllipsoid));
			const CloudFluidParams& fluid = clouds[i].Fluid;
			if (fluid.Enabled)
			{
				addShape(&fluid.Growth, sizeof(fluid.Growth));
				addShape(&fluid.Turbulence, sizeof(fluid.Turbulence));
				addShape(&clouds[i].Seed, sizeof(clouds[i].Seed));
			}
			if (shapeReady && m_ShapeHashes[slot] != shapeHash)
			{
				// The plain ellipsoid bake shows at once; a simulated cloud replaces it when it has grown.
				m_ShapeHashes[slot] = shapeHash;
				reshape.push_back(i);
				std::erase(m_FluidQueue, slot);
				if (m_FluidSlot == static_cast<int32_t>(slot))
				{
					m_Fluid->Cancel();
					m_FluidSlot = -1;
				}
				if (fluid.Enabled)
					m_FluidQueue.push_back(slot);
				m_LightHashes[slot] = 0;
			}
			if (lightReady && m_LightHashes[slot] != hash)
			{
				m_LightHashes[slot] = hash;
				rebuild.push_back(i);
			}

			const auto* bytes = reinterpret_cast<const uint8_t*>(&still);
			m_SignatureData.insert(m_SignatureData.end(), bytes, bytes + sizeof(still));
		}
		const auto* ellipsoidBytes = reinterpret_cast<const uint8_t*>(ellipsoids.data());
		m_SignatureData.insert(m_SignatureData.end(), ellipsoidBytes, ellipsoidBytes + ellipsoids.size() * sizeof(GPUCloudEllipsoid));

		// A dispatch with a pipeline still compiling is skipped, so wait for it or the noise stays empty.
		GPUCloudLayers packedLayers = PackCloudLayers(layers, windTime);
		GPUCloudLayers stillLayers = PackCloudLayers(layers, 0.0f);
		packedLayers.View = view;
		for (const auto& [index, values] : raw.Layers)
		{
			if (index >= packedLayers.Count.x || index >= 3u)
				continue;
			std::memcpy(&packedLayers.Layers[index], values.data(), sizeof(values));
			std::memcpy(&stillLayers.Layers[index], values.data(), sizeof(values));
		}
		if (const auto weather = raw.Weather.find(0u); weather != raw.Weather.end())
			packedLayers.Weather = stillLayers.Weather = weather->second[0];
		m_LayerData = packedLayers;

		// The light cache refreshes a few rows a frame, and in full when what it holds is from other layers or
		// another sun, or the camera jumped. Its shader works on the layers just packed.
		uint32_t cacheRow = 0, cacheRows = 0;
		if (packedLayers.Count.x > 0u && m_NoiseBaked && !m_LightCachePass->GetPipeline()->IsNRIPipelinePending())
		{
			uint64_t hash = 14695981039346656037ull;
			const auto add = [&hash](const void* data, size_t length)
			{
				for (size_t b = 0; b < length; b++)
					hash = (hash ^ static_cast<const uint8_t*>(data)[b]) * 1099511628211ull;
			};
			add(&stillLayers.Count, sizeof(stillLayers.Count));
			add(&stillLayers.Weather, sizeof(stillLayers.Weather));
			add(stillLayers.Layers, sizeof(stillLayers.Layers));
			const glm::vec2 camera(view.x, view.y);
			// A sun that creeps (a day cycle) is followed by the rows; only a jump of 3 degrees refills at once.
			const bool refill = !m_LightCacheReady || hash != m_LightCacheHash || glm::distance(camera, m_LightCacheCamera) > 3000.0f
				|| glm::dot(glm::vec3(sun), m_LightCacheSun) < 0.9986f;
			if (refill)
				m_LightCacheSun = glm::vec3(sun);
			m_LightCacheHash = hash;
			m_LightCacheCamera = camera;
			cacheRow = refill ? 0u : m_LightCacheRow;
			cacheRows = refill ? LightCacheSize : LightCacheRowsPerFrame;
			m_LightCacheRow = (cacheRow + cacheRows) % LightCacheSize;
			m_LightCacheReady = true;
		}
		else if (packedLayers.Count.x == 0u)
			m_LightCacheReady = false;
		stillLayers.View = { 0.0f, 0.0f, view.z, view.w }; // the camera restarts the accumulation by itself
		const auto* layerBytes = reinterpret_cast<const uint8_t*>(&stillLayers);
		m_SignatureData.insert(m_SignatureData.end(), layerBytes, layerBytes + sizeof(stillLayers));
		const auto* publishBytes = reinterpret_cast<const uint8_t*>(&m_FluidPublishes);
		m_SignatureData.insert(m_SignatureData.end(), publishBytes, publishBytes + sizeof(m_FluidPublishes));

		const bool bakeNoise = !m_NoiseBaked && !m_NoiseBakePass->GetPipeline()->IsNRIPipelinePending();
		m_NoiseBaked |= bakeNoise;
		// Samples taken before the volumes are baked must not stay in the path tracer's accumulation.
		m_SignatureData.push_back(static_cast<uint8_t>((shapeReady ? 1 : 0) | (m_NoiseBaked ? 2 : 0)));
		Renderer::Submit([commandBuffer, cloudBuffer = m_CloudBuffer, ellipsoidBuffer = m_EllipsoidBuffer,
			bakePass = m_NoiseBakePass, bakeNoise,
			shapePass = m_ShapeBakePass, reshape = std::move(reshape), lightPass = m_LightBakePass, rebuild = std::move(rebuild), cachePass = m_LightCachePass, cacheRow, cacheRows, sun, size, layerBuffer = m_LayerBuffer, packedLayers, cloudBytes = std::move(cloudBytes), ellipsoids = std::move(ellipsoids)]() mutable
		{
			layerBuffer->RT_Get()->RT_SetData(commandBuffer, &packedLayers, static_cast<uint32_t>(sizeof(packedLayers)));
			cloudBuffer->RT_Get()->RT_SetData(commandBuffer, cloudBytes.data(), static_cast<uint32_t>(cloudBytes.size()));
			if (!ellipsoids.empty())
				ellipsoidBuffer->RT_Get()->RT_SetData(commandBuffer, ellipsoids.data(),
					static_cast<uint32_t>(ellipsoids.size() * sizeof(GPUCloudEllipsoid)));
			if (bakeNoise)
			{
				Renderer::RT_BeginGPUPerfMarker(commandBuffer, "CloudNoiseBake");
				bakePass->Prepare();
				Renderer::RT_DispatchCompute(*commandBuffer, *bakePass, glm::uvec3(CloudNoiseSize / 4), Buffer());
				Renderer::RT_EndGPUPerfMarker(commandBuffer);
			}
			if (!reshape.empty())
			{
				Renderer::RT_BeginGPUPerfMarker(commandBuffer, "CloudShapeBake");
				shapePass->Prepare();
				for (const uint32_t cloud : reshape)
				{
					const glm::uvec4 target(cloud, CloudShapeSize, 0u, 0u);
					Renderer::RT_DispatchCompute(*commandBuffer, *shapePass, glm::uvec3(CloudShapeSize / 4), Buffer(&target, sizeof(target)));
				}
				Renderer::RT_EndGPUPerfMarker(commandBuffer);
			}
			if (!rebuild.empty())
			{
				Renderer::RT_BeginGPUPerfMarker(commandBuffer, "CloudLightVolume");
				lightPass->Prepare();
				for (const uint32_t cloud : rebuild)
				{
					const struct { glm::uvec4 Target; glm::vec4 Sun; } constants = { { cloud, size, 0u, 0u }, { sun, 0.0f } };
					Renderer::RT_DispatchCompute(*commandBuffer, *lightPass, glm::uvec3((size + 3u) / 4u), Buffer(&constants, sizeof(constants)));
				}
				Renderer::RT_EndGPUPerfMarker(commandBuffer);
			}
			if (cacheRows > 0u)
			{
				const struct { glm::vec4 Sun; glm::uvec4 Band; } constants = { { sun, 0.0f }, { cacheRow, 0u, 0u, 0u } };
				Renderer::RT_BeginGPUPerfMarker(commandBuffer, "CloudLightCache");
				cachePass->Prepare();
				Renderer::RT_DispatchCompute(*commandBuffer, *cachePass, glm::uvec3(LightCacheSize / 8u, cacheRows / 8u, LightCacheHeights * 3u / 4u), Buffer(&constants, sizeof(constants)));
				Renderer::RT_EndGPUPerfMarker(commandBuffer);
			}
		});
		AdvanceFluid(commandBuffer, clouds, slots);
	}

	// Grows one queued cloud at a time, a few steps per frame.
	void CloudRenderer::AdvanceFluid(Ref<RenderCommandBuffer> commandBuffer, const std::vector<SceneRendererCloud>& clouds, std::span<const int32_t> slots)
	{
		constexpr uint32_t StepsPerFrame = 4;
		const auto indexOfSlot = [&](uint32_t slot)
		{
			for (uint32_t i = 0; i < m_CloudCount; i++)
				if (slots[i] == static_cast<int32_t>(slot))
					return static_cast<int32_t>(i);
			return -1;
		};
		if (m_FluidSlot >= 0 && indexOfSlot(m_FluidSlot) < 0)
		{
			m_Fluid->Cancel();
			m_ShapeHashes[m_FluidSlot] = 0; // grow it again if it comes back
			m_FluidSlot = -1;
		}
		while (m_FluidSlot < 0 && !m_FluidQueue.empty())
		{
			const uint32_t slot = m_FluidQueue.front();
			m_FluidQueue.erase(m_FluidQueue.begin());
			const int32_t index = indexOfSlot(slot);
			if (index < 0)
			{
				m_ShapeHashes[slot] = 0;
				continue;
			}
			const SceneRendererCloud& cloud = clouds[index];
			m_Fluid->Begin({ static_cast<uint32_t>(index), cloud.Seed,
				static_cast<uint32_t>(40.0f + 160.0f * std::clamp(cloud.Fluid.Growth, 0.0f, 1.0f)),
				std::clamp(cloud.Fluid.Turbulence, 0.0f, 1.0f) });
			if (m_Fluid->IsActive())
				m_FluidSlot = static_cast<int32_t>(slot);
		}
		if (m_FluidSlot < 0)
			return;
		m_Fluid->SetCloudIndex(static_cast<uint32_t>(indexOfSlot(m_FluidSlot)));
		if (m_Fluid->Advance(commandBuffer, StepsPerFrame))
		{
			m_LightHashes[m_FluidSlot] = 0; // light the grown cloud next frame
			m_FluidPublishes++;
			m_FluidSlot = -1;
		}
	}

	void CloudRenderer::Bind(Ref<ComputePass> pass) const
	{
		pass->SetInput("CloudData", m_CloudBuffer);
		pass->SetInput("u_CloudNoise", m_NoiseVolume);
		pass->SetInput("u_CloudShapeVolume", m_ShapeVolume);
		pass->SetInput("r_LinearSampler", Renderer::GetClampSampler());
		pass->SetInput("r_RepeatSampler", Renderer::GetRepeatSampler());
	}

}

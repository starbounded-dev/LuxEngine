// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "CloudRenderer.h"

#include "Lux/Renderer/Renderer.h"

#include <cstring>

namespace Lux {

	static constexpr uint32_t CloudNoiseSize = 64;

	static_assert(sizeof(GPUCloudEllipsoid) == 32);

	CloudRenderer::CloudRenderer()
	{
		auto library = Renderer::GetShaderLibrary();
		if (!library->GetShaders().contains("CloudNoiseBake") || !library->GetShaders().contains("CloudLightVolume"))
		{
			LUX_CORE_ERROR_TAG("Renderer", "Clouds are unavailable because a cloud shader is missing");
			return;
		}

		StorageBufferSpecification bufferSpec;
		bufferSpec.DebugName = "Clouds";
		m_CloudBuffer = StorageBufferSet::Create(bufferSpec, CloudBufferHeaderSize + MaxClouds * sizeof(GPUCloud));
		bufferSpec.DebugName = "CloudEllipsoids";
		m_EllipsoidBuffer = StorageBufferSet::Create(bufferSpec, MaxClouds * MaxCloudEllipsoids * sizeof(GPUCloudEllipsoid));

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

		passSpec.DebugName = "CloudLightVolume";
		passSpec.Pipeline = PipelineCompute::Create(library->Get("CloudLightVolume"));
		m_LightBakePass = ComputePass::Create(passSpec);
		m_Valid = true;
	}

	void CloudRenderer::Update(Ref<RenderCommandBuffer> commandBuffer, const std::vector<SceneRendererCloud>& clouds, float windTime,
		const glm::vec3& sunDirection, uint32_t lightVolumeSize)
	{
		if (!m_Valid)
			return;

		const uint32_t size = std::clamp(lightVolumeSize, 8u, 64u);
		if (!m_LightVolume || m_LightVolume->GetWidth() != size)
		{
			ImageSpecification spec;
			spec.DebugName = "CloudLightVolume";
			spec.Dimension = TextureDimension::Texture3D;
			spec.Format = ImageFormat::RED32F;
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
		const bool lightReady = !m_LightBakePass->GetPipeline()->IsNRIPipelinePending();
		const glm::vec3 sun = glm::dot(sunDirection, sunDirection) > 0.0f ? glm::normalize(sunDirection) : glm::vec3(0.0f, 1.0f, 0.0f);
		std::vector<uint32_t> rebuild;

		m_CloudCount = static_cast<uint32_t>(std::min<size_t>(clouds.size(), MaxClouds));
		m_WindTime = windTime;

		std::vector<uint8_t> cloudBytes(CloudBufferHeaderSize + m_CloudCount * sizeof(GPUCloud));
		const glm::uvec4 header(m_CloudCount, 0u, 0u, 0u);
		std::memcpy(cloudBytes.data(), &header, sizeof(header));

		std::vector<GPUCloudEllipsoid> ellipsoids, unused;
		m_SignatureData.clear();
		for (uint32_t i = 0; i < m_CloudCount; i++)
		{
			const GPUCloud packed = PackCloud(clouds[i], windTime, i, ellipsoids);
			std::memcpy(cloudBytes.data() + CloudBufferHeaderSize + i * sizeof(GPUCloud), &packed, sizeof(packed));

			const GPUCloud still = PackCloud(clouds[i], 0.0f, i, unused);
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
			if (lightReady && m_LightHashes[i] != hash)
			{
				m_LightHashes[i] = hash;
				rebuild.push_back(i);
			}

			const auto* bytes = reinterpret_cast<const uint8_t*>(&still);
			m_SignatureData.insert(m_SignatureData.end(), bytes, bytes + sizeof(still));
		}
		const auto* ellipsoidBytes = reinterpret_cast<const uint8_t*>(ellipsoids.data());
		m_SignatureData.insert(m_SignatureData.end(), ellipsoidBytes, ellipsoidBytes + ellipsoids.size() * sizeof(GPUCloudEllipsoid));

		// A dispatch with a pipeline still compiling is skipped, so wait for it or the noise stays empty.
		const bool bakeNoise = !m_NoiseBaked && !m_NoiseBakePass->GetPipeline()->IsNRIPipelinePending();
		m_NoiseBaked |= bakeNoise;
		Renderer::Submit([commandBuffer, cloudBuffer = m_CloudBuffer, ellipsoidBuffer = m_EllipsoidBuffer,
			bakePass = m_NoiseBakePass, bakeNoise,
			lightPass = m_LightBakePass, rebuild = std::move(rebuild), sun, size, cloudBytes = std::move(cloudBytes), ellipsoids = std::move(ellipsoids)]() mutable
		{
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
		});
	}

	void CloudRenderer::Bind(Ref<ComputePass> pass) const
	{
		pass->SetInput("CloudData", m_CloudBuffer);
		pass->SetInput("CloudEllipsoidData", m_EllipsoidBuffer);
		pass->SetInput("u_CloudNoise", m_NoiseVolume);
		pass->SetInput("r_RepeatSampler", Renderer::GetRepeatSampler());
	}

}

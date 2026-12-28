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
		if (!library->GetShaders().contains("CloudNoiseBake"))
		{
			LUX_CORE_ERROR_TAG("Renderer", "Clouds are unavailable because CloudNoiseBake is missing");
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
		m_Valid = true;
	}

	void CloudRenderer::Update(Ref<RenderCommandBuffer> commandBuffer, const std::vector<SceneRendererCloud>& clouds, float windTime)
	{
		if (!m_Valid)
			return;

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
			const auto* bytes = reinterpret_cast<const uint8_t*>(&still);
			m_SignatureData.insert(m_SignatureData.end(), bytes, bytes + sizeof(still));
		}
		const auto* ellipsoidBytes = reinterpret_cast<const uint8_t*>(ellipsoids.data());
		m_SignatureData.insert(m_SignatureData.end(), ellipsoidBytes, ellipsoidBytes + ellipsoids.size() * sizeof(GPUCloudEllipsoid));

		// A dispatch with a pipeline still compiling is skipped, so wait for it or the noise stays empty.
		const bool bakeNoise = !m_NoiseBaked && !m_NoiseBakePass->GetPipeline()->IsNRIPipelinePending();
		m_NoiseBaked |= bakeNoise;
		Renderer::Submit([commandBuffer, cloudBuffer = m_CloudBuffer, ellipsoidBuffer = m_EllipsoidBuffer,
			bakePass = m_NoiseBakePass, bakeNoise, cloudBytes = std::move(cloudBytes), ellipsoids = std::move(ellipsoids)]() mutable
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

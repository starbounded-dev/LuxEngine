// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "SceneRenderer.h"

#include "Renderer.h"
#include "RenderScene.h"

namespace Lux {

	void SceneRenderer::UpdateWater()
	{
		UBWater ub;
		const RenderScene* scene = m_SubmittedRenderScene.Raw();
		// Like the fog: the path tracer replaces scene colour, and the rays need a perspective camera.
		if (scene && !PathTracerCoversRaster() && m_CameraUB.IsOrthographic == 0)
		{
			m_WaterCount = static_cast<uint32_t>(std::min<size_t>(scene->GetWater().size(), MaxWaterBodies));
			std::copy_n(scene->GetWater().begin(), m_WaterCount, ub.Bodies);
		}
		else
			m_WaterCount = 0;
		ub.Count.x = m_WaterCount;
		// Every frame: each frame in flight has its own copy, and the fog shaders read it with no water too.
		Ref<SceneRenderer> instance = this;
		Renderer::Submit([instance, ub]() mutable
		{
			instance->m_UBSWater->RT_Get()->RT_SetData(instance->m_UploadCommandBuffer, &ub, sizeof(UBWater));
		});
		if (m_WaterCount == 0)
			return;

		const Ref<Image2D> sceneColour = GetSceneColorOutput();
		const uint32_t width = sceneColour->GetWidth(), height = sceneColour->GetHeight();
		if (!m_WaterResult)
		{
			ImageSpecification spec;
			spec.DebugName = "WaterResult";
			spec.Format = ImageFormat::RGBA16F;
			spec.Usage = ImageUsage::Storage;
			spec.Width = width;
			spec.Height = height;
			m_WaterResult = Image2D::Create(spec);
			m_WaterResult->Invalidate();
		}
		else if (m_WaterResult->GetWidth() != width || m_WaterResult->GetHeight() != height)
			m_WaterResult->Resize(width, height);

		if (!m_WaterRenderPass)
		{
			ComputePassSpecification spec;
			spec.DebugName = "Water";
			spec.Pipeline = PipelineCompute::Create(Renderer::GetShaderLibrary()->Get("Water"));
			m_WaterRenderPass = ComputePass::Create(spec);
			m_WaterRenderPass->SetInput("Camera", m_UBSCamera);
			m_WaterRenderPass->SetInput("SceneData", m_UBSScene);
			m_WaterRenderPass->SetInput("RendererData", m_UBSRendererData);
			m_WaterRenderPass->SetInput("ShadowData", m_UBSShadow);
			m_WaterRenderPass->SetInput("VolumetricFogData", m_UBSVolumetricFog);
			m_WaterRenderPass->SetInput("WaterData", m_UBSWater);
			m_WaterRenderPass->SetInput("u_ShadowMapTexture", m_ShadowMapPass->GetDepthOutput());
			m_WaterRenderPass->SetInput("r_ShadowSampler", Renderer::GetShadowSampler());
			m_WaterRenderPass->SetInput("r_LinearSampler", Renderer::GetClampSampler());
			m_WaterRenderPass->SetInput("r_PointSampler", Renderer::GetPointSampler());
			m_WaterRenderPass->SetInput("u_WaterScene", sceneColour);
			m_WaterRenderPass->SetInput("u_WaterDepth", m_PreDepthPass->GetDepthOutput());
			m_WaterRenderPass->SetInput("o_WaterResult", m_WaterResult);
			m_WaterRenderPass->SetInput("u_EnvRadianceTex", Renderer::GetBlackCubeTexture());
			m_WaterRenderPass->SetInput("u_CloudSkyMap", Renderer::GetBlackTexture());
			LUX_CORE_VERIFY(m_WaterRenderPass->Validate());
			m_WaterRenderPass->Bake();
		}
	}

	void SceneRenderer::WaterPass()
	{
		if (m_WaterCount == 0 || !m_WaterRenderPass || m_WaterRenderPass->GetPipeline()->IsNRIPipelinePending())
			return;

		ScopedCPUProfile cpuProfile(*this, "Water");
		GetOrCreatePassProfile("Water").GPUActive = true;
		const Ref<Environment>& environment = m_FrameEnvironment.Environment;
		const Ref<TextureCube> radiance = environment && environment->RadianceMap ? environment->RadianceMap : Renderer::GetBlackCubeTexture();
		const Ref<Image2D> sceneColour = GetSceneColorOutput();
		Renderer::Submit([cb = m_CommandBuffer, pass = m_WaterRenderPass, result = m_WaterResult, sceneColour, radiance,
			depth = m_PreDepthPass->GetDepthOutput(), cloudSky = m_CloudsDrawn ? m_CloudSkyImage : nullptr]() mutable
		{
			pass->SetInput("u_EnvRadianceTex", radiance);
			pass->SetInput("u_WaterScene", sceneColour);
			pass->SetInput("u_WaterDepth", depth);
			pass->SetInput("o_WaterResult", result);
			if (cloudSky)
				pass->SetInput("u_CloudSkyMap", cloudSky);
			else
				pass->SetInput("u_CloudSkyMap", Renderer::GetBlackTexture());
			pass->Prepare();
			Renderer::RT_BeginGPUPerfMarker(cb, "Water");
			Renderer::RT_DispatchCompute(*cb, *pass, glm::uvec3((result->GetWidth() + 7u) / 8u, (result->GetHeight() + 7u) / 8u, 1u), Buffer());
			Renderer::RT_EndGPUPerfMarker(cb);
			Renderer::RT_CopyImage(cb, result, sceneColour);
		});
	}

}

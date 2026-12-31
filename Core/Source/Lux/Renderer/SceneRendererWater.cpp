// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

// Water (Shaders/Water.glsl): the surface pass, then its depth into the scene depth, then ray-traced reflections.

#include "lpch.h"
#include "Lux/Renderer/SceneRenderer.h"

#include "Lux/Renderer/Renderer.h"
#include "Lux/Renderer/RenderScene.h"
#include "Lux/Renderer/RHI/RHIDevice.h"

namespace Lux {

	namespace {

		Ref<Image2D> CreateWaterImage(const char* name, ImageFormat format, uint32_t width, uint32_t height)
		{
			ImageSpecification spec;
			spec.DebugName = name;
			spec.Format = format;
			spec.Usage = ImageUsage::Storage;
			spec.Width = width;
			spec.Height = height;
			Ref<Image2D> image = Image2D::Create(spec);
			image->Invalidate();
			return image;
		}

	}

	void SceneRenderer::UpdateWater()
	{
		const WaterSettings& settings = GetResolvedPostProcessSettings().Water;
		UBWater ub;
		const RenderScene* scene = m_SubmittedRenderScene.Raw();
		m_WaterCount = 0;
		m_WaterRayTraced = false;
		m_CameraUnderwater = false;
		// Like the fog: the path tracer replaces scene colour, and the rays need a perspective camera.
		if (scene && settings.Enabled && !PathTracerCoversRaster() && m_CameraUB.IsOrthographic == 0)
		{
			const WaterBodies& water = scene->GetWater();
			m_WaterCount = static_cast<uint32_t>(std::min<size_t>(water.Patches.size(), MaxWaterPatches));
			std::copy_n(water.Patches.begin(), m_WaterCount, ub.Patches);
			std::copy_n(water.Bodies.begin(), std::min<size_t>(water.Bodies.size(), MaxWaterBodies), ub.Bodies);
			const size_t ripples = std::min<size_t>(water.Ripples.size(), MaxWaterRipples);
			std::copy_n(water.Ripples.begin(), ripples, ub.Ripples);
			ub.Count.y = static_cast<uint32_t>(ripples);
			const glm::vec3 camera = glm::vec3(m_CameraUB.InverseView[3]);
			const auto surface = SampleWater(water, { camera.x, camera.z }, scene->GetWaterTime());
			m_CameraUnderwater = m_WaterCount && surface && camera.y < surface->Height;
			m_WaterRayTraced = m_WaterCount && settings.RayTracedReflections && m_Options.EnableRTReflections
				&& RHIDevice::SupportsRayQuery() && EnsureRTReflections();
		}
		ub.Count.x = m_WaterCount;
		ub.Count.z = m_WaterRayTraced ? 1u : 0u;
		ub.Count.w = settings.LightShafts ? 1u : 0u;
		ub.Settings = { scene ? scene->GetWaterTime() : 0.0f, static_cast<float>(std::clamp(settings.MarchSteps, 4, 128)),
			static_cast<float>(std::clamp(settings.ReflectionSteps, 0, 128)), 0.0f };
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
			m_WaterResult = CreateWaterImage("WaterResult", ImageFormat::RGBA16F, width, height);
			m_WaterSurfaceDepth = CreateWaterImage("WaterSurfaceDepth", ImageFormat::RED32F, width, height);
			m_WaterSurfaceNormal = CreateWaterImage("WaterSurfaceNormal", ImageFormat::RGBA16F, width, height);
		}
		else if (m_WaterResult->GetWidth() != width || m_WaterResult->GetHeight() != height)
		{
			m_WaterResult->Resize(width, height);
			m_WaterSurfaceDepth->Resize(width, height);
			m_WaterSurfaceNormal->Resize(width, height);
		}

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
			BindProbeInputs(m_WaterRenderPass);
			m_WaterRenderPass->SetInput("u_ShadowMapTexture", m_ShadowMapPass->GetDepthOutput());
			m_WaterRenderPass->SetInput("r_ShadowSampler", Renderer::GetShadowSampler());
			m_WaterRenderPass->SetInput("r_LinearSampler", Renderer::GetClampSampler());
			m_WaterRenderPass->SetInput("r_PointSampler", Renderer::GetPointSampler());
			m_WaterRenderPass->SetInput("u_WaterScene", sceneColour);
			m_WaterRenderPass->SetInput("u_WaterDepth", m_PreDepthPass->GetDepthOutput());
			m_WaterRenderPass->SetInput("o_WaterResult", m_WaterResult);
			m_WaterRenderPass->SetInput("o_WaterSurfaceDepth", m_WaterSurfaceDepth);
			m_WaterRenderPass->SetInput("o_WaterSurfaceNormal", m_WaterSurfaceNormal);
			m_WaterRenderPass->SetInput("u_EnvRadianceTex", Renderer::GetBlackCubeTexture());
			m_WaterRenderPass->SetInput("u_CloudSkyMap", Renderer::GetBlackTexture());
			LUX_CORE_VERIFY(m_WaterRenderPass->Validate());
			m_WaterRenderPass->Bake();
		}

		// Depth only, onto the scene's own depth image; rebuilt when the viewport recreates that.
		const Ref<Image2D> depth = m_PreDepthPass->GetDepthOutput();
		if (!m_WaterDepthPass || m_WaterDepthTarget != depth || m_WaterDepthSize != glm::uvec2(width, height))
		{
			m_WaterDepthTarget = depth;
			m_WaterDepthSize = { width, height };

			FramebufferSpecification target;
			target.DebugName = "WaterDepth";
			target.Width = width;
			target.Height = height;
			target.Attachments = { ImageFormat::DEPTH32FSTENCIL8UINT };
			target.ExistingImages[0] = depth;
			target.ClearDepthOnLoad = false;

			PipelineSpecification pipeline;
			pipeline.DebugName = "WaterDepth";
			pipeline.Shader = Renderer::GetShaderLibrary()->Get("WaterDepth");
			pipeline.TargetFramebuffer = Framebuffer::Create(target);
			pipeline.DepthOperator = DepthCompareOperator::GreaterOrEqual; // reversed Z: only where the water is nearer
			pipeline.BackfaceCulling = false;
			pipeline.Layout = { { ShaderDataType::Float3, "a_Position" }, { ShaderDataType::Float2, "a_TexCoord" } };

			RenderPassSpecification spec;
			spec.DebugName = "WaterDepth";
			spec.Pipeline = Pipeline::Create(pipeline);
			m_WaterDepthPass = RenderPass::Create(spec);
			m_WaterDepthPass->SetInput("u_WaterSurfaceDepth", m_WaterSurfaceDepth);
			LUX_CORE_VERIFY(m_WaterDepthPass->Validate());
			m_WaterDepthPass->Bake();
			m_WaterDepthMaterial = Material::Create(pipeline.Shader, "WaterDepth");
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

		Renderer::BeginRenderPass(m_CommandBuffer, m_WaterDepthPass);
		Renderer::SubmitFullscreenQuad(m_CommandBuffer, m_WaterDepthPass->GetPipeline(), m_WaterDepthMaterial);
		Renderer::EndRenderPass(m_CommandBuffer);

		// Before clouds and fog, so they cover what the water reflects too.
		if (m_WaterRayTraced)
			DispatchRTReflections(true);
	}

}

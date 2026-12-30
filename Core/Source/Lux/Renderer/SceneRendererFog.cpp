// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

// Volumetric fog (Shaders/Fog): material and sun shadow, light scattering, integration, apply.

#include "lpch.h"
#include "Lux/Renderer/SceneRenderer.h"

#include "Lux/Renderer/Renderer.h"
#include "Lux/Renderer/RenderScene.h"
#include "Lux/Renderer/SceneProbes.h"

#include <algorithm>
#include <initializer_list>

namespace Lux {

	namespace {

		float Halton2(uint32_t index)
		{
			float result = 0.0f, fraction = 0.5f;
			for (; index > 0; index >>= 1, fraction *= 0.5f)
				result += fraction * static_cast<float>(index & 1u);
			return result;
		}

		Ref<Image2D> CreateFogVolume(const char* name, ImageFormat format, const glm::uvec3& size)
		{
			ImageSpecification spec;
			spec.DebugName = name;
			spec.Format = format;
			spec.Usage = ImageUsage::Storage;
			spec.Dimension = TextureDimension::Texture3D;
			spec.Width = size.x;
			spec.Height = size.y;
			spec.Depth = size.z;
			Ref<Image2D> image = Image2D::Create(spec);
			image->Invalidate();
			return image;
		}

	}

	void SceneRenderer::BindForwardFog(Ref<RenderPass> pass)
	{
		if (!m_NoFogVolume)
			m_NoFogVolume = CreateFogVolume("NoFogVolume", ImageFormat::RGBA16F, glm::uvec3(1u));
		if (pass && pass->IsInputValid("VolumetricFogData"))
		{
			pass->SetInput("VolumetricFogData", m_UBSVolumetricFog);
			pass->SetInput("u_FogVolume", m_FogIntegrated ? m_FogIntegrated : m_NoFogVolume);
		}
	}

	void SceneRenderer::BindForwardPasses()
	{
		BindForwardFog(m_GeometryPassTransparent);
		for (const auto& pass : m_ParticlePasses)
			BindForwardFog(pass);
	}

	bool SceneRenderer::VolumetricFogActive() const
	{
		// The path tracer replaces scene colour, and the froxels need a perspective camera.
		const auto fog = GetResolvedPostProcessSettings().VolumetricFog;
		return fog.Enabled && !m_FogUnavailable && !PathTracerCoversRaster() && m_CameraUB.IsOrthographic == 0;
	}

	void SceneRenderer::UpdateVolumetricFog()
	{
		if (!VolumetricFogActive())
		{
			m_FogHistoryValid = false;
			m_FogMaterialPass = m_FogScatterPass = m_FogIntegratePass = m_FogApplyPass = nullptr;
			for (int i = 0; i < 2; i++)
				m_FogMaterialA[i] = m_FogShadow[i] = nullptr;
			m_FogMaterialB = m_FogScatter = m_FogIntegrated = m_FogResult = nullptr;
			// Every frame: each frame in flight has its own copy. All zero reads as off in the forward shaders.
			Renderer::Submit([instance = Ref<SceneRenderer>(this)]() mutable
			{
				const UBVolumetricFog off{};
				instance->m_UBSVolumetricFog->RT_Get()->RT_SetData(instance->m_UploadCommandBuffer, &off, sizeof(off));
			});
			BindForwardPasses();
			return;
		}

		if (!m_FogIntegrated)
		{
			if (!m_SBSFogVolumes)
			{
				StorageBufferSpecification volumeSpec;
				volumeSpec.DebugName = "FogVolumes";
				m_SBSFogVolumes = StorageBufferSet::Create(volumeSpec, static_cast<uint32_t>(sizeof(GPUFogVolume)) * MaxFogVolumes);
			}
			for (int i = 0; i < 2; i++)
			{
				m_FogMaterialA[i] = CreateFogVolume("FogMaterialA", ImageFormat::RGBA16F, FogGrid);
				m_FogShadow[i] = CreateFogVolume("FogShadow", ImageFormat::RED16F, FogGrid);
			}
			m_FogMaterialB = CreateFogVolume("FogMaterialB", ImageFormat::RGBA16F, FogGrid);
			m_FogScatter = CreateFogVolume("FogScatter", ImageFormat::RGBA16F, FogGrid);
			m_FogIntegrated = CreateFogVolume("FogIntegrated", ImageFormat::RGBA16F, FogGrid);
		}

		const auto fog = GetResolvedPostProcessSettings().VolumetricFog;
		m_FogFrame++;
		// shortcut: history is only dropped when the fog was off; a camera cut fades over about 20 frames.
		const float history = m_FogHistoryValid ? glm::clamp(fog.Smoothing, 0.0f, 0.98f) : 0.0f;
		const float nearDepth = glm::clamp(m_SceneData.SceneCamera.Near, 0.5f, 2.0f);
		const float distance = std::max(fog.Distance, nearDepth * 4.0f);

		UBVolumetricFog ub;
		ub.Medium = { std::max(fog.Density, 0.0f), fog.ReferenceHeight, std::max(fog.HeightFalloff, 0.0f), distance };
		ub.Albedo = { glm::clamp(fog.Albedo, 0.0f, 1.0f), glm::clamp(fog.Anisotropy, -0.95f, 0.95f) };
		ub.Phase = { glm::clamp(fog.SecondOctave, 0.0f, 1.0f), std::max(fog.BackScatter, 0.0f), std::max(fog.AmbientIntensity, 0.0f), std::max(fog.SunIntensity, 0.0f) };
		ub.Emissive = { glm::max(fog.Emissive, glm::vec3(0.0f)), history };
		ub.Grid = { nearDepth, history > 0.0f ? Halton2(m_FogFrame % 16u + 1u) : 0.5f, fog.SunShadows ? 1.0f : 0.0f, fog.LocalLights ? 1.0f : 0.0f };
		ub.FarRange = { std::max(fog.FarDistance, distance), std::max(fog.StartDistance, 0.0f),
			1.0f / std::max(m_ViewportWidth, 1u), 1.0f / std::max(m_ViewportHeight, 1u) };
		BindForwardPasses();
		struct VolumeUpload
		{
			GPUFogVolume Volumes[MaxFogVolumes];
		};
		auto volumes = std::make_shared<VolumeUpload>();
		uint32_t volumeCount = 0;
		if (const RenderScene* scene = m_SubmittedRenderScene.Raw())
		{
			// shortcut: the first 32 volumes, all tested by every froxel; cluster them if a scene needs more.
			volumeCount = static_cast<uint32_t>(std::min<size_t>(scene->GetFogVolumes().size(), MaxFogVolumes));
			std::copy_n(scene->GetFogVolumes().begin(), volumeCount, volumes->Volumes);
		}
		const float deltaTime = std::clamp(m_RendererDataUB.Time - m_FogTime, 0.0f, 0.1f);
		m_FogTime = m_RendererDataUB.Time;
		ub.Noise = { fog.Wind, std::max(fog.NoiseScale, 0.05f) };
		ub.Counts = { glm::clamp(fog.NoiseStrength, 0.0f, 1.0f), static_cast<float>(volumeCount), deltaTime, std::max(fog.WaterDroplets, 0.0f) };

		Ref<SceneRenderer> instance = this;
		Renderer::Submit([instance, ub, volumes]() mutable
		{
			instance->m_SBSFogVolumes->RT_Get()->RT_SetData(instance->m_UploadCommandBuffer, volumes.get(), sizeof(VolumeUpload));
			instance->m_UBSVolumetricFog->RT_Get()->RT_SetData(instance->m_UploadCommandBuffer, &ub, sizeof(UBVolumetricFog));
		});
	}

	void SceneRenderer::VolumetricFogPass()
	{
		ScopedCPUProfile cpuProfile(*this, "VolumetricFog");
		const Ref<Image2D> sceneColour = GetSceneColorOutput();
		const Ref<Image2D> depth = m_PreDepthPass->GetDepthOutput();
		if (!sceneColour || !depth || !m_FogIntegrated || !m_ShadowMapPass)
			return;
		const uint32_t width = sceneColour->GetWidth();
		const uint32_t height = sceneColour->GetHeight();
		if (!m_FogResult)
		{
			ImageSpecification spec;
			spec.DebugName = "FogResult";
			spec.Format = ImageFormat::RGBA16F;
			spec.Usage = ImageUsage::Storage;
			spec.Width = width;
			spec.Height = height;
			m_FogResult = Image2D::Create(spec);
			m_FogResult->Invalidate();
		}
		else if (m_FogResult->GetWidth() != width || m_FogResult->GetHeight() != height)
			m_FogResult->Resize(width, height);

		const uint32_t current = m_FogFrame & 1u, previous = current ^ 1u;
		const Ref<Environment>& environment = m_FrameEnvironment.Environment;
		const Ref<TextureCube> irradiance = environment && environment->IrradianceMap ? environment->IrradianceMap : Renderer::GetBlackCubeTexture();
		const Ref<Image2D> clouds = m_CloudsDrawn ? m_CloudDenoisedImage : nullptr;
		const Ref<Image2D> cloudDistance = m_CloudsDrawn ? m_CloudDistanceImage : nullptr;

		if (!m_FogApplyPass)
		{
			const auto create = [this](const char* name) -> Ref<ComputePass>
			{
				auto library = Renderer::GetShaderLibrary();
				if (!library->GetShaders().contains(name))
					return nullptr;
				ComputePassSpecification spec;
				spec.DebugName = name;
				spec.Pipeline = PipelineCompute::Create(library->Get(name));
				auto pass = ComputePass::Create(spec);
				pass->SetInput("Camera", m_UBSCamera);
				pass->SetInput("VolumetricFogData", m_UBSVolumetricFog);
				return pass;
			};
			auto material = create("VolumetricFogMaterial");
			auto scatter = create("VolumetricFogScatter");
			auto integrate = create("VolumetricFogIntegrate");
			auto apply = create("VolumetricFogApply");
			if (material && scatter && integrate && apply)
			{
				material->SetInput("SceneData", m_UBSScene);
				material->SetInput("RendererData", m_UBSRendererData);
				material->SetInput("ShadowData", m_UBSShadow);
				material->SetInput("u_ShadowMapTexture", m_ShadowMapPass->GetDepthOutput());
				material->SetInput("r_ShadowSampler", Renderer::GetShadowSampler());
				material->SetInput("r_LinearSampler", Renderer::GetClampSampler());
				material->SetInput("o_FogMaterialA", m_FogMaterialA[current]);
				material->SetInput("o_FogMaterialB", m_FogMaterialB);
				material->SetInput("o_FogShadow", m_FogShadow[current]);
				material->SetInput("u_FogMaterialHistory", m_FogMaterialA[previous]);
				material->SetInput("u_FogShadowHistory", m_FogShadow[previous]);
				material->SetInput("FogVolumeBuffer", m_SBSFogVolumes);

				scatter->SetInput("SceneData", m_UBSScene);
				scatter->SetInput("RendererData", m_UBSRendererData);
				scatter->SetInput("PointLightData", m_UBSPointLights);
				scatter->SetInput("SpotLightData", m_UBSSpotLights);
				scatter->SetInput("SpotShadowData", m_UBSSpotShadow);
				scatter->SetInput("PointLightGridBuffer", m_SBSPointLightGrid);
				scatter->SetInput("SpotLightGridBuffer", m_SBSSpotLightGrid);
				scatter->SetInput("PointLightIndexListBuffer", m_SBSPointLightIndexList);
				scatter->SetInput("SpotLightIndexListBuffer", m_SBSSpotLightIndexList);
				scatter->SetInput("u_SpotShadowTexture", m_SpotShadowMapImage);
				scatter->SetInput("r_ShadowSampler", Renderer::GetShadowSampler());
				scatter->SetInput("r_LinearSampler", Renderer::GetClampSampler());
				scatter->SetInput("u_EnvIrradianceTex", irradiance);
				scatter->SetInput("u_FogMaterialA", m_FogMaterialA[current]);
				scatter->SetInput("u_FogMaterialB", m_FogMaterialB);
				scatter->SetInput("u_FogShadow", m_FogShadow[current]);
				scatter->SetInput("o_FogScatter", m_FogScatter);

				integrate->SetInput("u_FogScatter", m_FogScatter);
				integrate->SetInput("o_FogIntegrated", m_FogIntegrated);

				apply->SetInput("SceneData", m_UBSScene);
				apply->SetInput("r_LinearSampler", Renderer::GetClampSampler());
				apply->SetInput("u_EnvIrradianceTex", irradiance);
				apply->SetInput("u_FogIntegrated", m_FogIntegrated);
				apply->SetInput("u_FogScene", sceneColour);
				apply->SetInput("u_FogDepth", depth);
				apply->SetInput("o_FogResult", m_FogResult);
				apply->SetInput("u_FogClouds", Renderer::GetWhiteTexture());
				apply->SetInput("u_FogCloudDistance", Renderer::GetWhiteTexture());
			}
			for (Ref<ComputePass> pass : { material, scatter, integrate, apply })
			{
				if (!pass || !pass->Validate())
				{
					LUX_CORE_ERROR_TAG("Renderer", "Volumetric fog is unavailable: a shader is missing or its inputs do not match");
					m_FogUnavailable = true;
					return;
				}
				pass->Bake();
			}
			m_FogMaterialPass = material;
			m_FogScatterPass = scatter;
			m_FogIntegratePass = integrate;
			m_FogApplyPass = apply;
		}

		for (Ref<ComputePass> pass : { m_FogMaterialPass, m_FogScatterPass, m_FogIntegratePass, m_FogApplyPass })
			if (pass->GetPipeline()->IsNRIPipelinePending())
				return;

		m_FogHistoryValid = true;
		GetOrCreatePassProfile("VolumetricFog").GPUActive = true;
		// Inputs that change between frames are set here: the render thread reads them in Prepare.
		Renderer::Submit([cb = m_CommandBuffer, material = m_FogMaterialPass, scatter = m_FogScatterPass, integrate = m_FogIntegratePass,
			apply = m_FogApplyPass, materialA = m_FogMaterialA[current], materialHistory = m_FogMaterialA[previous],
			shadow = m_FogShadow[current], shadowHistory = m_FogShadow[previous], result = m_FogResult, irradiance, sceneColour, depth,
			clouds, cloudDistance, width, height]() mutable
		{
			material->SetInput("o_FogMaterialA", materialA);
			material->SetInput("o_FogShadow", shadow);
			material->SetInput("u_FogMaterialHistory", materialHistory);
			material->SetInput("u_FogShadowHistory", shadowHistory);
			scatter->SetInput("u_FogMaterialA", materialA);
			scatter->SetInput("u_FogShadow", shadow);
			scatter->SetInput("u_EnvIrradianceTex", irradiance);
			apply->SetInput("u_EnvIrradianceTex", irradiance);
			apply->SetInput("u_FogScene", sceneColour);
			apply->SetInput("u_FogDepth", depth);
			if (clouds)
			{
				apply->SetInput("u_FogClouds", clouds);
				apply->SetInput("u_FogCloudDistance", cloudDistance);
			}
			else
			{
				apply->SetInput("u_FogClouds", Renderer::GetWhiteTexture());
				apply->SetInput("u_FogCloudDistance", Renderer::GetWhiteTexture());
			}

			const auto dispatch = [&cb](Ref<ComputePass> pass, const glm::uvec3& size)
			{
				pass->Prepare();
				Renderer::RT_DispatchCompute(*cb, *pass, glm::uvec3((size.x + 7u) / 8u, (size.y + 7u) / 8u, size.z), Buffer());
			};
			Renderer::RT_BeginGPUPerfMarker(cb, "VolumetricFog");
			dispatch(material, FogGrid);
			dispatch(scatter, FogGrid);
			dispatch(integrate, { FogGrid.x, FogGrid.y, 1u });
			dispatch(apply, { width, height, 1u });
			Renderer::RT_EndGPUPerfMarker(cb);
			Renderer::RT_CopyImage(cb, result, sceneColour);
		});
	}

}

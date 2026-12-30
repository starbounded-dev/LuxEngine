// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

// Volumetric fog (Shaders/Fog): material and sun shadow, light scattering, integration, apply.

#include "lpch.h"
#include "Lux/Renderer/SceneRenderer.h"

#include "Lux/Renderer/Renderer.h"
#include "Lux/Renderer/RenderScene.h"
#include "Lux/Renderer/SceneProbes.h"
#include "Lux/Terrain/Terrain.h"
#include "Lux/Renderer/Clouds/CloudRenderer.h"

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

	void SceneRenderer::BindFogClouds(Ref<ComputePass> pass)
	{
		// With no cloud in the scene the lookups run over zero clouds and layers.
		const CloudRenderer* clouds = m_CloudRenderer && m_CloudRenderer->IsValid() ? m_CloudRenderer.Raw() : nullptr;
		if (clouds)
			clouds->Bind(pass);
		const Ref<Image2D> volume = clouds && clouds->GetLightVolume() ? clouds->GetLightVolume() : m_NoCloudVolume;
		pass->SetInput("CloudData", clouds ? clouds->GetCloudBuffer() : m_NoCloudBuffer);
		pass->SetInput("CloudLayerData", clouds ? clouds->GetLayerBuffer() : m_NoCloudBuffer);
		pass->SetInput("u_CloudLightVolume", volume);
		if (!clouds)
		{
			pass->SetInput("u_CloudNoise", m_NoCloudVolume);
			pass->SetInput("u_CloudShapeVolume", m_NoCloudVolume);
			pass->SetInput("r_LinearSampler", Renderer::GetClampSampler());
			pass->SetInput("r_RepeatSampler", Renderer::GetRepeatSampler());
		}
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
			m_FogMaterialPass = m_FogScatterPass = m_FogIntegratePass = m_FogApplyPass = m_FogSunPass = m_FogFarPass = m_FogSkyPass = nullptr;
			m_FogSunMap = m_FogFar[0] = m_FogFar[1] = nullptr;
			m_FogTerrainTexture = nullptr;
			m_FogTerrainKey = 0;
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
				// Written by the CPU after the frame's upload command buffer has closed.
				volumeSpec.GPUOnly = false;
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

		// The terrain's heights as a texture, rebuilt when they are edited or it moves.
		ub.Terrain = { 0.0f, 0.0f, 0.0f, 0.0f };
		const SceneFogTerrain terrain = m_SubmittedRenderScene ? m_SubmittedRenderScene->GetFogTerrain() : SceneFogTerrain{};
		if (terrain.Asset)
		{
			// shortcut: a terrain is taken as unrotated; rotate the lookup if one ever is.
			const glm::vec3 position = glm::vec3(terrain.World[3]);
			const float scaleXZ = glm::length(glm::vec3(terrain.World[0])), scaleY = glm::length(glm::vec3(terrain.World[1]));
			const float width = terrain.Asset->GetSize() * scaleXZ;
			const uint64_t key = (terrain.Asset->GetHeightRevision() + 1) * 0x9E3779B97F4A7C15ull
				^ static_cast<uint64_t>(terrain.Asset->Handle) ^ std::hash<float>{}(position.y + scaleY * 31.0f);
			if (!m_FogTerrainTexture || key != m_FogTerrainKey)
			{
				std::vector<float> heights(static_cast<size_t>(FogTerrainSize) * FogTerrainSize);
				const float toSample = static_cast<float>(terrain.Asset->GetResolution() - 1) / static_cast<float>(FogTerrainSize - 1);
				for (uint32_t z = 0; z < FogTerrainSize; z++)
					for (uint32_t x = 0; x < FogTerrainSize; x++)
						heights[static_cast<size_t>(z) * FogTerrainSize + x] = position.y + scaleY
							* terrain.Asset->GetSampleHeight(static_cast<int32_t>(x * toSample + 0.5f), static_cast<int32_t>(z * toSample + 0.5f));
				TextureSpecification spec;
				spec.DebugName = "FogTerrain";
				spec.Format = ImageFormat::RED32F;
				spec.Width = spec.Height = FogTerrainSize;
				spec.GenerateMips = false;
				m_FogTerrainTexture = Texture2D::Create(spec, Buffer(heights.data(), heights.size() * sizeof(float)));
				m_FogTerrainKey = key;
				m_FogSkyDirty = true;
			}
			ub.Terrain = { position.x - width * 0.5f, position.z - width * 0.5f, 1.0f / width, fog.MapFollowsTerrain ? 1.0f : 0.0f };
		}
		else
			m_FogTerrainTexture = nullptr;
		ub.Map = { std::max(fog.MapDensity, 0.0f), fog.MapHeight, std::max(fog.MapFalloff, 0.1f), std::max(fog.MapScale, 1.0f) };
		ub.Map2 = { glm::clamp(fog.MapCoverage, 0.0f, 1.0f), std::max(fog.RainDensity, 0.0f), std::max(fog.RainHeight, 1.0f),
			m_FogTerrainTexture && fog.TerrainShadows ? 1.0f : 0.0f };
		// Around the camera, moved in whole texels so that the shadows do not crawl.
		const float sunMapWidth = glm::clamp(ub.FarRange.x * 2.0f, 512.0f, 8192.0f);
		const float texel = sunMapWidth / static_cast<float>(FogSunMapSize);
		const glm::vec3 camera = glm::vec3(glm::inverse(m_SceneData.SceneCamera.ViewMatrix)[3]);
		ub.SunMap = { std::floor(camera.x / texel) * texel, std::floor(camera.z / texel) * texel, 1.0f / sunMapWidth, fog.ReferenceHeight };

		ub.Aerial = { std::max(fog.AerialPerspective, 0.0f), m_FogTerrainTexture && fog.SkyOcclusion ? 1.0f : 0.0f, 0.0f, 0.0f };
		ub.Bolt = m_SceneData.SceneLightEnvironment.Bolt;
		ub.BoltColour = m_SceneData.SceneLightEnvironment.BoltColour;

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
		if (!sceneColour || !depth || !m_FogIntegrated || !m_ShadowMapPass || m_CameraUnderwater)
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

		const uint32_t farWidth = std::max(width / 2u, 1u), farHeight = std::max(height / 2u, 1u);
		if (!m_FogSunMap)
		{
			ImageSpecification spec;
			spec.DebugName = "FogSunMap";
			spec.Format = ImageFormat::RGBA32F;
			spec.Usage = ImageUsage::Storage;
			spec.Width = spec.Height = FogSunMapSize;
			m_FogSunMap = Image2D::Create(spec);
			m_FogSunMap->Invalidate();
		}
		for (auto& image : m_FogFar)
		{
			if (!image)
			{
				ImageSpecification spec;
				spec.DebugName = "FogFar";
				spec.Format = ImageFormat::RGBA16F;
				spec.Usage = ImageUsage::Storage;
				spec.Width = farWidth;
				spec.Height = farHeight;
				image = Image2D::Create(spec);
				image->Invalidate();
			}
			else if (image->GetWidth() != farWidth || image->GetHeight() != farHeight)
			{
				image->Resize(farWidth, farHeight);
				m_FogHistoryValid = false;
			}
		}
		const Ref<Texture2D> terrainTexture = m_FogTerrainTexture ? m_FogTerrainTexture : Renderer::GetBlackTexture();
		const uint32_t current = m_FogFrame & 1u, previous = current ^ 1u;
		const Ref<Environment>& environment = m_FrameEnvironment.Environment;
		const Ref<TextureCube> irradiance = environment && environment->IrradianceMap ? environment->IrradianceMap : Renderer::GetBlackCubeTexture();
		const Ref<TextureCube> radiance = environment && environment->RadianceMap ? environment->RadianceMap : Renderer::GetBlackCubeTexture();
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
			auto sunMap = create("VolumetricFogSunMap");
			auto farPass = create("VolumetricFogFar");
			auto skyPass = create("VolumetricFogSkyMap");
			if (material && scatter && integrate && apply && sunMap && farPass && skyPass)
			{
				skyPass->SetInput("u_FogTerrain", terrainTexture);
				skyPass->SetInput("o_FogSkyMap", m_FogSkyMap);
				skyPass->SetInput("r_LinearSampler", Renderer::GetClampSampler());
				scatter->SetInput("u_FogSkyMap", m_FogSkyMap);
				farPass->SetInput("u_FogSkyMap", m_FogSkyMap);
				sunMap->SetInput("SceneData", m_UBSScene);
				sunMap->SetInput("u_FogTerrain", terrainTexture);
				sunMap->SetInput("o_FogSunMap", m_FogSunMap);
				BindFogClouds(sunMap);

				material->SetInput("u_FogTerrain", terrainTexture);
				material->SetInput("u_FogSunMap", m_FogSunMap);

				farPass->SetInput("SceneData", m_UBSScene);
				farPass->SetInput("RendererData", m_UBSRendererData);
				farPass->SetInput("r_LinearSampler", Renderer::GetClampSampler());
				farPass->SetInput("u_EnvIrradianceTex", irradiance);
				farPass->SetInput("u_FogDepth", depth);
				farPass->SetInput("u_FogClouds", Renderer::GetWhiteTexture());
				farPass->SetInput("u_FogCloudDistance", Renderer::GetWhiteTexture());
				farPass->SetInput("u_FogTerrain", terrainTexture);
				farPass->SetInput("u_FogSunMap", m_FogSunMap);
				farPass->SetInput("u_FogFarHistory", m_FogFar[previous]);
				farPass->SetInput("o_FogFar", m_FogFar[current]);
				apply->SetInput("u_FogFar", m_FogFar[current]);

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
				apply->SetInput("u_FogIntegrated", m_FogIntegrated);
				apply->SetInput("u_FogScene", sceneColour);
				apply->SetInput("u_FogDepth", depth);
				apply->SetInput("RendererData", m_UBSRendererData);
				apply->SetInput("u_FogSunMap", m_FogSunMap);
				apply->SetInput("u_FogTerrain", terrainTexture);
				apply->SetInput("u_FogSky", radiance);
				apply->SetInput("WaterData", m_UBSWater);
				farPass->SetInput("WaterData", m_UBSWater);
				apply->SetInput("o_FogResult", m_FogResult);
				apply->SetInput("u_FogClouds", Renderer::GetWhiteTexture());
				apply->SetInput("u_FogCloudDistance", Renderer::GetWhiteTexture());
			}
			for (Ref<ComputePass> pass : { sunMap, skyPass, material, scatter, integrate, farPass, apply })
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
			m_FogSunPass = sunMap;
			m_FogFarPass = farPass;
			m_FogSkyPass = skyPass;
			m_FogSkyDirty = true;
		}

		for (Ref<ComputePass> pass : { m_FogSunPass, m_FogSkyPass, m_FogMaterialPass, m_FogScatterPass, m_FogIntegratePass, m_FogFarPass, m_FogApplyPass })
			if (pass->GetPipeline()->IsNRIPipelinePending())
				return;

		BindFogClouds(m_FogSunPass);
		m_FogHistoryValid = true;
		const bool redoSky = m_FogSkyDirty && m_FogTerrainTexture;
		if (redoSky)
			m_FogSkyDirty = false;
		GetOrCreatePassProfile("VolumetricFog").GPUActive = true;
		// Inputs that change between frames are set here: the render thread reads them in Prepare.
		Renderer::Submit([cb = m_CommandBuffer, material = m_FogMaterialPass, scatter = m_FogScatterPass, integrate = m_FogIntegratePass,
			apply = m_FogApplyPass, materialA = m_FogMaterialA[current], materialHistory = m_FogMaterialA[previous],
			shadow = m_FogShadow[current], shadowHistory = m_FogShadow[previous], result = m_FogResult, irradiance, sceneColour, depth,
			clouds, cloudDistance, width, height, farWidth, farHeight, sunMap = m_FogSunPass, sunMapImage = m_FogSunMap, farPass = m_FogFarPass,
			farImage = m_FogFar[current], farHistory = m_FogFar[previous], terrainTexture, radiance, skyPass = m_FogSkyPass, redoSky]() mutable
		{
			material->SetInput("o_FogMaterialA", materialA);
			material->SetInput("o_FogShadow", shadow);
			material->SetInput("u_FogMaterialHistory", materialHistory);
			material->SetInput("u_FogShadowHistory", shadowHistory);
			scatter->SetInput("u_FogMaterialA", materialA);
			scatter->SetInput("u_FogShadow", shadow);
			scatter->SetInput("u_EnvIrradianceTex", irradiance);
			sunMap->SetInput("u_FogTerrain", terrainTexture);
			material->SetInput("u_FogTerrain", terrainTexture);
			farPass->SetInput("u_FogTerrain", terrainTexture);
			farPass->SetInput("u_EnvIrradianceTex", irradiance);
			farPass->SetInput("u_FogDepth", depth);
			farPass->SetInput("u_FogFarHistory", farHistory);
			farPass->SetInput("o_FogFar", farImage);
			apply->SetInput("u_FogFar", farImage);
			if (clouds)
			{
				farPass->SetInput("u_FogClouds", clouds);
				farPass->SetInput("u_FogCloudDistance", cloudDistance);
			}
			else
			{
				farPass->SetInput("u_FogClouds", Renderer::GetWhiteTexture());
				farPass->SetInput("u_FogCloudDistance", Renderer::GetWhiteTexture());
			}
			apply->SetInput("u_FogScene", sceneColour);
			apply->SetInput("u_FogDepth", depth);
			apply->SetInput("u_FogTerrain", terrainTexture);
			apply->SetInput("u_FogSky", radiance);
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
			dispatch(sunMap, { FogSunMapSize, FogSunMapSize, 1u });
			if (redoSky)
			{
				skyPass->SetInput("u_FogTerrain", terrainTexture);
				dispatch(skyPass, { FogSkyMapSize, FogSkyMapSize, 1u });
			}
			dispatch(material, FogGrid);
			dispatch(scatter, FogGrid);
			dispatch(integrate, { FogGrid.x, FogGrid.y, 1u });
			dispatch(farPass, { farWidth, farHeight, 1u });
			dispatch(apply, { width, height, 1u });
			Renderer::RT_EndGPUPerfMarker(cb);
			Renderer::RT_CopyImage(cb, result, sceneColour);
		});
	}

}

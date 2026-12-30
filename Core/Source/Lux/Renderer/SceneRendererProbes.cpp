// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "Lux/Renderer/SceneRenderer.h"

#include "Lux/Renderer/RenderScene.h"
#include "Lux/Renderer/Renderer.h"
#include "Lux/Renderer/SceneProbes.h"

#include <algorithm>
#include <cstring>

namespace Lux {

	namespace {

		// std430: a uvec4 header, then the array.
		struct ProbeUpload
		{
			glm::uvec4 Header{ 0u };
			GPUReflectionProbe Probes[MaxReflectionProbes];
		};
		struct DecalUpload
		{
			glm::uvec4 Header{ 0u };
			GPUDecal Decals[MaxDecals];
		};
		static_assert(sizeof(GPUReflectionProbe) == 96 && sizeof(GPUDecal) == 128, "Must match the std430 layouts in the shaders");

	}

	void SceneRenderer::CreateProbeAndDecalBuffers()
	{
		StorageBufferSpecification spec;
		spec.DebugName = "ReflectionProbes";
		m_SBSReflectionProbes = StorageBufferSet::Create(spec, sizeof(ProbeUpload));
		spec.DebugName = "Decals";
		m_SBSDecals = StorageBufferSet::Create(spec, sizeof(DecalUpload));
	}

	// Every frame, so a buffer never holds another frame's counts.
	void SceneRenderer::UploadProbesAndDecals()
	{
		if (!m_SBSDecals)
			return;

		auto probes = std::make_shared<ProbeUpload>();
		auto decals = std::make_shared<DecalUpload>();
		std::vector<SceneReflectionProbe> chosen;

		if (const RenderScene* scene = m_SubmittedRenderScene.Raw())
		{
			const std::vector<SceneDecal>& sceneDecals = scene->GetDecals();
			decals->Header.x = static_cast<uint32_t>(std::min<size_t>(sceneDecals.size(), MaxDecals));
			for (uint32_t i = 0; i < decals->Header.x; i++)
				decals->Decals[i] = sceneDecals[i].Data;

			if (!m_Options.ProbeCaptureFirstBounce)
				chosen = scene->GetReflectionProbes();
		}

		// The nearest to the camera, then smallest box first so an inner probe wins.
		if (chosen.size() > MaxReflectionProbes)
		{
			const glm::vec3 camera = glm::vec3(glm::inverse(m_SceneData.SceneCamera.ViewMatrix)[3]);
			const auto distance = [&camera](const SceneReflectionProbe& probe) { return glm::distance(camera, glm::vec3(probe.Data.CenterIntensity)); };
			std::sort(chosen.begin(), chosen.end(), [&distance](const auto& a, const auto& b) { return distance(a) < distance(b); });
			chosen.resize(MaxReflectionProbes);
		}
		const auto volume = [](const SceneReflectionProbe& probe) { const glm::vec3 half(probe.Data.HalfExtentsBlend); return half.x * half.y * half.z; };
		std::stable_sort(chosen.begin(), chosen.end(), [&volume](const auto& a, const auto& b) { return volume(a) < volume(b); });

		probes->Header = { static_cast<uint32_t>(chosen.size()), m_Options.ProbeCaptureFirstBounce ? 1u : 0u, 0u, 0u };
		for (size_t i = 0; i < chosen.size(); i++)
			probes->Probes[i] = chosen[i].Data;

		Ref<SceneRenderer> instance = this;
		Renderer::Submit([instance, probes, decals, chosen = std::move(chosen)]() mutable
		{
			instance->m_SBSReflectionProbes->RT_Get()->RT_SetData(instance->m_UploadCommandBuffer, probes.get(), sizeof(ProbeUpload));
			instance->m_SBSDecals->RT_Get()->RT_SetData(instance->m_UploadCommandBuffer, decals.get(),
				static_cast<uint32_t>(sizeof(glm::uvec4) + decals->Header.x * sizeof(GPUDecal)));

			const auto bind = [&chosen](auto pass)
			{
				if (!pass)
					return;
				for (uint32_t i = 0; i < MaxReflectionProbes; i++)
				{
					const bool used = i < chosen.size();
					pass->SetInput("u_ProbeRadiance", used ? chosen[i].Baked->RadianceMap : Renderer::GetBlackCubeTexture(), i);
					pass->SetInput("u_ProbeIrradiance", used ? chosen[i].Baked->IrradianceMap : Renderer::GetBlackCubeTexture(), i);
				}
			};
			bind(instance->m_DeferredLightingPass);
			bind(instance->m_GeometryPassTransparent);
			bind(instance->m_SSRPass);
			bind(instance->m_WaterRenderPass);
		});
	}

}

// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

// Radiance cascades (docs/RADIANCE_CASCADES.md): the trace stage of ray-traced GI built from screen-space probe cascades instead of one
// cosine path per pixel. RTGIPass owns the frame (scene update, lights, history reset, filters); when SceneRendererOptions::RTGIRadianceCascades
// is set it calls RT_Dispatch here in place of RTGITrace.glsl. Nothing in this file exists while the option is off.

#include "lpch.h"
#include "Lux/Renderer/SceneRenderer.h"

#include "Lux/Renderer/ComputePass.h"
#include "Lux/Renderer/PipelineCompute.h"
#include "Lux/Renderer/RHI/RHIDevice.h"
#include "Lux/Renderer/RayTracing/ShaderWarmup.h"
#include "Lux/Renderer/RayTracing/PathTraceLights.h"
#include "Lux/Renderer/RayTracing/RadianceCascades.h"
#include "Lux/Renderer/Renderer.h"
#include "Lux/Renderer/Shader.h"

#include <array>

namespace Lux {

	namespace {

		Ref<Image2D> CreateCascadeImage(uint32_t width, uint32_t height, ImageFormat format, const char* name)
		{
			ImageSpecification spec;
			spec.Format = format;
			spec.Usage = ImageUsage::Storage;
			spec.Width = std::max(width, 1u);
			spec.Height = std::max(height, 1u);
			spec.DebugName = name;
			Ref<Image2D> image = Image2D::Create(spec);
			image->Invalidate();
			return image;
		}

	}

	void RadianceCascades::RT_Dispatch(RenderCommandBuffer& commandBuffer, Passes passes, Push push)
	{
		const Settings& settings = passes.Config;
		const Dimensions& dim = passes.Dim;
		push.MediumCenter.w = settings.Range;

		// Probe positions and normals of every level, from primary rays.
		push.Counts.z = PackConfig(0u, settings);
		passes.Probe->Prepare();
		Renderer::RT_DispatchCompute(commandBuffer, *passes.Probe, glm::uvec3(CeilDiv(dim.AtlasWidth, 8u), CeilDiv(dim.AtlasHeight, 8u), 1u), Buffer(&push, sizeof(push)));

		// Which parents each probe can see, one segment ray per bilinear parent.
		push.Counts.z = PackConfig(0u, settings);
		passes.Links->Prepare();
		Renderer::RT_DispatchCompute(commandBuffer, *passes.Links, glm::uvec3(CeilDiv(dim.AtlasWidth, 8u), CeilDiv(dim.AtlasHeight, 8u), 1u), Buffer(&push, sizeof(push)));

		// Last cascade first. Level i writes cascade image (i & 1) and reads its parent from the other one, so level 0 always ends in image 0.
		for (uint32_t i = 0; i < settings.Levels; i++)
		{
			const uint32_t level = settings.Levels - 1u - i;
			push.Counts.z = PackConfig(level, settings);
			Ref<ComputePass> pass = passes.Trace[level & 1u];
			pass->Prepare();
			Renderer::RT_DispatchCompute(commandBuffer, *pass, glm::uvec3(CeilDiv(dim.CascadeWidth, 8u), CeilDiv(dim.CascadeHeight, 8u), 1u), Buffer(&push, sizeof(push)));
		}

		push.Counts.z = PackConfig(0u, settings);
		passes.Resolve->Prepare();
		Renderer::RT_DispatchCompute(commandBuffer, *passes.Resolve,
			glm::uvec3(CeilDiv(push.SizeFrameBounces.x, 8u), CeilDiv(push.SizeFrameBounces.y, 8u), 1u), Buffer(&push, sizeof(push)));
	}

	// Passes and images exist only while the mode is on. The images follow the trace resolution and the settings; the passes are
	// created once and pick up resized images through their descriptor sets, as the RTGI images do.
	bool SceneRenderer::EnsureRadianceCascades(uint32_t width, uint32_t height, uint32_t levels, uint32_t spacing)
	{
		if (m_RCUnavailable || !RHIDevice::SupportsRayQuery() || !Renderer::GetShaderLibrary()->HasRayTracingShaders() || !m_RTGIAccum)
			return false;

		RadianceCascades::Settings settings;
		settings.Levels = levels;
		settings.Spacing = spacing;
		settings = RadianceCascades::Sanitize(settings);
		const RadianceCascades::Dimensions dim = RadianceCascades::ComputeDimensions(width, height, settings);

		if (!m_RCProbePass)
		{
			auto library = Renderer::GetShaderLibrary();
			for (const char* name : { "RadianceCascadeProbes", "RadianceCascadeLinks", "RadianceCascadeTrace", "RadianceCascadeResolve" })
			{
				if (library->GetShaders().find(name) == library->GetShaders().end())
					library->Load(std::string("Resources/Shaders/PathTracing/") + name + ".glsl");
				if (library->GetShaders().find(name) == library->GetShaders().end())
				{
					LUX_CORE_ERROR_TAG("Renderer", "[RadianceCascades] {}.glsl did not compile; radiance cascades are off for this session", name);
					m_RCUnavailable = true;
					return false;
				}
			}
			if (!RayTracingShadersReady({ "RadianceCascadeProbes", "RadianceCascadeLinks", "RadianceCascadeTrace", "RadianceCascadeResolve" }))
				return false;
			if (!m_RayTracingScene)
				m_RayTracingScene = Ref<RayTracingScene>::Create();
			EnsurePathTraceLights();

			m_RCProbePos = CreateCascadeImage(dim.AtlasWidth, dim.AtlasHeight, ImageFormat::RGBA32F, "RC-ProbePos");
			m_RCProbeNormal = CreateCascadeImage(dim.AtlasWidth, dim.AtlasHeight, ImageFormat::RGBA16F, "RC-ProbeNormal");
			m_RCProbeLinks = CreateCascadeImage(dim.AtlasWidth, dim.AtlasHeight, ImageFormat::RGBA16F, "RC-ProbeLinks");
			m_RCCascades[0] = CreateCascadeImage(dim.CascadeWidth, dim.CascadeHeight, ImageFormat::RGBA16F, "RC-Cascade0");
			m_RCCascades[1] = CreateCascadeImage(dim.CascadeWidth, dim.CascadeHeight, ImageFormat::RGBA16F, "RC-Cascade1");

			auto makePass = [&](const char* shader, const char* debugName, bool needsCamera)
			{
				ComputePassSpecification spec;
				spec.DebugName = debugName;
				spec.Pipeline = PipelineCompute::Create(library->Get(shader));
				Ref<ComputePass> pass = ComputePass::Create(spec);
				if (needsCamera)
					pass->SetInput("Camera", m_UBSCamera);
				pass->SetInput("u_RTScene", Ref<RHIAccelerationStructure>(m_RayTracingScene));
				pass->SetInput("RTVertices", m_RayTracingScene->GetVertexBuffer());
				pass->SetInput("RTIndices", m_RayTracingScene->GetIndexBuffer());
				pass->SetInput("RTInstances", m_RayTracingScene->GetInstanceBuffer());
				pass->SetInput("RTLights", m_PathTraceLights);
				PreparePathTraceEnvironment(pass, true);
				return pass;
			};

			m_RCProbePass = makePass("RadianceCascadeProbes", "RCProbes", true);
			m_RCProbePass->SetInput("o_RCProbePos", m_RCProbePos);
			m_RCProbePass->SetInput("o_RCProbeNormal", m_RCProbeNormal);
			bool valid = m_RCProbePass->Validate();

			m_RCLinkPass = valid ? makePass("RadianceCascadeLinks", "RCLinks", false) : nullptr;
			if (m_RCLinkPass)
			{
				m_RCLinkPass->SetInput("u_RCProbePos", m_RCProbePos);
				m_RCLinkPass->SetInput("u_RCProbeNormal", m_RCProbeNormal);
				m_RCLinkPass->SetInput("o_RCProbeLinks", m_RCProbeLinks);
				valid = m_RCLinkPass->Validate();
			}

			for (int i = 0; i < 2 && valid; i++)
			{
				m_RCTracePasses[i] = makePass("RadianceCascadeTrace", i == 0 ? "RCTraceEven" : "RCTraceOdd", false);
				m_RCTracePasses[i]->SetInput("u_RCProbePos", m_RCProbePos);
				m_RCTracePasses[i]->SetInput("u_RCProbeNormal", m_RCProbeNormal);
				m_RCTracePasses[i]->SetInput("u_RCProbeLinks", m_RCProbeLinks);
				m_RCTracePasses[i]->SetInput("u_RCParent", m_RCCascades[1 - i]);
				m_RCTracePasses[i]->SetInput("o_RCCascade", m_RCCascades[i]);
				valid = m_RCTracePasses[i]->Validate();
			}

			if (valid)
			{
				m_RCResolvePass = makePass("RadianceCascadeResolve", "RCResolve", true);
				m_RCResolvePass->SetInput("u_RCProbePos", m_RCProbePos);
				m_RCResolvePass->SetInput("u_RCProbeNormal", m_RCProbeNormal);
				m_RCResolvePass->SetInput("u_RCFinal", m_RCCascades[0]);
				m_RCResolvePass->SetInput("o_RTGIAccum", m_RTGIAccum);
				m_RCResolvePass->SetInput("o_RTGIAlbedo", m_RTGIAlbedo);
				m_RCResolvePass->SetInput("o_RTGINormal", m_RTGINormal);
				valid = m_RCResolvePass->Validate();
			}
			if (!valid)
			{
				LUX_CORE_ERROR_TAG("Renderer", "[RadianceCascades] pass inputs do not match the shaders; radiance cascades are off for this session");
				m_RCProbePass = nullptr;
				m_RCLinkPass = nullptr;
				m_RCTracePasses[0] = m_RCTracePasses[1] = nullptr;
				m_RCResolvePass = nullptr;
				m_RCUnavailable = true;
				return false;
			}
			Renderer::Submit([passes = std::array{ m_RCProbePass, m_RCLinkPass, m_RCTracePasses[0], m_RCTracePasses[1], m_RCResolvePass }]() mutable
			{
				for (auto& pass : passes)
					pass->Bake();
			});
			LUX_CORE_INFO_TAG("Renderer", "[RadianceCascades] ready: {} levels, {} px spacing, {}x{} probes, {} rays per level",
				settings.Levels, settings.Spacing, dim.Probes0.x, dim.Probes0.y, RadianceCascades::RaysPerLevel(width, height, settings));
		}

		if (m_RCProbePos->GetWidth() != dim.AtlasWidth || m_RCProbePos->GetHeight() != dim.AtlasHeight)
		{
			m_RCProbePos->Resize(dim.AtlasWidth, dim.AtlasHeight);
			m_RCProbeNormal->Resize(dim.AtlasWidth, dim.AtlasHeight);
			m_RCProbeLinks->Resize(dim.AtlasWidth, dim.AtlasHeight);
		}
		if (m_RCCascades[0]->GetWidth() != dim.CascadeWidth || m_RCCascades[0]->GetHeight() != dim.CascadeHeight)
		{
			m_RCCascades[0]->Resize(dim.CascadeWidth, dim.CascadeHeight);
			m_RCCascades[1]->Resize(dim.CascadeWidth, dim.CascadeHeight);
		}
		return true;
	}

}

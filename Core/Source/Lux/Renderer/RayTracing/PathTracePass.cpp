// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

// The opt-in path tracer (docs/GI_PLAN.md, GI1). It renders the whole frame by ray queries and replaces
// the raster result in scene colour just before post-processing, so bloom, exposure and tone mapping
// treat it like any other frame. The raster renderer is unchanged and stays the default: nothing here
// is created or run unless SceneRendererOptions::EnablePathTracer is on and the device has ray queries.

#include "lpch.h"
#include "Lux/Renderer/SceneRenderer.h"

#include "Lux/Renderer/ComputePass.h"
#include "Lux/Renderer/PipelineCompute.h"
#include "Lux/Renderer/RHI/RHIDevice.h"
#include "Lux/Renderer/RenderScene.h"
#include "Lux/Renderer/Renderer.h"
#include "Lux/Renderer/Shader.h"
#include "Lux/Core/Hash.h"
#include "Lux/Renderer/RayTracing/PathTraceLights.h"
#include "Lux/Renderer/RayTracing/ShaderWarmup.h"
#include "Lux/Renderer/RayTracing/RayReconstruction.h"

#include <glm/gtc/constants.hpp>

#include <atomic>
#include <bit>
#include <cmath>
#include <cstring>

namespace Lux {

	// Render-thread accumulation state. Written only by the lambdas SceneRenderer::PathTracePass queues.
	struct SceneRenderer::PathTraceState
	{
		struct DiffReadback
		{
			NRIBuffer Buffer;
			uint32_t Groups = 0;
			uint32_t Pixels = 0;
			uint64_t Frame = 0;
		};

		std::atomic<uint32_t> Frame{ 0 }; // samples already in the accumulation image (read by the editor panel)
		std::atomic<float> DiffMAE{ -1.0f };  // < 0 until the first diff has been read back
		std::atomic<float> DiffPSNR{ 0.0f };
		std::vector<DiffReadback> DiffReadbacks;
		uint32_t DiffReads = 0;
		uint32_t ResetCounter = 0;
		uint32_t StepCounter = 0;
		uint32_t ReSTIRParity = 0; // which of the two reservoir sets this frame writes
		uint64_t Signature = 0;
		uint64_t SceneRevision = 0;
		uint64_t ReconstructionFrame = 0;
		bool TracePipelineAvailable = true;
		std::atomic<bool> ReconstructionActive{ false };
		std::atomic<bool> ReprojectedHistory{ false }; // current mean lives in PathTraceFast::Accum
		std::atomic<bool> Presented{ false };        // the last frame showed a path-traced image
		std::atomic<uint32_t> FramesPerSample{ 1 };  // Frame counts dispatches; the fast mode takes several to sample every pixel once
		uint32_t GridAge = 0;                        // consecutive stationary baked phases, render thread only
		uint32_t Sequence = 0;                       // fast mode: never restarts, so a moving camera keeps getting new random numbers
		glm::mat4 ViewProjection{ 1.0f };            // camera of the guides kept by the last resolve
	};

	struct SceneRenderer::PathTraceReconstruction : RefCounted
	{
		Ref<RayReconstruction> Backend = Ref<RayReconstruction>::Create();
		Ref<ComputePass> Trace;
		RayReconstruction::Guides Guides;
		Ref<Image2D> Input; // the traced sample, at the reconstruction's lower resolution
		// Object motion for the guides. shortcut: rigid motion of the first MaxMoving instances; skinned deformation has none.
		static constexpr uint32_t MaxMoving = 16384;
		Ref<StorageBuffer> ObjectMotion;
		std::vector<glm::mat4> PreviousTransforms; // render thread
		std::vector<std::pair<const void*, uint32_t>> PreviousMeshes; // mesh and submesh in each slot
		std::vector<glm::vec4> MotionRows;         // render thread
		Ref<Image2D> Output;
		std::atomic<bool> Failed{ false };
	};

	// The fast mode's own passes and images (PathTraceReproject.glsl, PathTraceResolve.glsl).
	struct SceneRenderer::PathTraceFast : RefCounted
	{
		static constexpr uint32_t Stride = 4; // one pixel of each Stride x Stride block per frame
		static constexpr uint32_t Iterations = 2;
		// No step may share a factor with Stride: taps would stay at one position of the block, and the block grid would show.
		static constexpr uint32_t Steps[Iterations] = { 1, 3 };
		static constexpr float CarriedSamples = 48.0f;
		// Radiance cache (RadianceHash.glslh): 2^20 cells of 24 bytes, one slice aged per frame.
		static constexpr uint32_t CacheBits = 20;
		static constexpr uint32_t CacheSlices = 16;
		static constexpr uint32_t CacheEntryBytes = 24;
		// A still view stops using the cache after this many samples, so its small bias fades out of the finished image.
		static constexpr uint32_t CacheSamples = 128;

		Ref<ComputePass> Reproject, Guides, CacheSweep;
		Ref<ComputePass> Resolve[Iterations];
		Ref<Image2D> Accum, Temp[2], Guide, Reflectance;
	};

	namespace {

		// Visits a 4x4 block in ordered-dither order, so that consecutive frames land far apart.
		constexpr glm::uvec2 k_FastOffsets[] = {
			{ 0, 0 }, { 2, 2 }, { 2, 0 }, { 0, 2 }, { 1, 1 }, { 3, 3 }, { 3, 1 }, { 1, 3 },
			{ 1, 0 }, { 3, 2 }, { 3, 0 }, { 1, 2 }, { 0, 1 }, { 2, 3 }, { 2, 1 }, { 0, 3 } };

		struct ReprojectPush
		{
			glm::mat4 PreviousViewProjection;
			glm::vec4 Params;
		};

		float RadicalInverse(uint32_t index, uint32_t base)
		{
			float sum = 0.0f;
			float scale = 1.0f / static_cast<float>(base);
			while (index)
			{
				sum += scale * static_cast<float>(index % base);
				index /= base;
				scale /= static_cast<float>(base);
			}
			return sum;
		}

		struct DiffPush
		{
			glm::uvec4 SizeGroups;
			glm::vec4 Params;
		};

		struct PathTracePush
		{
			glm::uvec4 SizeFrameBounces;
			glm::uvec4 Counts;
			glm::vec4 SkyRadiance;
			glm::vec4 GroundRadiance;
			glm::vec4 Medium;       // fog: density, anisotropy, radius (PathTraceCommon.glslh)
			glm::vec4 MediumAlbedo;
			glm::vec4 MediumCenter;
		};

	}

	uint32_t SceneRenderer::GetPathTraceSampleCount() const
	{
		return m_PathTraceState ? m_PathTraceState->Frame.load() / m_PathTraceState->FramesPerSample.load() : 0u;
	}

	bool SceneRenderer::PathTracerCoversRaster() const
	{
		return m_Options.EnablePathTracer && !m_Options.PathTracerDiffHeatmap && !m_PathTracerCompiling && m_PathTraceState
			&& m_PathTraceState->Presented.load(std::memory_order_acquire);
	}

	Ref<Image2D> SceneRenderer::GetPathTraceReferenceImage() const
	{
		if (!m_Options.EnablePathTracer || GetPathTraceSampleCount() == 0 || IsUsingRayReconstruction())
			return nullptr;
		if (m_PathTraceState->ReprojectedHistory.load(std::memory_order_acquire) && m_PathTraceFast)
			return m_PathTraceFast.As<PathTraceFast>()->Accum;
		return m_PathTraceAccumImage;
	}

	bool SceneRenderer::GetPathTraceDiffStats(float& mae, float& psnr) const
	{
		if (!m_PathTraceState || m_PathTraceState->DiffMAE.load() < 0.0f)
			return false;
		mae = m_PathTraceState->DiffMAE.load();
		psnr = m_PathTraceState->DiffPSNR.load();
		return true;
	}

	bool SceneRenderer::EnsurePathTraceDiff()
	{
		if (m_PathTraceDiffPass)
			return true;
		auto library = Renderer::GetShaderLibrary();
		if (library->GetShaders().find("PathTraceDiff") == library->GetShaders().end())
			library->Load("Resources/Shaders/PathTracing/PathTraceDiff.glsl");
		if (library->GetShaders().find("PathTraceDiff") == library->GetShaders().end())
			return false;
		if (!RayTracingShadersReady({ "PathTraceDiff" }))
			return false;

		ImageSpecification spec;
		spec.Format = ImageFormat::RGBA16F;
		spec.Usage = ImageUsage::Storage;
		spec.Width = std::max(1u, m_ViewportWidth);
		spec.Height = std::max(1u, m_ViewportHeight);
		spec.DebugName = "PathTrace-Diff";
		m_PathTraceDiffImage = Image2D::Create(spec);
		m_PathTraceDiffImage->Invalidate();
		StorageBufferSpecification bufferSpec;
		bufferSpec.DebugName = "PathTrace Diff Partials";
		m_PathTraceDiffPartials = StorageBuffer::Create(256, bufferSpec);

		ComputePassSpecification passSpec;
		passSpec.DebugName = "PathTraceDiff";
		passSpec.Pipeline = PipelineCompute::Create(library->Get("PathTraceDiff"));
		m_PathTraceDiffPass = ComputePass::Create(passSpec);
		m_PathTraceDiffPass->SetInput("u_DiffRasterColor", GetSceneColorOutput());
		m_PathTraceDiffPass->SetInput("u_DiffReferenceColor", m_PathTraceImage);
		m_PathTraceDiffPass->SetInput("o_DiffImage", m_PathTraceDiffImage);
		m_PathTraceDiffPass->SetInput("DiffPartials", m_PathTraceDiffPartials);
		if (!m_PathTraceDiffPass->Validate())
		{
			LUX_CORE_ERROR_TAG("Renderer", "[PathTracer] the diff pass inputs do not match its shader");
			m_PathTraceDiffPass = nullptr;
			return false;
		}
		Renderer::Submit([pass = m_PathTraceDiffPass]() mutable { pass->Bake(); });
		return true;
	}

	Ref<TextureCube> SceneRenderer::GetEnvironmentLuminance(const Ref<TextureCube>& radiance)
	{
		if (m_EnvironmentLuminanceSource == radiance)
			return m_EnvironmentLuminance;

		constexpr uint32_t size = 64;
		TextureSpecification spec;
		spec.DebugName = "EnvironmentLuminance";
		spec.Format = ImageFormat::RGBA16F;
		spec.Width = size;
		spec.Height = size;
		spec.Storage = true;
		m_EnvironmentLuminance = TextureCube::Create(spec);
		m_EnvironmentLuminanceSource = radiance;

		Ref<Shader> shader = Renderer::GetShaderLibrary()->Get("EnvironmentLuminance");
		ComputePassSpecification passSpec;
		passSpec.Pipeline = PipelineCompute::Create(shader);
		passSpec.DebugName = "EnvironmentLuminance";
		Ref<ComputePass> pass = ComputePass::Create(passSpec);
		pass->SetInput("r_LinearSampler", Renderer::GetClampSampler());
		Ref<Material> material = Material::Create(shader);
		material->Set("o_CubeMap", m_EnvironmentLuminance);
		material->Set("u_Radiance", radiance);

		// Its own command buffer, submitted now: GenerateMips must not run ahead of the dispatch.
		Ref<RenderCommandBuffer> commandBuffer = RenderCommandBuffer::Create(1, "EnvironmentLuminance");
		commandBuffer->Begin();
		Renderer::BeginComputePass(commandBuffer, pass);
		Renderer::DispatchCompute(commandBuffer, pass, material, glm::uvec3(size / 8, size / 8, 6), Buffer());
		Renderer::EndComputePass(commandBuffer, pass);
		commandBuffer->End();
		commandBuffer->Submit();
		m_EnvironmentLuminance->GenerateMips();
		return m_EnvironmentLuminance;
	}

	PathTraceEnvParams SceneRenderer::PreparePathTraceEnvironment(Ref<ComputePass> pass, bool initialize)
	{
		PathTraceEnvParams params;
		Ref<TextureCube> radiance;
		if (m_FrameEnvironment.Environment)
			radiance = m_FrameEnvironment.Environment->RadianceMap;
		if (radiance)
		{
			params.Flags = 2;
			params.Intensity = m_FrameEnvironment.EnvironmentIntensity;
			params.Rotation = m_FrameEnvironment.EnvironmentRotation;
			params.RadianceIdentity = radiance->GetHash();
		}
		const Ref<TextureCube> cube = radiance ? radiance : Renderer::GetBlackCubeTexture();
		const Ref<TextureCube> luminance = radiance && m_Options.PathTracerMIS ? GetEnvironmentLuminance(radiance) : Renderer::GetBlackCubeTexture();
		if (initialize)
		{
			pass->SetInput("u_PTEnvironment", cube);
			pass->SetInput("u_PTEnvironmentLuminance", luminance);
			pass->SetInput("u_PTEnvironmentSampler", Renderer::GetClampSampler());
			pass->SetInput("GPUMaterials", m_SBSGPUMaterials);
			pass->SetInput("u_PTMaterialSampler", Renderer::GetRepeatSampler());
			pass->SetBindlessTextures(m_BindlessTextures);
		}
		else
		{
			Renderer::Submit([pass, cube, luminance]() mutable
			{
				pass->SetInput("u_PTEnvironment", cube);
				pass->SetInput("u_PTEnvironmentLuminance", luminance);
			});
		}
		// The hybrid effects (RTReflections, RTGI) see the raster clouds in the sky; no path tracing shader has this.
		if (pass->IsInputValid("u_CloudSkyMap"))
		{
			const Ref<Image2D> clouds = m_CloudSkyReady ? m_CloudSkyImage : nullptr;
			auto bind = [pass, clouds]() mutable
			{
				if (clouds)
					pass->SetInput("u_CloudSkyMap", clouds);
				else
					pass->SetInput("u_CloudSkyMap", Renderer::GetBlackTexture());
			};
			if (initialize)
				bind();
			else
				Renderer::Submit(std::move(bind));
		}
		if (m_Options.PathTracerMIS)
			params.Flags |= 4; // FLAG_MIS
		if (m_Options.PathTracerLobes)
			params.Flags |= 16; // FLAG_LOBES
		// Glass turns every shadow ray into a shaded closest-hit walk, so only ask for it when the scene has some.
		if (m_Options.PathTracerGlass && (initialize || GetRayTracingInstances()->HasGlass()))
			params.Flags |= 32; // FLAG_GLASS
		if (m_Options.PathTracerSubsurface)
			params.Flags |= 64; // FLAG_SSS
		params.FogMedium = glm::vec4(std::max(m_Options.PathTracerFogDensity, 0.0f), std::clamp(m_Options.PathTracerFogAnisotropy, -0.99f, 0.99f), std::max(m_Options.PathTracerFogRadius, 0.0f), 0.0f);
		params.FogAlbedo = glm::vec4(m_Options.PathTracerFogAlbedo, 0.0f);
		params.FogCenter = glm::vec4(m_Options.PathTracerFogCenter, 0.0f);
		return params;
	}

	Ref<PackedPathTraceLights> SceneRenderer::GetRayTracingLights(const RayTracingScene::InstanceSnapshot* meshSnapshot)
	{
		const bool powerSampling = m_Options.PathTracerPowerLightSampling;
		if (m_RayTracingPowerSampling != powerSampling)
		{
			m_AnalyticRayTracingLights = nullptr;
			m_RayTracingLightsWithMeshValid = false;
			m_RayTracingPowerSampling = powerSampling;
		}
		m_RayTracingLightsUsed = true;
		const auto emitters = meshSnapshot ? std::span(meshSnapshot->GetPathTraceLists().MeshEmitterIndices) : std::span<const uint32_t>{};
		if (emitters.empty())
		{
			if (!m_AnalyticRayTracingLights)
				m_AnalyticRayTracingLights = PackLights(m_SceneData.SceneLightEnvironment, powerSampling);
			return m_AnalyticRayTracingLights;
		}

		const uint64_t snapshotID = meshSnapshot->m_ContentID;
		auto& cached = m_RayTracingLightsWithMesh;
		const bool sameSnapshot = cached && snapshotID != 0 && snapshotID == m_MeshLightSnapshotID;
		if (m_RayTracingLightsWithMeshValid && sameSnapshot)
			return cached;

		const auto instances = std::span(meshSnapshot->GetInstances());
		MeshLightRowMatch match;
		if (sameSnapshot)
			match = { cached->GetMeshRows(), std::nullopt, true };
		else if (cached)
			match = MatchMeshLightRows(*cached, instances, emitters, m_LastChangedMeshEmitter);
		if (!m_RayTracingLightsWithMeshValid || !match.Exact)
		{
			if (!sameSnapshot)
				m_LastChangedMeshEmitter = match.ChangedEmitter;
			cached = PackLights(m_SceneData.SceneLightEnvironment, powerSampling,
				instances, emitters, match.Rows, match.Exact ? cached.Raw() : nullptr);
			m_RayTracingLightsWithMeshValid = true;
		}
		m_MeshLightSnapshotID = snapshotID;
		return cached;
	}

	void SceneRenderer::EnsurePathTraceLights()
	{
		if (m_PathTraceLights)
			return;
		StorageBufferSpecification spec;
		spec.DebugName = "PathTrace Lights";
		m_PathTraceLights = Ref<PathTraceLightBuffer>::Create(spec);
	}

	bool SceneRenderer::EnsurePathTracer()
	{
		if (m_PathTracePass)
			return true;
		if (m_PathTracerUnavailable || !RHIDevice::SupportsRayQuery() || !Renderer::GetShaderLibrary()->HasRayTracingShaders())
			return false;

		// Loaded on first use: the shader needs ray queries, so it must not exist on the raster-only path.
		auto library = Renderer::GetShaderLibrary();
		if (library->GetShaders().find("PathTrace") == library->GetShaders().end())
			library->Load("Resources/Shaders/PathTracing/PathTrace.glsl");
		if (library->GetShaders().find("PathTrace") == library->GetShaders().end())
		{
			LUX_CORE_ERROR_TAG("Renderer", "[PathTracer] PathTrace.glsl did not compile; the path tracer is off for this session");
			m_PathTracerUnavailable = true;
			return false;
		}

		// The first compile of the ray-query pipelines takes tens of seconds. Do it on a worker, with the
		// pipeline cache, and keep drawing raster until it is done (RHIDevice::WarmComputePipeline). The
		// cutout variant is warmed alongside, so a scene with alpha-tested materials does not stall later.
		// Nothing is latched while it runs: this returns false and is asked again next frame.
		{
			if (!library->GetShaders().contains("PathTraceCutout"))
				library->Load("Resources/Shaders/PathTracing/PathTraceCutout.glsl");
			bool compiling = RHIDevice::WarmComputePipeline(library->Get("PathTrace").As<RHIShader>()) == RHIDevice::PipelineWarmState::Compiling;
			if (library->GetShaders().contains("PathTraceCutout"))
				compiling |= RHIDevice::WarmComputePipeline(library->Get("PathTraceCutout").As<RHIShader>()) == RHIDevice::PipelineWarmState::Compiling;
			m_PathTracerCompiling = compiling;
			if (compiling)
				return false;
		}

		if (!m_RayTracingScene)
			m_RayTracingScene = Ref<RayTracingScene>::Create();
		EnsurePathTraceLights();
		m_PathTraceState = std::make_shared<PathTraceState>();

		ImageSpecification accumSpec;
		accumSpec.Format = ImageFormat::RGBA32F;
		accumSpec.Usage = ImageUsage::Storage;
		accumSpec.Width = std::max(1u, m_ViewportWidth);
		accumSpec.Height = std::max(1u, m_ViewportHeight);
		accumSpec.DebugName = "PathTrace-Accum";
		m_PathTraceAccumImage = Image2D::Create(accumSpec);
		m_PathTraceAccumImage->Invalidate();
		accumSpec.Format = ImageFormat::RGBA16F;
		accumSpec.DebugName = "PathTrace-Image";
		m_PathTraceImage = Image2D::Create(accumSpec);
		m_PathTraceImage->Invalidate();
		accumSpec.Format = ImageFormat::RGBA32F;
		accumSpec.Width = accumSpec.Height = 1;
		accumSpec.DebugName = "PathTrace-Moments";
		m_PathTraceMomentsImage = Image2D::Create(accumSpec);
		m_PathTraceMomentsImage->Invalidate();

		StorageBufferSpecification cacheSpec;
		cacheSpec.DebugName = "PathTrace-RadianceCache";
		m_PathTraceCache = StorageBuffer::Create(PathTraceFast::CacheEntryBytes, cacheSpec); // grows when the fast mode starts

		m_PathTracePass = CreatePathTracePass(library->Get("PathTrace"));
		if (!m_PathTracePass)
		{
			m_PathTracerUnavailable = true;
			return false;
		}
		LUX_CORE_INFO_TAG("Renderer", "[PathTracer] ready (ray queries on this device)");
		return true;
	}

	// The kernels a scene only needs when it has cutouts or clouds: loaded and compiled on first use.
	bool SceneRenderer::EnsurePathTraceVariant(const char* name, Ref<ComputePass>& pass, bool& unavailable)
	{
		if (pass)
			return true;
		if (unavailable)
			return false;

		auto library = Renderer::GetShaderLibrary();
		if (!library->GetShaders().contains(name))
			library->Load(std::string("Resources/Shaders/PathTracing/") + name + ".glsl");
		if (library->GetShaders().contains(name) && !RayTracingShadersReady({ name }))
		{
			// Raster draws the scene while the kernel compiles (minutes for clouds), not the last path-traced frame.
			Renderer::Submit([state = m_PathTraceState]() { state->Presented.store(false, std::memory_order_release); });
			return false;
		}
		if (library->GetShaders().contains(name))
			pass = CreatePathTracePass(library->Get(name));
		if (!pass)
		{
			LUX_CORE_ERROR_TAG("Renderer", "[PathTracer] could not initialize {}; using raster for scenes that need it", name);
			unavailable = true;
			Renderer::Submit([state = m_PathTraceState]()
			{
				state->Frame.store(0, std::memory_order_release);
				state->DiffMAE.store(-1.0f, std::memory_order_release);
				state->ReconstructionActive.store(false, std::memory_order_release);
				state->Presented.store(false, std::memory_order_release);
			});
			return false;
		}
		return true;
	}

	Ref<ComputePass> SceneRenderer::CreatePathTracePass(const Ref<Shader>& shader, const PathTraceReconstruction* reconstruction)
	{
		ComputePassSpecification passSpec;
		passSpec.DebugName = shader->GetName();
		passSpec.Pipeline = PipelineCompute::Create(shader);
		if (!passSpec.Pipeline->GetNRIPipeline())
			return nullptr;

		Ref<ComputePass> pass = ComputePass::Create(passSpec);
		pass->SetInput("Camera", m_UBSCamera);
		pass->SetInput("u_RTScene", Ref<RHIAccelerationStructure>(m_RayTracingScene));
		pass->SetInput("RTVertices", m_RayTracingScene->GetVertexBuffer());
		pass->SetInput("RTIndices", m_RayTracingScene->GetIndexBuffer());
		pass->SetInput("RTInstances", m_RayTracingScene->GetInstanceBuffer());
		pass->SetInput("RTLights", m_PathTraceLights);
		pass->SetInput("o_PathTraceImage", reconstruction ? reconstruction->Input : m_PathTraceImage);
		if (reconstruction)
		{
			const auto& guides = reconstruction->Guides;
			pass->SetInput("o_RRMotion", guides.Motion);
			pass->SetInput("o_RRViewDepth", guides.ViewDepth);
			pass->SetInput("o_RRNormals", guides.Normals);
			pass->SetInput("o_RRDiffuseAlbedo", guides.DiffuseAlbedo);
			pass->SetInput("o_RRSpecularAlbedo", guides.SpecularAlbedo);
			pass->SetInput("o_RRSpecularHitDistance", guides.SpecularHitDistance);
			pass->SetInput("RRObjectMotion", reconstruction->ObjectMotion);
		}
		else
		{
			pass->SetInput("o_PathTraceAccum", m_PathTraceAccumImage);
			pass->SetInput("o_PathTraceMoments", m_PathTraceMomentsImage);
			if (shader->GetName() == "PathTrace" || shader->GetName() == "PathTraceCutout")
				pass->SetInput("RadianceHash", m_PathTraceCache);
			// Keep the inactive sampled descriptor separate from the writable path-trace image.
			pass->SetInput("u_ReSTIRDirect", Renderer::GetBlackTexture());
		}
		if (shader->GetName().starts_with("PathTraceClouds"))
		{
			GetClouds()->Bind(pass);
			pass->SetInput("CloudLayerData", GetClouds()->GetLayerBuffer());
		}
		PreparePathTraceEnvironment(pass, true);
		if (!pass->Validate())
		{
			LUX_CORE_ERROR_TAG("Renderer", "[PathTracer] the {} pass inputs do not match its shader", shader->GetName());
			return nullptr;
		}
		Renderer::Submit([pass]() mutable { pass->Bake(); });
		return pass;
	}

	bool SceneRenderer::HasRayReconstruction()
	{
		return RayReconstruction::IsAvailable();
	}

	bool SceneRenderer::IsUsingRayReconstruction() const
	{
		return m_PathTraceState && m_PathTraceState->ReconstructionActive.load(std::memory_order_acquire);
	}

	Ref<SceneRenderer::PathTraceReconstruction> SceneRenderer::EnsurePathTraceReconstruction()
	{
		if (m_PathTraceReconstructionUnavailable)
			return nullptr;
		if (m_PathTraceReconstruction)
		{
			auto existing = m_PathTraceReconstruction.As<PathTraceReconstruction>();
			if (existing->Failed.load(std::memory_order_acquire))
			{
				m_PathTraceReconstruction = nullptr;
				m_PathTraceReconstructionUnavailable = true;
				return nullptr;
			}
		}
		// NVIDIA's standard ratios: native (DLAA), Quality, Balanced, Performance.
		constexpr float k_TraceScales[] = { 1.0f, 2.0f / 3.0f, 0.58f, 0.5f };
		const float traceScale = k_TraceScales[std::min(m_Options.PathTracerReconstructionMode, 3u)];
		const uint32_t traceWidth = std::max(1u, static_cast<uint32_t>(std::lround(m_ViewportWidth * traceScale)));
		const uint32_t traceHeight = std::max(1u, static_cast<uint32_t>(std::lround(m_ViewportHeight * traceScale)));
		if (m_PathTraceReconstruction)
		{
			auto existing = m_PathTraceReconstruction.As<PathTraceReconstruction>();
			if (existing->Output->GetWidth() == m_ViewportWidth && existing->Output->GetHeight() == m_ViewportHeight
				&& existing->Input->GetWidth() == traceWidth && existing->Input->GetHeight() == traceHeight)
				return existing;
		}
		if (HasRayReconstruction())
		{
			auto library = Renderer::GetShaderLibrary();
			if (!library->GetShaders().contains("PathTraceReconstruction"))
				library->Load("Resources/Shaders/PathTracing/PathTraceReconstruction.glsl");
			// Accumulate as usual while a worker compiles it; nothing is latched.
			if (library->GetShaders().contains("PathTraceReconstruction") && !RayTracingShadersReady({ "PathTraceReconstruction" }))
				return nullptr;
			if (library->GetShaders().contains("PathTraceReconstruction"))
			{
				auto state = Ref<PathTraceReconstruction>::Create();
				const auto createImage = [&](ImageFormat format, const char* label, bool output = false)
				{
					ImageSpecification spec;
					spec.Format = format;
					spec.Usage = ImageUsage::Storage;
					spec.Width = output ? m_ViewportWidth : traceWidth;
					spec.Height = output ? m_ViewportHeight : traceHeight;
					spec.DebugName = label;
					auto image = Image2D::Create(spec);
					image->Invalidate();
					return image;
				};
				state->Input = createImage(ImageFormat::RGBA16F, "DLSS RR Input");
				state->Guides.Motion = createImage(ImageFormat::RG16F, "DLSS RR Motion");
				state->Guides.ViewDepth = createImage(ImageFormat::RED32F, "DLSS RR View Depth");
				state->Guides.Normals = createImage(ImageFormat::RGBA16F, "DLSS RR Normals and Roughness");
				state->Guides.DiffuseAlbedo = createImage(ImageFormat::RGBA16F, "DLSS RR Diffuse Albedo");
				state->Guides.SpecularAlbedo = createImage(ImageFormat::RGBA16F, "DLSS RR Specular Albedo");
				state->Guides.SpecularHitDistance = createImage(ImageFormat::RED32F, "DLSS RR Specular Hit Distance");
				state->Output = createImage(ImageFormat::RGBA16F, "DLSS RR Result", true);
				StorageBufferSpecification motionSpec;
				motionSpec.DebugName = "DLSS RR Object Motion";
				state->ObjectMotion = StorageBuffer::Create((1u + 3u * PathTraceReconstruction::MaxMoving) * sizeof(glm::vec4), motionSpec);
				state->Trace = CreatePathTracePass(library->Get("PathTraceReconstruction"), state.Raw());
				if (state->Trace)
				{
					m_PathTraceReconstruction = state;
					return state;
				}
			}
		}
		LUX_CORE_WARN_TAG("Renderer", "[PathTracer] DLSS Ray Reconstruction unavailable; using accumulation");
		m_PathTraceReconstructionUnavailable = true;
		return nullptr;
	}

	Ref<SceneRenderer::PathTraceFast> SceneRenderer::EnsurePathTraceFast()
	{
		if (m_PathTraceFastUnavailable || !m_PreDepthPass)
			return nullptr;
		if (!m_PathTraceFast)
		{
			auto library = Renderer::GetShaderLibrary();
			for (const char* name : { "PathTraceReproject", "PathTraceGuides", "PathTraceResolve", "RadianceHashSweep" })
			{
				if (!library->GetShaders().contains(name))
					library->Load(std::string("Resources/Shaders/PathTracing/") + name + ".glsl");
				if (!library->GetShaders().contains(name))
				{
					LUX_CORE_ERROR_TAG("Renderer", "[PathTracer] {}.glsl did not compile; every pixel is traced every frame", name);
					m_PathTraceFastUnavailable = true;
					return nullptr;
				}
			}
			if (!RayTracingShadersReady({ "PathTraceReproject", "PathTraceGuides", "PathTraceResolve", "RadianceHashSweep" }))
				return nullptr;

			auto fast = Ref<PathTraceFast>::Create();
			const auto createImage = [&](ImageFormat format, const char* label)
			{
				ImageSpecification spec;
				spec.Format = format;
				spec.Usage = ImageUsage::Storage;
				spec.Width = m_ViewportWidth;
				spec.Height = m_ViewportHeight;
				spec.DebugName = label;
				auto image = Image2D::Create(spec);
				image->Invalidate();
				return image;
			};
			fast->Accum = createImage(ImageFormat::RGBA32F, "PathTrace-Reprojected");
			fast->Temp[0] = createImage(ImageFormat::RGBA16F, "PathTrace-Light");
			fast->Temp[1] = createImage(ImageFormat::RGBA16F, "PathTrace-Filter");
			fast->Guide = createImage(ImageFormat::RGBA16F, "PathTrace-Guide");
			fast->Reflectance = createImage(ImageFormat::RGBA16F, "PathTrace-Reflectance");

			const auto createPass = [&](const char* name)
			{
				ComputePassSpecification spec;
				spec.DebugName = name;
				spec.Pipeline = PipelineCompute::Create(library->Get(name));
				auto pass = ComputePass::Create(spec);
				pass->SetInput("Camera", m_UBSCamera);
				pass->SetInput("u_PTFDepth", m_PreDepthPass->GetDepthOutput());
				pass->SetInput("u_PTFNormal", GetGeometryNormalOutput());
				pass->SetInput("u_PTFBaseColor", GetGeometryBaseColorOutput());
				pass->SetInput("u_PTFMetalRough", GetGeometryMetalRoughOutput());
				pass->SetInput("u_RTScene", Ref<RHIAccelerationStructure>(m_RayTracingScene));
				return pass;
			};
			fast->Reproject = createPass("PathTraceReproject");
			fast->Reproject->SetInput("u_PTFPrevAccum", m_PathTraceAccumImage);
			fast->Reproject->SetInput("u_PTFPrevGuide", fast->Guide);
			fast->Reproject->SetInput("u_PTFPrevReflectance", fast->Reflectance);
			fast->Reproject->SetInput("o_PTFAccum", fast->Accum);
			bool valid = fast->Reproject->Validate();
			fast->Guides = createPass("PathTraceGuides");
			fast->Guides->SetInput("u_PTFAccumulated", m_PathTraceAccumImage);
			fast->Guides->SetInput("o_PTFLight", fast->Temp[0]);
			fast->Guides->SetInput("o_PTFGuide", fast->Guide);
			fast->Guides->SetInput("o_PTFReflectance", fast->Reflectance);
			valid &= fast->Guides->Validate();
			const Ref<Image2D> chain[PathTraceFast::Iterations + 1] = { fast->Temp[0], fast->Temp[1], m_PathTraceImage };
			for (uint32_t i = 0; i < PathTraceFast::Iterations; i++)
			{
				ComputePassSpecification spec;
				spec.DebugName = "PathTraceResolve";
				spec.Pipeline = PipelineCompute::Create(library->Get("PathTraceResolve"));
				fast->Resolve[i] = ComputePass::Create(spec);
				fast->Resolve[i]->SetInput("Camera", m_UBSCamera);
				fast->Resolve[i]->SetInput("u_PTFInput", chain[i]);
				fast->Resolve[i]->SetInput("o_PTFOutput", chain[i + 1]);
				fast->Resolve[i]->SetInput("u_PTFGuide", fast->Guide);
				fast->Resolve[i]->SetInput("u_PTFReflectance", fast->Reflectance);
				valid &= fast->Resolve[i]->Validate();
			}
			m_PathTraceCache->Resize(PathTraceFast::CacheEntryBytes << PathTraceFast::CacheBits);
			ComputePassSpecification sweepSpec;
			sweepSpec.DebugName = "RadianceHashSweep";
			sweepSpec.Pipeline = PipelineCompute::Create(library->Get("RadianceHashSweep"));
			fast->CacheSweep = ComputePass::Create(sweepSpec);
			fast->CacheSweep->SetInput("RadianceHash", m_PathTraceCache);
			valid &= fast->CacheSweep->Validate();
			if (!valid)
			{
				LUX_CORE_ERROR_TAG("Renderer", "[PathTracer] fast mode inputs do not match its shaders; every pixel is traced every frame");
				m_PathTraceFastUnavailable = true;
				return nullptr;
			}
			Renderer::Submit([fast]() mutable
			{
				fast->Reproject->Bake();
				fast->Guides->Bake();
				fast->CacheSweep->Bake();
				for (auto& pass : fast->Resolve)
					pass->Bake();
			});
			m_PathTraceFast = fast;
		}

		auto fast = m_PathTraceFast.As<PathTraceFast>();
		if (fast->Accum->GetWidth() != m_ViewportWidth || fast->Accum->GetHeight() != m_ViewportHeight)
			for (Ref<Image2D> image : { fast->Accum, fast->Temp[0], fast->Temp[1], fast->Guide, fast->Reflectance })
				image->Resize(m_ViewportWidth, m_ViewportHeight);
		// The G-buffer is recreated on a resize.
		const auto setGuides = [&](Ref<ComputePass>& pass)
		{
			pass->SetInput("u_PTFDepth", m_PreDepthPass->GetDepthOutput());
			pass->SetInput("u_PTFNormal", GetGeometryNormalOutput());
			pass->SetInput("u_PTFBaseColor", GetGeometryBaseColorOutput());
			pass->SetInput("u_PTFMetalRough", GetGeometryMetalRoughOutput());
		};
		setGuides(fast->Reproject);
		setGuides(fast->Guides);
		return fast;
	}

	bool SceneRenderer::EnsurePathTraceSER()
	{
		if (m_PathTraceSERPass)
			return true;
		if (m_PathTraceSERUnavailable)
			return false;
		// Exported players get no SER shader: its compile can take many minutes, so the export leaves it out.
		if (!RHIDevice::SupportsShaderExecutionReordering() || !ShaderCompiler::IsAvailable())
		{
			LUX_CORE_WARN_TAG("Renderer", "[PathTracer] shader execution reordering is unavailable on this device");
			m_PathTraceSERUnavailable = true;
			return false;
		}

		auto library = Renderer::GetShaderLibrary();
		if (!library->GetShaders().contains("PathTraceSER"))
			library->Load("Resources/Shaders/PathTracing/PathTraceSER.glsl");
		if (library->GetShaders().contains("PathTraceSER") && !RayTracingShadersReady({ "PathTraceSER" }))
			return false;
		if (library->GetShaders().contains("PathTraceSER"))
			m_PathTraceSERPass = CreatePathTracePass(library->Get("PathTraceSER"));
		if (!m_PathTraceSERPass)
		{
			LUX_CORE_ERROR_TAG("Renderer", "[PathTracer] could not initialize SER; using compute ray queries");
			m_PathTraceSERUnavailable = true;
			return false;
		}
		LUX_CORE_INFO_TAG("Renderer", "[PathTracer] shader execution reordering pipeline ready");
		return true;
	}

	bool SceneRenderer::EnsurePathTraceWavefront()
	{
		if (m_PathTraceWavefrontPass)
			return true;
		if (m_PathTraceWavefrontUnavailable || !m_PathTracePass)
			return false;
		auto library = Renderer::GetShaderLibrary();
		if (library->GetShaders().find("PathTraceWavefront") == library->GetShaders().end())
			library->Load("Resources/Shaders/PathTracing/PathTraceWavefront.glsl");
		if (library->GetShaders().find("PathTraceWavefront") == library->GetShaders().end())
		{
			LUX_CORE_ERROR_TAG("Renderer", "[PathTracer] PathTraceWavefront.glsl did not compile; ray sorting is off for this session");
			m_PathTraceWavefrontUnavailable = true;
			return false;
		}
		if (!RayTracingShadersReady({ "PathTraceWavefront" }))
			return false;
		StorageBufferSpecification spec;
		spec.GPUOnly = true;
		spec.DebugName = "PathTrace States";
		m_PTWStates = StorageBuffer::Create(256, spec);
		spec.DebugName = "PathTrace Keys";
		m_PTWKeys = StorageBuffer::Create(256, spec);
		spec.DebugName = "PathTrace Bins";
		m_PTWBins = StorageBuffer::Create(256 * sizeof(uint32_t), spec);
		spec.DebugName = "PathTrace Sorted";
		m_PTWSorted = StorageBuffer::Create(256, spec);

		ComputePassSpecification passSpec;
		passSpec.DebugName = "PathTraceWavefront";
		passSpec.Pipeline = PipelineCompute::Create(library->Get("PathTraceWavefront"));
		Ref<ComputePass> pass = ComputePass::Create(passSpec);
		pass->SetInput("Camera", m_UBSCamera);
		pass->SetInput("u_RTScene", Ref<RHIAccelerationStructure>(m_RayTracingScene));
		pass->SetInput("RTVertices", m_RayTracingScene->GetVertexBuffer());
		pass->SetInput("RTIndices", m_RayTracingScene->GetIndexBuffer());
		pass->SetInput("RTInstances", m_RayTracingScene->GetInstanceBuffer());
		pass->SetInput("RTLights", m_PathTraceLights);
		pass->SetInput("o_PathTraceAccum", m_PathTraceAccumImage);
		pass->SetInput("o_PathTraceImage", m_PathTraceImage);
		pass->SetInput("PathStates", m_PTWStates);
		pass->SetInput("PathKeys", m_PTWKeys);
		pass->SetInput("PathBins", m_PTWBins);
		pass->SetInput("PathSorted", m_PTWSorted);
		PreparePathTraceEnvironment(pass, true);
		if (!pass->Validate())
		{
			LUX_CORE_ERROR_TAG("Renderer", "[PathTracer] the wavefront pass inputs do not match its shader; ray sorting is off for this session");
			m_PathTraceWavefrontUnavailable = true;
			return false;
		}
		Renderer::Submit([pass]() mutable { pass->Bake(); });
		m_PathTraceWavefrontPass = pass;
		LUX_CORE_INFO_TAG("Renderer", "[PathTracer] ray sorting ready");
		return true;
	}

	bool SceneRenderer::EnsureReSTIRDI()
	{
		if (m_ReSTIRDirect)
			return true;
		if (m_ReSTIRDIUnavailable || !m_PathTracePass)
			return false;
		auto library = Renderer::GetShaderLibrary();
		if (library->GetShaders().find("ReSTIRDI") == library->GetShaders().end())
			library->Load("Resources/Shaders/PathTracing/ReSTIRDI.glsl");
		if (library->GetShaders().find("ReSTIRDI") == library->GetShaders().end())
		{
			LUX_CORE_ERROR_TAG("Renderer", "[ReSTIR] ReSTIRDI.glsl did not compile; ReSTIR DI is off for this session");
			m_ReSTIRDIUnavailable = true;
			return false;
		}
		if (!RayTracingShadersReady({ "ReSTIRDI" }))
			return false;
		auto createImage = [&](ImageFormat format, const char* name) -> Ref<Image2D>
		{
			ImageSpecification spec;
			spec.Format = format;
			spec.Usage = ImageUsage::Storage;
			spec.Width = std::max(1u, m_ViewportWidth);
			spec.Height = std::max(1u, m_ViewportHeight);
			spec.DebugName = name;
			Ref<Image2D> image = Image2D::Create(spec);
			image->Invalidate();
			return image;
		};
		for (int i = 0; i < 2; i++)
		{
			m_ReSTIRResA[i] = createImage(ImageFormat::RGBA32F, "ReSTIR-ResA");
			m_ReSTIRResB[i] = createImage(ImageFormat::RGBA32F, "ReSTIR-ResB");
			m_ReSTIRGPos[i] = createImage(ImageFormat::RGBA32F, "ReSTIR-GPos");
			m_ReSTIRGNormal[i] = createImage(ImageFormat::RGBA16F, "ReSTIR-GNormal");
		}
		m_ReSTIRDirect = createImage(ImageFormat::RGBA16F, "ReSTIR-Direct");

		bool valid = true;
		for (int i = 0; i < 2 && valid; i++)
		{
			const int prev = 1 - i;
			ComputePassSpecification spec;
			spec.DebugName = "ReSTIRDI";
			spec.Pipeline = PipelineCompute::Create(library->Get("ReSTIRDI"));
			Ref<ComputePass> pass = ComputePass::Create(spec);
			pass->SetInput("Camera", m_UBSCamera);
			pass->SetInput("u_RTScene", Ref<RHIAccelerationStructure>(m_RayTracingScene));
			pass->SetInput("RTVertices", m_RayTracingScene->GetVertexBuffer());
			pass->SetInput("RTIndices", m_RayTracingScene->GetIndexBuffer());
			pass->SetInput("RTInstances", m_RayTracingScene->GetInstanceBuffer());
			pass->SetInput("RTLights", m_PathTraceLights);
			pass->SetInput("o_RDResA", m_ReSTIRResA[i]);
			pass->SetInput("o_RDResB", m_ReSTIRResB[i]);
			pass->SetInput("o_RDGPos", m_ReSTIRGPos[i]);
			pass->SetInput("o_RDGNormal", m_ReSTIRGNormal[i]);
			pass->SetInput("o_RDDirect", m_ReSTIRDirect);
			pass->SetInput("u_RDPrevResA", m_ReSTIRResA[prev]);
			pass->SetInput("u_RDPrevResB", m_ReSTIRResB[prev]);
			pass->SetInput("u_RDPrevGPos", m_ReSTIRGPos[prev]);
			pass->SetInput("u_RDPrevGNormal", m_ReSTIRGNormal[prev]);
			PreparePathTraceEnvironment(pass, true);
			valid = pass->Validate();
			if (valid)
				Renderer::Submit([pass]() mutable { pass->Bake(); });
			m_ReSTIRDIPasses[i] = pass;
		}
		if (!valid)
		{
			LUX_CORE_ERROR_TAG("Renderer", "[ReSTIR] pass inputs do not match the shader; ReSTIR DI is off for this session");
			m_ReSTIRDirect = nullptr;
			m_ReSTIRDIUnavailable = true;
			return false;
		}
		LUX_CORE_INFO_TAG("Renderer", "[ReSTIR] DI ready");
		return true;
	}

	void SceneRenderer::PathTracePass()
	{
		ScopedCPUProfile cpuProfile(*this, "PathTracePass");
		ApplyRTTuning();
		if (m_ViewportWidth == 0 || m_ViewportHeight == 0 || !EnsurePathTracer())
			return;
		const float adaptiveThreshold = std::max(m_Options.PathTracerAdaptiveThreshold, 0.0f);
		const uint32_t debugView = m_Options.PathTracerDebugView != 0 ? std::min(m_Options.PathTracerDebugView, 4u) : (m_Options.PathTracerSampleHeatmap ? 4u : 0u);
		const bool trackVariance = adaptiveThreshold > 0.0f || debugView == 3u;

		// Targets follow the viewport.
		if (m_PathTraceImage->GetWidth() != m_ViewportWidth || m_PathTraceImage->GetHeight() != m_ViewportHeight)
		{
			m_PathTraceAccumImage->Resize(m_ViewportWidth, m_ViewportHeight);
			m_PathTraceImage->Resize(m_ViewportWidth, m_ViewportHeight);
			if (m_PathTraceDiffImage)
				m_PathTraceDiffImage->Resize(m_ViewportWidth, m_ViewportHeight);
		}
		// Fast sampling and the full-resolution variance estimator are mutually exclusive.
		const bool tileHistory = m_Options.PathTracerFast && m_Options.PathTracerRadianceCache && m_Lightmap && m_Options.EnableLightmaps;
		const uint32_t momentsWidth = trackVariance ? m_ViewportWidth : (tileHistory ? (m_ViewportWidth + 3u) / 4u : 1u);
		const uint32_t momentsHeight = trackVariance ? m_ViewportHeight : (tileHistory ? (m_ViewportHeight + 3u) / 4u : 1u);
		if (m_PathTraceMomentsImage->GetWidth() != momentsWidth || m_PathTraceMomentsImage->GetHeight() != momentsHeight)
			m_PathTraceMomentsImage->Resize(momentsWidth, momentsHeight);

		const auto instanceSnapshot = GetRayTracingInstances();
		const auto* materials = m_SubmittedRenderScene ? &m_SubmittedRenderScene->GetMaterialScene() : nullptr;
		const uint64_t materialVersion = materials ? materials->GetVersion() : 0;
		// Textures finish loading after their materials: samples taken with the placeholders must not stay in the image.
		WordHasher64 textureSignature;
		for (const Ref<Texture2D>& texture : m_GPUMaterialTextures)
			textureSignature.AddValue(texture ? texture->GetHash() : uint64_t(0));
		const bool hasCutouts = instanceSnapshot->GetPathTraceLists().HasCutouts || m_ParticlesNeedCutout;
		// Clouds have their own kernels, without and with cutouts. The other modes know nothing about them: the fast mode and Ray
		// Reconstruction reuse earlier frames guided by a G-buffer without clouds, which would smear them.
		const Ref<CloudRenderer> clouds = GetClouds() && GetClouds()->IsValid() ? GetClouds() : nullptr; // placed clouds or sky layers
		Ref<ComputePass>& cloudPass = hasCutouts ? m_PathTraceCloudsCutoutPass : m_PathTraceCloudsPass;
		if (clouds ? !EnsurePathTraceVariant(hasCutouts ? "PathTraceCloudsCutout" : "PathTraceClouds", cloudPass,
				hasCutouts ? m_PathTraceCloudsCutoutUnavailable : m_PathTraceCloudsUnavailable)
			: hasCutouts && !EnsurePathTraceVariant("PathTraceCutout", m_PathTraceCutoutPass, m_PathTraceCutoutUnavailable))
			return;
		GetOrCreatePassProfile("RTPathTrace").GPUActive = true;
		// The SER pipeline has no any-hit stage. Keep ordinary cutouts on the query path.
		Ref<ComputePass> pass = clouds ? cloudPass : hasCutouts ? m_PathTraceCutoutPass : m_PathTracePass;
		Ref<ComputePass> serPass = !clouds && !hasCutouts && m_Options.PathTracerShaderExecutionReordering && EnsurePathTraceSER() ? m_PathTraceSERPass : nullptr;
		const bool restirDI = !clouds && m_Options.PathTracerReSTIRDI && EnsureReSTIRDI();
		const bool raySort = !clouds && !serPass && m_Options.PathTracerRaySort && !restirDI &&
			adaptiveThreshold == 0.0f && debugView == 0u && EnsurePathTraceWavefront();
		if (restirDI)
			GetOrCreatePassProfile("ReSTIRDI").GPUActive = true;
		if (restirDI)
		{
			if (m_ReSTIRDirect->GetWidth() != m_ViewportWidth || m_ReSTIRDirect->GetHeight() != m_ViewportHeight)
			{
				m_ReSTIRDirect->Resize(m_ViewportWidth, m_ViewportHeight);
				for (int i = 0; i < 2; i++)
				{
					m_ReSTIRResA[i]->Resize(m_ViewportWidth, m_ViewportHeight);
					m_ReSTIRResB[i]->Resize(m_ViewportWidth, m_ViewportHeight);
					m_ReSTIRGPos[i]->Resize(m_ViewportWidth, m_ViewportHeight);
					m_ReSTIRGNormal[i]->Resize(m_ViewportWidth, m_ViewportHeight);
				}
			}
		}

		const bool diff = m_Options.PathTracerDiffHeatmap && EnsurePathTraceDiff();

		const bool sampleMeshLights = m_Options.PathTracerSampleEmissiveMeshes && (m_Options.PathTracerMIS || restirDI);
		auto lights = GetRayTracingLights(sampleMeshLights ? instanceSnapshot.Raw() : nullptr);

		const bool uniformEnvironment = m_Options.PathTracerUniformEnvironment;
		const float environmentIntensity = m_FrameEnvironment.EnvironmentIntensity;
		const uint32_t maxBounces = std::clamp(m_Options.PathTracerMaxBounces, 1u, 16u);
		const uint32_t targetSamples = std::max(1u, m_Options.PathTracerTargetSamples);
		const uint32_t resetCounter = m_Options.PathTracerResetCounter;
		const uint32_t stepCounter = m_Options.PathTracerStepCounter;
		const bool paused = m_Options.PathTracerPaused;
		const float fireflyClamp = std::isfinite(m_Options.PathTracerFireflyClamp)
			? std::clamp(m_Options.PathTracerFireflyClamp, 0.0f, 65504.0f) : ScenePathTracingSettings{}.FireflyClamp;
		const bool skyLayers = m_CloudLayer.Enabled
			&& std::any_of(m_CloudLayer.Layers.begin(), m_CloudLayer.Layers.end(), [](const CloudLayer& layer) { return layer.Enabled; });
		const uint32_t cloudScatterLimit = std::max(m_Options.Clouds.PathTracePreview && skyLayers
			? std::min(m_Options.Clouds.PathTracePreviewScatters, m_Options.Clouds.PathTraceMaxScatters) : m_Options.Clouds.PathTraceMaxScatters, 1u);
		// w: the cloud kernel's scatter limit (the fast mode, the only other user of w, is off with clouds).
		const glm::vec4 fogMedium(std::max(m_Options.PathTracerFogDensity, 0.0f), std::clamp(m_Options.PathTracerFogAnisotropy, -0.99f, 0.99f), std::max(m_Options.PathTracerFogRadius, 0.0f),
			clouds ? static_cast<float>(cloudScatterLimit) : 0.0f);
		const glm::vec4 fogAlbedo(m_Options.PathTracerFogAlbedo, 0.0f);
		const glm::vec4 fogCenter(m_Options.PathTracerFogCenter, 0.0f);
		const float furnaceRadiance = m_Options.PathTracerFurnaceRadiance;
		const uint32_t width = m_ViewportWidth;
		const uint32_t height = m_ViewportHeight;
		const uint32_t reconstructionSamples = std::clamp(m_Options.PathTracerReconstructionSamples, 1u, 16u);
		const auto view = m_SceneData.SceneCamera.ViewMatrix;
		const glm::mat4 projection = m_SceneData.SceneCamera.Camera.GetProjectionMatrix();
		const bool wantsReconstruction = !clouds && m_Options.PathTracerReconstruction && !paused && !raySort && !serPass && !restirDI &&
			!diff && !debugView && adaptiveThreshold == 0.0f && projection[3][3] != 1.0f;
		auto reconstruction = wantsReconstruction ? EnsurePathTraceReconstruction() : Ref<PathTraceReconstruction>{};
		if (reconstruction)
		{
			PreparePathTraceEnvironment(reconstruction->Trace);
			GetOrCreatePassProfile("RTDLSSRayReconstruction").GPUActive = true;
		}
		else if (!wantsReconstruction)
			m_PathTraceReconstruction = nullptr;
		const bool wantsFast = !clouds && m_Options.PathTracerFast && !reconstruction && !raySort && !serPass && !diff && !debugView
			&& adaptiveThreshold == 0.0f && projection[3][3] != 1.0f;
		const bool glass = m_Options.PathTracerGlass && instanceSnapshot->HasGlass();
		const bool radianceCache = m_Options.PathTracerRadianceCache;
		const uint32_t fasterFilter = m_Options.PathTracerFasterFilter ? 1u : 0u;
		auto fast = wantsFast ? EnsurePathTraceFast() : Ref<PathTraceFast>{};
		if (fast)
		{
			GetOrCreatePassProfile("RTPathTraceReproject").GPUActive = true;
			GetOrCreatePassProfile("RTPathTraceResolve").GPUActive = true;
		}

		WordHasher64 signatureHasher;
		signatureHasher.AddValue(projection);
		lights->AddToSignature(signatureHasher);
		signatureHasher.AddValue(maxBounces);
		signatureHasher.AddValue(width);
		signatureHasher.AddValue(height);
		signatureHasher.AddValue(uniformEnvironment);
		signatureHasher.AddValue(environmentIntensity);
		signatureHasher.AddValue(materialVersion);
		signatureHasher.AddValue(textureSignature.Get());
		signatureHasher.AddValue(adaptiveThreshold);
		signatureHasher.AddValue(debugView);
		signatureHasher.AddValue(raySort);
		signatureHasher.AddValue(fogMedium);
		signatureHasher.AddValue(furnaceRadiance);
		signatureHasher.AddValue(fireflyClamp);
		signatureHasher.AddValue(fogAlbedo);
		signatureHasher.AddValue(fogCenter);
		if (clouds)
		{
			const auto cloudData = clouds->GetSignatureData();
			signatureHasher.Add(cloudData.data(), cloudData.size());
			signatureHasher.AddValue(clouds->GetWindTime());
		}

		Ref<RenderCommandBuffer> cb = m_CommandBuffer;
		Ref<RayTracingScene> scene = m_RayTracingScene;
		Ref<PathTraceLightBuffer> lightBuffer = m_PathTraceLights;
		Ref<Image2D> image = m_PathTraceImage;
		Ref<Image2D> accum = m_PathTraceAccumImage;
		Ref<Image2D> sceneColor = GetSceneColorOutput();
		std::shared_ptr<PathTraceState> state = m_PathTraceState;
		PathTraceEnvParams envParams = PreparePathTraceEnvironment(pass);
		if (serPass)
			PreparePathTraceEnvironment(serPass);
		if (restirDI)
			envParams.Flags |= 8; // FLAG_RESTIR_DI
		if (m_Options.PathTracerMIS && (envParams.Flags & 2) != 0)
			envParams.Flags |= 1024; // FLAG_ENV_SAMPLING
		// The sky cube holds no sun disc (see SkyboxPass, which draws it for the raster frame).
		const std::optional<Environment::ClearSky> sunDisc = !uniformEnvironment && (envParams.Flags & 2) != 0 && m_FrameEnvironment.SkyboxLod <= 0.0f
			? m_FrameEnvironment.Environment->Sky : std::nullopt;
		if (sunDisc)
			envParams.Flags |= 4096; // FLAG_SUN_DISC
		signatureHasher.AddValue(envParams.Rotation);
		signatureHasher.AddValue(envParams.RadianceIdentity);
		Ref<ComputePass> wavefront = raySort ? m_PathTraceWavefrontPass : nullptr;
		Ref<StorageBuffer> wavefrontBuffers[4] = { m_PTWStates, m_PTWKeys, m_PTWBins, m_PTWSorted };
		Ref<ComputePass> restirPasses[2] = { restirDI ? m_ReSTIRDIPasses[0] : nullptr, restirDI ? m_ReSTIRDIPasses[1] : nullptr };
		const Ref<Texture2D> defaultDirect = Renderer::GetBlackTexture();
		const Ref<Image2D> restirDirect = restirDI ? m_ReSTIRDirect : nullptr;
		// Only when the tracer covers deferred lighting does scene colour still hold
		// the G-buffer emission and baked diffuse term. Never feed a lit frame back.
		const bool bakedDiffuse = fast && radianceCache && sceneColor && m_Lightmap && m_Options.EnableLightmaps
			&& !m_Options.EnableRealtimeGI && !restirDI && !uniformEnvironment && !IsLightmapBaking()
			&& m_LightmapRectState == LightmapRectState::Uploaded && !m_LightmapRectItems.empty()
			&& m_DebugViewMode == DebugViewMode::Final && !m_FrameEnvironment.PostProcess.HeightFog.Enabled
			&& !m_Options.EnableRTGI && !m_Options.EnableRTReflections && !m_Options.EnableRTCaustics
			&& GetMeshPass(MeshPassType::Transparent).DrawList.empty();
		const bool readBake = bakedDiffuse && PathTracerCoversRaster();
		if (bakedDiffuse)
			signatureHasher.AddValue(m_Lightmap.Raw());
		if (wavefront)
			PreparePathTraceEnvironment(wavefront);
		if (restirDI)
		{
			PreparePathTraceEnvironment(restirPasses[0]);
			PreparePathTraceEnvironment(restirPasses[1]);
		}
		signatureHasher.AddValue(envParams.Flags);
		signatureHasher.AddValue(envParams.RadianceIdentity);
		signatureHasher.AddValue(envParams.Rotation);
		const uint64_t signature = signatureHasher.Get();
		Ref<ComputePass> diffPass = diff ? m_PathTraceDiffPass : nullptr;
		Ref<Image2D> diffImage = diff ? m_PathTraceDiffImage : nullptr;
		Ref<StorageBuffer> diffPartials = diff ? m_PathTraceDiffPartials : nullptr;
		const float diffScale = m_Options.PathTracerDiffScale;
		const float diffPeak = std::max(m_Options.PathTracerDiffPeak, 0.01f);

		Renderer::Submit([=]() mutable
		{
			const bool ser = serPass && serPass->GetPipeline()->GetNRIPipeline();
			const bool reconstruct = reconstruction && reconstruction->Trace->GetPipeline()->GetNRIPipeline()
				&& !reconstruction->Failed.load(std::memory_order_acquire);
			state->ReconstructionActive.store(false, std::memory_order_release);
			state->FramesPerSample = fast ? PathTraceFast::Stride * PathTraceFast::Stride : 1u;
			signatureHasher.AddValue(ser);
			signatureHasher.AddValue(reconstruct);
			signatureHasher.AddValue(static_cast<bool>(fast));
			if (fast)
			{
				signatureHasher.AddValue(glass);
				signatureHasher.AddValue(fasterFilter);
				signatureHasher.AddValue(radianceCache);
			}
			if (!fast)
				signatureHasher.AddValue(view);
			const uint64_t dispatchSignature = signatureHasher.Get();
			const uint64_t sceneRevision = scene->RT_Update(cb, *instanceSnapshot);
			const bool sceneChanged = state->SceneRevision != sceneRevision;
			state->SceneRevision = sceneRevision;
			const bool resetRequested = state->ResetCounter != resetCounter;
			const glm::mat4 viewProjection = projection * view;
			const bool restart = state->Signature != dispatchSignature || resetRequested;
			const bool moved = fast && (restart || sceneChanged || state->ViewProjection != viewProjection);
			if (moved || !readBake || paused)
				state->GridAge = 0;
			if (sceneChanged || moved || restart)
			{
				state->Frame = 0;
				state->Signature = dispatchSignature;
				state->ResetCounter = resetCounter;
			}
			state->Presented.store(false, std::memory_order_release);
			// Clouds are traced without any geometry; a bare sky is left to the raster frame.
			if (!(clouds ? scene->HasTLAS() : scene->IsValid()))
				return; // nothing to trace: leave the raster frame in scene colour

			const bool stepRequested = paused && state->StepCounter != stepCounter;
			state->StepCounter = stepCounter;
			const uint32_t accumulated = state->Frame.load();
			const uint32_t cachedFrames = std::min(PathTraceFast::CacheSamples, targetSamples / 4u) * state->FramesPerSample;
			if (reconstruct || (accumulated < targetSamples * state->FramesPerSample && (!paused || accumulated == 0 || stepRequested)))
			{
				Ref<ComputePass>& activeTrace = wavefront ? wavefront : (ser ? serPass : pass);
				if (!activeTrace->GetPipeline()->GetNRIPipeline())
				{
					// Rebuilding on a worker after a shader reload: keep the accumulation, draw nothing new, say nothing.
					if (activeTrace->GetPipeline()->IsNRIPipelinePending())
						return;
					if (state->TracePipelineAvailable)
						LUX_CORE_ERROR_TAG("Renderer", "[PathTracer] {} pipeline is unavailable", activeTrace->GetSpecification().DebugName);
					state->TracePipelineAvailable = false;
					state->Frame = 0;
					return;
				}
				state->TracePipelineAvailable = true;

				if (!lightBuffer->RT_Upload(*cb, lights))
					return;

				PathTracePush push = {};
				push.SizeFrameBounces = glm::uvec4(width, height, state->Frame.load(), maxBounces);
				push.Counts = glm::uvec4(lights->GetLightCount(), uniformEnvironment ? 1u : 0u, std::bit_cast<uint32_t>(adaptiveThreshold), debugView);
				push.SkyRadiance = glm::vec4(uniformEnvironment ? glm::vec3(furnaceRadiance) : glm::vec3(0.35f, 0.5f, 0.8f) * environmentIntensity, 0.0f);
				push.GroundRadiance = glm::vec4(uniformEnvironment ? glm::vec3(furnaceRadiance) : glm::vec3(0.12f, 0.1f, 0.09f) * environmentIntensity, 0.0f);
				ApplyPathTraceEnvironment(push, envParams);
				if (sunDisc) // the sky/ground colours are unused with an environment map
				{
					push.SkyRadiance = glm::vec4(sunDisc->SunDirection, push.SkyRadiance.a);
					push.GroundRadiance = glm::vec4(sunDisc->Turbidity, Environment::ClearSky::DiscRadiance, 0.0f, push.GroundRadiance.a);
				}
				push.Medium = fogMedium;
				push.MediumAlbedo = fogAlbedo;
				push.MediumAlbedo.w = fireflyClamp;
				push.MediumCenter = fogCenter;

				if (reconstruct && sceneColor)
				{
					const uint64_t frame = Renderer::RT_GetFrameNumber();
					const uint32_t sequence = static_cast<uint32_t>(frame % 1024) + 1;
					const glm::vec2 jitter(RadicalInverse(sequence, 2) - 0.5f, RadicalInverse(sequence, 3) - 0.5f);
					// Moving objects and lights keep the history (motion vectors and the network handle them);
					// resetting on every change left one raw frame whenever anything moved.
					const auto& traced = instanceSnapshot->GetInstances();
					const uint32_t moving = static_cast<uint32_t>(std::min<size_t>(traced.size(), PathTraceReconstruction::MaxMoving));
					const bool reset = resetRequested || reconstruction->PreviousTransforms.size() != traced.size() ||
						state->ReconstructionFrame + 1 != frame;
					reconstruction->PreviousTransforms.resize(traced.size());
					reconstruction->PreviousMeshes.resize(traced.size());
					auto& rows = reconstruction->MotionRows;
					rows.resize(1u + 3u * moving);
					rows[0] = glm::vec4(std::bit_cast<float>(moving), 0.0f, 0.0f, 0.0f);
					for (uint32_t i = 0; i < moving; ++i)
					{
						glm::mat4& previous = reconstruction->PreviousTransforms[i];
						const glm::mat4& current = traced[i].ObjectToWorld;
						glm::mat4 toPrevious(1.0f);
						// The list can be reordered at the same size; a slot that now holds another mesh has no history.
						const std::pair<const void*, uint32_t> mesh(traced[i].Source.Raw(), traced[i].Submesh);
						const bool sameMesh = std::exchange(reconstruction->PreviousMeshes[i], mesh) == mesh;
						if (!reset && sameMesh && previous != current && glm::determinant(glm::mat3(current)) != 0.0f)
							toPrevious = glm::transpose(previous * glm::inverse(current));
						rows[1u + 3u * i] = toPrevious[0];
						rows[2u + 3u * i] = toPrevious[1];
						rows[3u + 3u * i] = toPrevious[2];
						previous = current;
					}
					reconstruction->ObjectMotion->RT_SetData(cb, rows.data(), static_cast<uint32_t>(rows.size() * sizeof(glm::vec4)));
					PathTracePush sample = push;
					sample.SizeFrameBounces.z = static_cast<uint32_t>(frame);
					sample.Counts.z = std::bit_cast<uint32_t>(jitter.x);
					sample.Counts.w = std::bit_cast<uint32_t>(jitter.y);
					// Texture mips follow the output's pixels, not the traced ones.
					sample.MediumCenter.w = static_cast<float>(height | (reconstructionSamples << 16u));
					const uint32_t traceWidth = reconstruction->Input->GetWidth();
					const uint32_t traceHeight = reconstruction->Input->GetHeight();
					sample.SizeFrameBounces.x = traceWidth;
					sample.SizeFrameBounces.y = traceHeight;
					Renderer::RT_BeginGPUPerfMarker(cb, "RTPathTrace");
					reconstruction->Trace->Prepare();
					Renderer::RT_DispatchCompute(*cb, *reconstruction->Trace, glm::uvec3((traceWidth + 7u) / 8u, (traceHeight + 7u) / 8u, 1u),
						Buffer(&sample, sizeof(sample)));
					Renderer::RT_EndGPUPerfMarker(cb);

					Renderer::RT_BeginGPUPerfMarker(cb, "RTDLSSRayReconstruction");
					const bool evaluated = reconstruction->Backend->RT_Evaluate(*cb, reconstruction->Input, reconstruction->Guides,
						// DLSS wants the shift a jittered projection would give the picture, the opposite of where we sample.
						reconstruction->Output, -jitter, view, projection, reset);
					Renderer::RT_EndGPUPerfMarker(cb);
					if (evaluated)
					{
						state->ReconstructionFrame = frame;
						state->ReconstructionActive.store(true, std::memory_order_release);
						state->Presented.store(true, std::memory_order_release);
						Renderer::RT_CopyImage(cb, reconstruction->Output, sceneColor);
						return;
					}
					reconstruction->Failed.store(true, std::memory_order_release);
				}

				if (restirPasses[0])
				{
					// Reservoirs: candidates + temporal / spatial reuse from the previous frame's set, one shadow ray, direct light image.
					PathTracePush restirPush = push;
					restirPush.Counts.z = state->Frame.load() > 0 ? 1u : 0u;
					restirPush.Counts.w = 4u;
					Renderer::RT_BeginGPUPerfMarker(cb, "ReSTIRDI");
					restirPasses[state->ReSTIRParity]->Prepare();
					Renderer::RT_DispatchCompute(*cb, *restirPasses[state->ReSTIRParity], glm::uvec3((width + 7u) / 8u, (height + 7u) / 8u, 1u), Buffer(&restirPush, sizeof(restirPush)));
					Renderer::RT_EndGPUPerfMarker(cb);
					state->ReSTIRParity ^= 1u;
				}

				// Alternate the two HDR histories on motion. Trace and filter directly in the
				// new history, avoiding a full RGBA32F copy after every reprojection.
				bool alternate = fast && state->ReprojectedHistory.load(std::memory_order_relaxed);
				glm::uvec2 traced(width, height);
				uint32_t advance = 1;
				if (fast)
				{
					if (moved)
					{
						// A changed scene keeps few samples: the light on a surface that stayed put may be different now.
						ReprojectPush reproject = {};
						reproject.PreviousViewProjection = state->ViewProjection;
						reproject.Params.y = glass ? 1.0f : 0.0f;
						reproject.Params.x = restart ? 0.0f : sceneChanged ? 4.0f : PathTraceFast::CarriedSamples;
						Renderer::RT_BeginGPUPerfMarker(cb, "RTPathTraceReproject");
						fast->Reproject->SetInput("u_PTFPrevAccum", alternate ? fast->Accum : accum);
						fast->Reproject->SetInput("o_PTFAccum", alternate ? accum : fast->Accum);
						fast->Reproject->Prepare();
						Renderer::RT_DispatchCompute(*cb, *fast->Reproject, glm::uvec3((width + 7u) / 8u, (height + 7u) / 8u, 1u), Buffer(&reproject, sizeof(reproject)));
						alternate = !alternate;
						Renderer::RT_EndGPUPerfMarker(cb);
						state->ViewProjection = viewProjection;
					}
					if (restart || (radianceCache && state->Frame.load() < cachedFrames))
					{
						const bool everything = restart || sceneChanged;
						const uint32_t slice = (1u << PathTraceFast::CacheBits) / PathTraceFast::CacheSlices;
						const glm::uvec4 sweep(everything ? 0u : state->Sequence % PathTraceFast::CacheSlices * slice, sceneChanged ? 32u : 4096u, restart, 0u);
						fast->CacheSweep->Prepare();
						Renderer::RT_DispatchCompute(*cb, *fast->CacheSweep, glm::uvec3(slice / 256u * (everything ? PathTraceFast::CacheSlices : 1u), 1u, 1u), Buffer(&sweep, sizeof(sweep)));
						push.Medium.w = radianceCache ? static_cast<float>(PathTraceFast::CacheBits) : 0.0f;
						if (readBake && !restart && !sceneChanged)
							push.Counts.w |= 1u << 20u;
					}
					// Never 0: the accumulation was cleared above, and most pixels do not trace in the first frame.
					push.SizeFrameBounces.z = ++state->Sequence;
					if (paused)
						advance = state->FramesPerSample; // one step is one whole sample
					else
					{
						// Bits 21..31 count stationary phases. The first sweep initializes every tile.
						if (!moved && (push.Counts.w & (1u << 20u)) != 0u)
							push.Counts.w |= (++state->GridAge & 2047u) << 21u;
						else
							state->GridAge = 0;
						const glm::uvec2 offset = k_FastOffsets[state->Sequence % std::size(k_FastOffsets)];
						push.Counts.w |= PathTraceFast::Stride << 8u | offset.x << 12u | offset.y << 16u;
						traced = (traced + PathTraceFast::Stride - 1u) / PathTraceFast::Stride;
					}
				}

				const Ref<Image2D>& history = alternate ? fast->Accum : accum;
				if (!wavefront && !ser)
					pass->SetInput("o_PathTraceAccum", history);
				Renderer::RT_BeginGPUPerfMarker(cb, "RTPathTrace");
				if (wavefront)
				{
					const uint32_t pixels = width * height;
					const uint32_t bytes[4] = { pixels * 96u, pixels * 4u, 256u * 4u, pixels * 4u };
					for (int i = 0; i < 4; i++)
					{
						if (wavefrontBuffers[i]->GetSize() < bytes[i])
							wavefrontBuffers[i]->Resize(bytes[i]);
					}
					const uint32_t groupsX = (width + 7u) / 8u, groupsY = (height + 7u) / 8u;
					cb->RT_BeginMarker("PathTraceSorted");
					// clear bins, first bounce + histogram, prefix scan, scatter (finishing dead paths), the rest of the live paths in sorted order
					for (const uint32_t mode : { 1u, 0u, 3u, 4u, 5u })
					{
						PathTracePush modePush = push;
						modePush.Counts.z = groupsX * 8u;
						modePush.Counts.w = mode;
						wavefront->Prepare();
						Renderer::RT_DispatchCompute(*cb, *wavefront, glm::uvec3(groupsX, groupsY, 1u), Buffer(&modePush, sizeof(modePush)));
					}
					cb->RT_EndMarker();
				}
				else
				{
					cb->RT_BeginMarker(ser ? "PathTraceSER" : "PathTrace");
					if ((push.Counts.w & (1u << 20u)) != 0u)
						activeTrace->SetInput("u_ReSTIRDirect", sceneColor);
					else if (restirDirect)
						activeTrace->SetInput("u_ReSTIRDirect", restirDirect);
					else
						activeTrace->SetInput("u_ReSTIRDirect", defaultDirect);
					if (clouds) // the cloud renderer is recreated when the scene loses its last cloud and gains one again
					{
						clouds->Bind(pass);
						pass->SetInput("CloudLayerData", clouds->GetLayerBuffer());
					}
					activeTrace->Prepare();
					if (ser)
						Renderer::RT_DispatchRays(*cb, *serPass, glm::uvec3(width, height, 1u), Buffer(&push, sizeof(push)));
					else
						Renderer::RT_DispatchCompute(*cb, *pass, glm::uvec3((traced.x + 7u) / 8u, (traced.y + 7u) / 8u, 1u), Buffer(&push, sizeof(push)));
					cb->RT_EndMarker();
				}
				Renderer::RT_EndGPUPerfMarker(cb);
				state->ReprojectedHistory.store(alternate, std::memory_order_release);
				state->Frame += advance;

				if (fast)
				{
					Renderer::RT_BeginGPUPerfMarker(cb, "RTPathTraceResolve");
					// Reprojection or a full step changes every pixel. Otherwise only the current
					// phase of each block changed, so the other guides and light values stay valid.
					const bool incremental = !moved && !paused && accumulated != 0u;
					const glm::uvec2 guideSize = incremental ? traced : glm::uvec2(width, height);
					const uint32_t grid = incremental ? push.Counts.w & 0x000fff00u : 0u;
					const glm::uvec4 guides(glass, grid, 0u, 0u);
					fast->Guides->SetInput("u_PTFAccumulated", history);
					fast->Guides->Prepare();
					Renderer::RT_DispatchCompute(*cb, *fast->Guides, glm::uvec3((guideSize.x + 7u) / 8u, (guideSize.y + 7u) / 8u, 1u), Buffer(&guides, sizeof(guides)));
					for (uint32_t i = 0; i < PathTraceFast::Iterations; i++)
					{
						const glm::uvec4 resolve(PathTraceFast::Steps[i], i == 0u, i + 1u == PathTraceFast::Iterations, fasterFilter | grid);
						fast->Resolve[i]->Prepare();
						Renderer::RT_DispatchCompute(*cb, *fast->Resolve[i], glm::uvec3((width + 7u) / 8u, (height + 7u) / 8u, 1u), Buffer(&resolve, sizeof(resolve)));
					}
					Renderer::RT_EndGPUPerfMarker(cb);
				}
			}

			if (state->Frame.load() == 0 || !sceneColor)
				return;
			state->Presented.store(true, std::memory_order_release);

			if (diffPass)
			{
				diffPass->SetInput("u_DiffRasterColor", sceneColor);
				// The diff goes first: scene colour still holds the raster frame here.
				const uint32_t groupsX = (width + 7u) / 8u, groupsY = (height + 7u) / 8u;
				const uint32_t groups = groupsX * groupsY;
				const uint32_t slot = Renderer::RT_GetCurrentFrameIndex();
				const uint64_t frame = Renderer::RT_GetFrameNumber();
				if (state->DiffReadbacks.size() <= slot)
					state->DiffReadbacks.resize(slot + 1);
				auto& readback = state->DiffReadbacks[slot];
				if (readback.Groups > 0 && frame - readback.Frame == Renderer::GetConfig().FramesInFlight)
				{
					// BeginFrame waited for the submission that last used this slot.
					const auto* partials = static_cast<const glm::vec2*>(readback.Buffer.Map(0, readback.Groups * sizeof(glm::vec2)));
					if (partials)
					{
						double sumAbs = 0.0, sumSq = 0.0;
						for (uint32_t i = 0; i < readback.Groups; i++)
						{
							sumAbs += partials[i].x;
							sumSq += partials[i].y;
						}
						readback.Buffer.Unmap();
						const double mse = sumSq / readback.Pixels;
						state->DiffMAE = static_cast<float>(sumAbs / readback.Pixels);
						state->DiffPSNR = mse > 1e-12 ? static_cast<float>(-10.0 * std::log10(mse)) : 99.0f;
						// Logged now and then so a headless run (the golden harness) can assert on it.
						if (++state->DiffReads % 60 == 0)
							LUX_CORE_INFO_TAG("Core", "[PathTracer] diff vs raster: MAE {:.5f}, PSNR {:.2f} dB", state->DiffMAE.load(), state->DiffPSNR.load());
					}
				}
				readback.Groups = 0;

				const uint32_t bytes = groups * static_cast<uint32_t>(sizeof(glm::vec2));
				if (diffPartials->GetSize() < bytes)
					diffPartials->Resize(bytes);
				DiffPush diffPush = {};
				diffPush.SizeGroups = glm::uvec4(width, height, groupsX, 0u);
				diffPush.Params = glm::vec4(diffScale, 1.0f / diffPeak, 0.0f, 0.0f);
				cb->RT_BeginMarker("PathTraceDiff");
				diffPass->Prepare();
				Renderer::RT_DispatchCompute(*cb, *diffPass, glm::uvec3(groupsX, groupsY, 1u), Buffer(&diffPush, sizeof(diffPush)));
				if (readback.Buffer.GetSize() < bytes)
				{
					RHIBufferDesc desc;
					desc.Size = bytes;
					desc.Access = CPUAccess::Read;
					desc.DebugName = "PathTrace Diff Readback";
					readback.Buffer = NRIBuffer::Create(desc);
				}
				if (const NRIBuffer& partials = diffPartials->GetBuffer(); readback.Buffer && partials)
				{
					cb->RT_RequireBufferState(partials.GetTracked(), ResourceState::CopySource);
					if (auto* commands = cb->RT_BeginNRITransfer())
					{
						RHIDevice::API().CmdCopyBuffer(*commands, *readback.Buffer.Get(), 0, *partials.Get(), 0, bytes);
						const nri::GlobalBarrierDesc toHost{
							{ nri::AccessBits::COPY_DESTINATION, nri::StageBits::COPY },
							{ nri::AccessBits::HOST_READ, nri::StageBits::HOST }
						};
						nri::BarrierDesc barrier{};
						barrier.globals = &toHost;
						barrier.globalNum = 1;
						RHIDevice::API().CmdBarrier(*commands, barrier);
						cb->RT_EndNRISegment();
						readback.Groups = groups;
						readback.Pixels = width * height;
						readback.Frame = frame;
					}
				}
				cb->RT_EndMarker();
				Renderer::RT_CopyImage(cb, diffImage, sceneColor);
				return;
			}

			// Replace the raster result in scene colour (post-processing then runs as usual).
			Renderer::RT_CopyImage(cb, image, sceneColor);
		});
	}

}

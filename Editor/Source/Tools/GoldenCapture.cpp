// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "GoldenCapture.h"

#include "Viewport/Viewport.h"
#include "TextureLibrary.h"

#include "Lux/Terrain/Terrain.h"
#include "Lux/Asset/AssetManager/EditorAssetManager.h"
#include "Lux/Core/Application.h"
#include "Lux/Core/JobSystem.h"
#include "Lux/Core/Version.h"
#include "Lux/Renderer/RHI/RHIDevice.h"
#include "Lux/Renderer/RayTracing/PathTraceQuality.h"
#include "Lux/Core/Events/ApplicationEvent.h"
#include "Lux/Editor/EditorCamera.h"
#include "Lux/Editor/SceneHierarchyPanel.h"
#include "Lux/Editor/SelectionManager.h"
#include "Lux/Animation/AnimationGraph.h"
#include "Lux/Animation/Skeleton.h"
#include "Lux/Asset/AssetManager.h"
#include "Lux/Project/Project.h"
#include "Lux/Scene/SceneSerializer.h"
#include "Lux/Renderer/Image.h"
#include "Lux/Renderer/RenderGraph.h"
#include "Lux/Renderer/Renderer.h"

#include <GLFW/glfw3.h>

#include <chrono>
#include "Lux/Scene/Components.h"
#include "Lux/Scene/Entity.h"
#include "Lux/Scene/Scene.h"
#include "Lux/Scene/SceneAudioVerification.h"
#include "Lux/Utilities/FileSystem.h"
#include "Lux/Serialization/Yaml.h"

#include <glm/gtc/quaternion.hpp>
#include <glm/gtx/quaternion.hpp>

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cmath>
#include <format>
#include <fstream>

namespace Lux {

	namespace {

		// Matches tests/rendering/golden_compare.py. Little-endian, 32 bytes, followed by
		// Width * Height * BytesPerPixel texel bytes with no row padding.
		struct GoldenImageHeader
		{
			char Magic[4] = { 'L', 'X', 'I', 'M' };
			uint32_t Version = 1;
			uint32_t Width = 0;
			uint32_t Height = 0;
			uint32_t Channels = 0;
			uint32_t ComponentType = 0;
			uint32_t ImageFormat = 0;
			uint32_t BytesPerPixel = 0;
		};
		static_assert(sizeof(GoldenImageHeader) == 32);

		enum class GoldenComponentType : uint32_t
		{
			UNorm8 = 0,
			Float16 = 1,
			Float32 = 2,
			UInt8 = 3,
			UInt16 = 4,
			UInt32 = 5,
			Raw = 255 // compared byte for byte
		};

		constexpr float k_CameraOrbitDistance = 10.0f;

		// MoveEntities: a closed loop of k_MovePeriod frames that starts and ends at the original pose.
		constexpr uint32_t k_MovePeriod = 16;
		constexpr float k_MoveAmplitude = 0.5f; // metres

		// LUX_GOLDEN_OPTIONS names that map straight onto a SceneRendererOptions flag. Bloom, DOF,
		// Colliders and PCSS are handled separately in GoldenCapture::ApplyOptions.
		struct BoolOption
		{
			std::string_view Name;
			bool SceneRendererOptions::* Member;
		};

		constexpr BoolOption k_BoolOptions[] = {
			{ "Grid", &SceneRendererOptions::ShowGrid },
			{ "GrassTiles", &SceneRendererOptions::ShowGrassTiles },
			{ "SSR", &SceneRendererOptions::EnableSSR },
			{ "GTAO", &SceneRendererOptions::EnableGTAO },
			{ "SMAA", &SceneRendererOptions::EnableSMAA },
			{ "JumpFlood", &SceneRendererOptions::EnableJumpFlood },
			{ "DebugCategories", &SceneRendererOptions::ShowDebugCategories },
			{ "VRS", &SceneRendererOptions::EnableVariableRateShading },
			{ "MeshShaders", &SceneRendererOptions::EnableMeshShaders },
			{ "AsyncCompute", &SceneRendererOptions::EnableAsyncCompute },
			{ "MergedDraws", &SceneRendererOptions::EnableMergedDraws },
			{ "GPUAnimatedCulling", &SceneRendererOptions::EnableGPUAnimatedCulling },
			{ "OcclusionCulling", &SceneRendererOptions::EnableOcclusionCulling },
			{ "SoftShadows", &SceneRendererOptions::SoftShadows },
			{ "GTAOBitmask", &SceneRendererOptions::GTAOVisibilityBitmask },
			{ "MeshLODs", &SceneRendererOptions::EnableMeshLODs },
			{ "LODFade", &SceneRendererOptions::LODCrossFade },
			{ "PathTracer", &SceneRendererOptions::EnablePathTracer },
			{ "PTPaused", &SceneRendererOptions::PathTracerPaused },
			{ "PTRayReconstruction", &SceneRendererOptions::PathTracerReconstruction },
			{ "PTFast", &SceneRendererOptions::PathTracerFast },
			{ "PTFasterFilter", &SceneRendererOptions::PathTracerFasterFilter },
			{ "PTCache", &SceneRendererOptions::PathTracerRadianceCache },
			{ "PathTracerFurnace", &SceneRendererOptions::PathTracerUniformEnvironment },
			{ "PathTracerDiff", &SceneRendererOptions::PathTracerDiffHeatmap },
			{ "Lightmaps", &SceneRendererOptions::EnableLightmaps },
			{ "RealtimeGI", &SceneRendererOptions::EnableRealtimeGI },
			{ "RTGI", &SceneRendererOptions::EnableRTGI },
			{ "RTGIReuse", &SceneRendererOptions::RTGIReuse },
			{ "RTReflections", &SceneRendererOptions::EnableRTReflections },
			{ "RTReflEnv", &SceneRendererOptions::RTReflectionReplaceEnvironment },
			{ "RTReflBudget", &SceneRendererOptions::RTReflectionAdaptiveBudget },
			{ "RTReflDenoise", &SceneRendererOptions::RTReflectionDenoiser },
			{ "RTShadows", &SceneRendererOptions::EnableRTShadows },
			{ "RTTranslucentShadows", &SceneRendererOptions::EnableRTTranslucentShadows },
			{ "RTCaustics", &SceneRendererOptions::EnableRTCaustics },
			{ "RTAreaShadows", &SceneRendererOptions::EnableRTAreaLightShadows },
			{ "RTContact", &SceneRendererOptions::EnableRTContactShadows },
			{ "RTAO", &SceneRendererOptions::EnableRTAmbientOcclusion },
			{ "RTCompact", &SceneRendererOptions::RTCompactBLAS },
			{ "RTRefit", &SceneRendererOptions::RTRefitSkinned },
			{ "RTTLASUpdate", &SceneRendererOptions::RTUpdateTLAS },
			{ "RTGIDenoise", &SceneRendererOptions::RTGIDenoiser },
			{ "RTGINRD", &SceneRendererOptions::RTGINRD },
			{ "RTGIHalfResolution", &SceneRendererOptions::RTGIHalfResolution },
			{ "RTGICascades", &SceneRendererOptions::RTGIRadianceCascades },
			{ "PTPowerLights", &SceneRendererOptions::PathTracerPowerLightSampling },
			{ "PTMIS", &SceneRendererOptions::PathTracerMIS },
			{ "PTLobes", &SceneRendererOptions::PathTracerLobes },
			{ "LMDenoise", &SceneRendererOptions::LightmapDenoise },
			{ "LMUnwrapReport", &SceneRendererOptions::LightmapUnwrapReport },
			{ "PTGlass", &SceneRendererOptions::PathTracerGlass },
			{ "PTSSS", &SceneRendererOptions::PathTracerSubsurface },
			{ "PTReSTIR", &SceneRendererOptions::PathTracerReSTIRDI },
			{ "PTMeshLights", &SceneRendererOptions::PathTracerSampleEmissiveMeshes },
			{ "PTSort", &SceneRendererOptions::PathTracerRaySort },
			{ "PTSER", &SceneRendererOptions::PathTracerShaderExecutionReordering },
			{ "GIProbeAdaptive", &SceneRendererOptions::RealtimeGIAdaptiveProbes },
			{ "GIProbeVisibility", &SceneRendererOptions::RealtimeGIProbeVisibility },
			{ "PTHeat", &SceneRendererOptions::PathTracerSampleHeatmap },
		};

		constexpr std::string_view k_SpecialOptions[] = { "Bloom", "DOF", "RenderScale", "Sharpness", "Colliders", "PCSS", "MoveEntities", "MoveStop", "MoveHalfway", "Quality", "Select", "Attach", "PathTracerSamples", "PathTracerBounces", "PathTracerQuality", "PTReconstructionMode", "PTReconstructionSamples", "BakeLightmaps", "BakeProbes", "DiffPeak", "PTAdaptive", "PTFireflyClamp", "PTStepAtFrame", "PTRawHDR", "RTGIHistory", "RTGIFullResolutionAtFrame", "PrimaryCamera", "CameraSway", "CameraOrbit", "CameraVisit", "CameraWalk", "TextureStreamingBudget", "PosePulse", "PTFog", "PTCloudScatters", "PTCloudPreview", "PTFurnaceL", "PTDebug", "GIProbeSpacing", "RTReflRays", "RCLevels", "RCSpacing", "RCRange", "WindowCycle", "AutoUnwrap", "AutoUnwrapAsset", "TexLibFetch", "TexLibCached", "GTAOOff", "ReloadShader", "FreezeAfter", "Pick", "SculptTerrain", "CloudView", "GenerateWorld", "WindTime", "MSAA" };

		bool IsKnownOption(std::string_view name)
		{
			for (const BoolOption& option : k_BoolOptions)
			{
				if (option.Name == name)
					return true;
			}
			return std::find(std::begin(k_SpecialOptions), std::end(k_SpecialOptions), name) != std::end(k_SpecialOptions);
		}

		struct FormatLayout
		{
			uint32_t Channels;
			GoldenComponentType Type;
		};

		FormatLayout DescribeFormat(ImageFormat format)
		{
			switch (format)
			{
				case ImageFormat::RED8UN:  return { 1, GoldenComponentType::UNorm8 };
				case ImageFormat::RED8UI:  return { 1, GoldenComponentType::UInt8 };
				case ImageFormat::RED16UI: return { 1, GoldenComponentType::UInt16 };
				case ImageFormat::RED32UI: return { 1, GoldenComponentType::UInt32 };
				case ImageFormat::RG32UI:  return { 2, GoldenComponentType::UInt32 };
				case ImageFormat::RED32F:  return { 1, GoldenComponentType::Float32 };
				case ImageFormat::RG8:     return { 2, GoldenComponentType::UNorm8 };
				case ImageFormat::RG16F:   return { 2, GoldenComponentType::Float16 };
				case ImageFormat::RG32F:   return { 2, GoldenComponentType::Float32 };
				case ImageFormat::RGBA:
				case ImageFormat::SRGBA:   return { 4, GoldenComponentType::UNorm8 };
				case ImageFormat::RGBA16F: return { 4, GoldenComponentType::Float16 };
				case ImageFormat::RGBA32F: return { 4, GoldenComponentType::Float32 };
				default:                   return { Utils::GetImageFormatBPP(format), GoldenComponentType::Raw };
			}
		}

		std::string GetEnv(const char* name)
		{
			return FileSystem::HasEnvironmentVariable(name) ? FileSystem::GetEnvironmentVariable(name) : std::string{};
		}

		uint32_t GetEnvUInt(const char* name, uint32_t fallback)
		{
			const std::string value = GetEnv(name);
			uint32_t result = fallback;
			if (!value.empty())
				std::from_chars(value.data(), value.data() + value.size(), result);
			return result;
		}

		bool ParseBool(const std::string& value)
		{
			return value == "1" || value == "true" || value == "on";
		}

	}

	Scope<GoldenCapture> GoldenCapture::CreateFromEnvironment(Hooks hooks)
	{
		if (GetEnv("LUX_GOLDEN_DIR").empty())
			return nullptr;

		return CreateScope<GoldenCapture>(std::move(hooks));
	}

	GoldenCapture::GoldenCapture(Hooks hooks)
		: m_Hooks(std::move(hooks)), m_Result(Ref<CaptureResult>::Create())
	{
		m_OutputDirectory = GetEnv("LUX_GOLDEN_DIR");
		m_ProjectPath = GetEnv("LUX_GOLDEN_PROJECT");
		m_ExportDirectory = GetEnv("LUX_GOLDEN_EXPORT_DIR");
		m_ScenePath = GetEnv("LUX_GOLDEN_SCENE");
		m_Name = GetEnv("LUX_GOLDEN_NAME");
		if (m_Name.empty())
			m_Name = m_ScenePath.stem().string();

		const std::string size = GetEnv("LUX_GOLDEN_SIZE");
		if (const size_t separator = size.find('x'); separator != std::string::npos)
		{
			uint32_t width = 0, height = 0;
			std::from_chars(size.data(), size.data() + separator, width);
			std::from_chars(size.data() + separator + 1, size.data() + size.size(), height);
			if (width > 0 && height > 0)
				m_Size = { width, height };
		}

		m_MinFrames = GetEnvUInt("LUX_GOLDEN_FRAME", m_MinFrames);
		m_PanelCycles = GetEnvUInt("LUX_GOLDEN_PANEL_CYCLES", 0);
		m_VaryPanelSizes = ParseBool(GetEnv("LUX_GOLDEN_VARY_PANEL_SIZES"));
		m_IdleFramesRequired = GetEnvUInt("LUX_GOLDEN_IDLE_FRAMES", m_IdleFramesRequired);
		m_TimeoutFrames = GetEnvUInt("LUX_GOLDEN_TIMEOUT", m_TimeoutFrames);
		m_PerfFrames = GetEnvUInt("LUX_GOLDEN_PERF_FRAMES", m_PerfFrames);
		m_PerfWarmupFrames = GetEnvUInt("LUX_GOLDEN_PERF_WARMUP", m_PerfWarmupFrames);
		m_RunSelfTest = ParseBool(GetEnv("LUX_GOLDEN_SELFTEST"));
		// "plain" enters Play without the sample project's audio checks, to capture any game.
		m_PlainPlay = m_AudioVerified = GetEnv("LUX_GOLDEN_PLAY") == "plain";
		m_Play = m_AudioVerified || ParseBool(GetEnv("LUX_GOLDEN_PLAY"));
		m_ExitWhenDone = GetEnv("LUX_GOLDEN_EXIT") != "0";
		ParseOptions(GetEnv("LUX_GOLDEN_OPTIONS"));
		// Source meshes must see the option before the capture project opens.
		if (const auto it = m_Options.find("AutoUnwrap"); it != m_Options.end())
			MeshSource::SetAutoUnwrapLightmapUVs(ParseBool(it->second));
		if (const auto it = m_Options.find("BakeLightmaps"); it != m_Options.end())
		{
			uint32_t samples = 64;
			std::from_chars(it->second.data(), it->second.data() + it->second.size(), samples);
			m_LightmapBakeSamples = std::max(samples, 1u);
		}
		if (const auto it = m_Options.find("MoveEntities"); it != m_Options.end())
			std::from_chars(it->second.data(), it->second.data() + it->second.size(), m_MoveEntityCount);
		if (const auto it = m_Options.find("SculptTerrain"); it != m_Options.end())
			std::from_chars(it->second.data(), it->second.data() + it->second.size(), m_SculptRadius);
		if (const auto it = m_Options.find("FreezeAfter"); it != m_Options.end())
			std::from_chars(it->second.data(), it->second.data() + it->second.size(), m_FreezeAfter);
		if (const auto it = m_Options.find("MoveStop"); it != m_Options.end())
			std::from_chars(it->second.data(), it->second.data() + it->second.size(), m_MoveStopFrames);

		FileSystem::CreateDirectory(m_OutputDirectory);

		// Uncapped presentation so the perf numbers measure the frame, not the display. Applied by
		// the window at its next safe point; the user's saved preferences are not touched.
		Application::Get().GetWindow().SetVSync(false);
		Application::Get().GetWindow().SetPreferImmediatePresentMode(true);
		Application::Get().SetTargetFrameRate(0);
		// Captures count frames from launch, so the path tracer's pipelines compile inline, not on a worker.
		// LUX_GOLDEN_ASYNC_WARMUP=1 keeps the editor's background compile, to test it.
		RHIDevice::SetSynchronousPipelineWarmup(GetEnv("LUX_GOLDEN_ASYNC_WARMUP") != "1");

		LUX_CORE_INFO_TAG("Editor", "[GoldenCapture] scene '{}', {}x{}, output '{}'", m_ScenePath.string(), m_Size.x, m_Size.y, m_OutputDirectory.string());
	}

	void GoldenCapture::ParseOptions(const std::string& options)
	{
		size_t begin = 0;
		while (begin < options.size())
		{
			size_t end = options.find(',', begin);
			if (end == std::string::npos)
				end = options.size();

			const std::string entry = options.substr(begin, end - begin);
			const size_t equals = entry.find('=');
			const std::string name = entry.substr(0, equals);
			if (equals == std::string::npos)
			{
				if (!entry.empty())
					LUX_CORE_ERROR_TAG("Editor", "[GoldenCapture] option '{}' has no value", entry);
			}
			else if (!IsKnownOption(name))
			{
				LUX_CORE_ERROR_TAG("Editor", "[GoldenCapture] unknown option '{}'", name);
			}
			else
			{
				m_Options[name] = entry.substr(equals + 1);
			}

			begin = end + 1;
		}
	}

	void GoldenCapture::ApplyOptions(SceneRenderer& renderer) const
	{
		SceneRendererOptions& options = renderer.GetOptions();
		options.PathTracerFast = false; // captures count whole samples; PTFast=1 turns it on
		options.Clouds.PathTracePreview = false; // captures are reference images; PTCloudPreview=<limit> turns it on
		if (const auto it = m_Options.find("PTCloudPreview"); it != m_Options.end())
		{
			options.Clouds.PathTracePreview = true;
			std::from_chars(it->second.data(), it->second.data() + it->second.size(), options.Clouds.PathTracePreviewScatters);
		}

		// A tier first, so PathTracerSamples= / PathTracerBounces= / PTFireflyClamp= still override one of its values.
		if (const auto it = m_Options.find("PathTracerQuality"); it != m_Options.end())
		{
			const uint32_t tier = PathTraceQuality::FromName(it->second);
			options.PathTracerQuality = tier;
			if (tier < PathTraceQuality::k_PresetCount)
			{
				options.PathTracerMaxBounces = PathTraceQuality::k_Presets[tier].MaxBounces;
				options.PathTracerTargetSamples = PathTraceQuality::k_Presets[tier].TargetSamples;
				options.PathTracerFireflyClamp = PathTraceQuality::k_Presets[tier].FireflyClamp;
			}
		}
		if (const auto it = m_Options.find("RTReflRays"); it != m_Options.end())
			std::from_chars(it->second.data(), it->second.data() + it->second.size(), options.RTReflectionRays);
		if (const auto it = m_Options.find("MSAA"); it != m_Options.end())
			std::from_chars(it->second.data(), it->second.data() + it->second.size(), options.MSAASamples);
		if (const auto it = m_Options.find("RCLevels"); it != m_Options.end())
			std::from_chars(it->second.data(), it->second.data() + it->second.size(), options.RTGIRadianceCascadeLevels);
		if (const auto it = m_Options.find("RCSpacing"); it != m_Options.end())
			std::from_chars(it->second.data(), it->second.data() + it->second.size(), options.RTGIRadianceCascadeSpacing);
		if (const auto it = m_Options.find("RCRange"); it != m_Options.end())
			std::from_chars(it->second.data(), it->second.data() + it->second.size(), options.RTGIRadianceCascadeRange);
		if (const auto it = m_Options.find("GIProbeSpacing"); it != m_Options.end())
			std::from_chars(it->second.data(), it->second.data() + it->second.size(), options.RealtimeGIProbeSpacing);
		if (const auto it = m_Options.find("PTDebug"); it != m_Options.end())
			std::from_chars(it->second.data(), it->second.data() + it->second.size(), options.PathTracerDebugView);
		if (const auto it = m_Options.find("PTFurnaceL"); it != m_Options.end())
			std::from_chars(it->second.data(), it->second.data() + it->second.size(), options.PathTracerFurnaceRadiance);

		if (const auto it = m_Options.find("PTCloudScatters"); it != m_Options.end())
			std::from_chars(it->second.data(), it->second.data() + it->second.size(), options.Clouds.PathTraceMaxScatters);

		// PTFog=<density>:<radius>:<anisotropy>:<albedo>[:<centre x>:<y>:<z>]: the path tracer's global fog (radius 0 = unbounded).
		if (const auto it = m_Options.find("PTFog"); it != m_Options.end())
		{
			float density = 0.0f, radius = 0.0f, anisotropy = 0.0f, albedo = 1.0f, cx = 0.0f, cy = 0.0f, cz = 0.0f;
			std::sscanf(it->second.c_str(), "%f:%f:%f:%f:%f:%f:%f", &density, &radius, &anisotropy, &albedo, &cx, &cy, &cz);
			options.PathTracerFogDensity = density;
			options.PathTracerFogRadius = radius;
			options.PathTracerFogAnisotropy = anisotropy;
			options.PathTracerFogAlbedo = glm::vec3(albedo);
			options.PathTracerFogCenter = glm::vec3(cx, cy, cz);
		}

		// Quality=0..4 (Low..Cinematic) puts every category at one tier through the call the quality
		// menu makes. First, so the fixed settings and the other options still win over it.
		if (const auto it = m_Options.find("Quality"); it != m_Options.end())
		{
			uint32_t tier = 0;
			std::from_chars(it->second.data(), it->second.data() + it->second.size(), tier);
			renderer.ApplyQualityPreset(static_cast<QualityPreset>(tier));
		}

		// Fixed regardless of user settings: no editor grid, no colliders, native resolution
		// (dynamic resolution follows GPU time and would make every run different).
		options.ShowGrid = false;
		options.ShowPhysicsColliders = false;
		options.ShowSelectedInWireframe = false;
		options.ShowDebugCategories = false;
		options.ResolutionScaleMode = SceneRendererOptions::RenderResolutionScaleMode::Native;
		// RenderScale=0.5 checks the upscaler (the captured image stays at the viewport size), 2 supersampling.
		if (const auto it = m_Options.find("WindTime"); it != m_Options.end())
			std::from_chars(it->second.data(), it->second.data() + it->second.size(), options.WindTime);

		if (const auto it = m_Options.find("RenderScale"); it != m_Options.end())
		{
			options.ResolutionScaleMode = SceneRendererOptions::RenderResolutionScaleMode::Custom;
			std::from_chars(it->second.data(), it->second.data() + it->second.size(), options.CustomRenderScale);
		}
		if (const auto it = m_Options.find("Sharpness"); it != m_Options.end())
			std::from_chars(it->second.data(), it->second.data() + it->second.size(), options.UpscaleSharpness);
		renderer.RefreshRenderResolutionScale();

		for (const auto& [name, value] : m_Options)
		{
			const bool enabled = ParseBool(value);
			for (const BoolOption& option : k_BoolOptions)
			{
				if (option.Name == name)
					options.*option.Member = enabled;
			}

			if (name == "DiffPeak")
			{
				std::from_chars(value.data(), value.data() + value.size(), options.PathTracerDiffPeak);
			}
			else if (name == "RTGIHistory")
				std::from_chars(value.data(), value.data() + value.size(), options.RTGIHistoryLength);
			else if (name == "TextureStreamingBudget")
				std::from_chars(value.data(), value.data() + value.size(), options.TextureStreamingBudgetMiB);
			else if (name == "PTAdaptive")
				std::from_chars(value.data(), value.data() + value.size(), options.PathTracerAdaptiveThreshold);
			else if (name == "PTFireflyClamp")
				std::from_chars(value.data(), value.data() + value.size(), options.PathTracerFireflyClamp);
			else if (name == "PTReconstructionMode")
				std::from_chars(value.data(), value.data() + value.size(), options.PathTracerReconstructionMode);
			else if (name == "PTReconstructionSamples")
				std::from_chars(value.data(), value.data() + value.size(), options.PathTracerReconstructionSamples);
			else if (name == "PathTracerSamples")
			{
				std::from_chars(value.data(), value.data() + value.size(), options.PathTracerTargetSamples);
			}
			else if (name == "PathTracerBounces")
			{
				std::from_chars(value.data(), value.data() + value.size(), options.PathTracerMaxBounces);
			}
			else if (name == "CloudView") // Lux::CloudDebugView
			{
				uint32_t view = 0;
				std::from_chars(value.data(), value.data() + value.size(), view);
				options.Clouds.DebugView = static_cast<CloudDebugView>(view);
			}
			else if (name == "Bloom")
			{
				renderer.GetBloomSettings().Enabled = enabled;
			}
			else if (name == "DOF")
			{
				renderer.GetDOFSettings().Enabled = enabled;
			}
			else if (name == "Colliders")
			{
				options.ShowPhysicsColliders = enabled;
				options.PhysicsColliderMode = SceneRendererOptions::PhysicsColliderView::All;
			}
			else if (name == "PCSS")
			{
				// PCSS for every soft shadow (spot and point lights included), instead of Hybrid's
				// near directional cascades only.
				options.ShadowFilter = enabled ? SceneRendererOptions::ShadowFilterMode::PCSS : SceneRendererOptions::ShadowFilterMode::Hybrid;
			}
		}
	}

	void GoldenCapture::BeginFrame()
	{
		switch (m_Stage)
		{
			case Stage::OpenProject:
			{
				if (!m_ProjectPath.empty())
				{
					const Ref<Project> active = Project::GetActive();
					std::error_code error;
					if (!active || !std::filesystem::equivalent(active->GetProjectFilePath(), m_ProjectPath, error))
						m_Hooks.OpenProject(m_ProjectPath);
				}
				m_Stage = Stage::OpenScene;
				break;
			}
			case Stage::OpenScene:
			{
				if (!Project::GetActive())
				{
					Finish(false, "no project is open (set LUX_GOLDEN_PROJECT)");
					break;
				}
				if (m_ScenePath.empty())
				{
					Finish(false, "LUX_GOLDEN_SCENE is not set");
					break;
				}

				if (const auto option = m_Options.find("AutoUnwrapAsset"); option != m_Options.end())
				{
					auto manager = Project::GetEditorAssetManager();
					const AssetHandle handle = manager->GetOrImportAsset(option->second);
					if (handle && manager->GetMetadata(handle).Status == AssetStatus::Loading)
						break;
					if (!manager->SetGenerateLightmapUVs(handle, true))
					{
						Finish(false, std::format("could not enable lightmap UV generation for '{}'", option->second));
						break;
					}
				}
				const std::filesystem::path absoluteScene = Project::GetActiveAssetDirectory() / m_ScenePath;
				if (!m_Hooks.OpenScene(absoluteScene))
				{
					Finish(false, std::format("could not open scene '{}'", absoluteScene.string()));
					break;
				}
				if (const auto it = m_Options.find("GenerateWorld"); it != m_Options.end())
				{
					uint32_t seed = 0;
					std::from_chars(it->second.data(), it->second.data() + it->second.size(), seed);
					if (!m_Hooks.GenerateWorld || !m_Hooks.GenerateWorld(seed))
					{
						Finish(false, "GenerateWorld needs a 'Ground' terrain entity and a primary camera");
						break;
					}
				}
				if (m_Play)
				{
					if (!m_Hooks.StartPlay || !m_Hooks.StopPlay)
					{
						Finish(false, "Play verification hooks are not installed");
						break;
					}
					if (!m_Hooks.StartPlay())
					{
						Finish(false, "The editor could not enter Play for audio verification");
						break;
					}
					m_PlayStarted = true;
				}
				m_Stage = Stage::WarmUp;
				break;
			}
			case Stage::ExportRuntime:
			{
				std::filesystem::path root, executable;
				std::string error;
				if (!m_Hooks.PollRuntimeExport(root, executable, error))
					break;
				if (!error.empty())
				{
					Finish(false, error);
					break;
				}
				Yaml::Writer out;
				out << Yaml::BeginMap << Yaml::Key << "Root" << Yaml::Value << root.string()
					<< Yaml::Key << "Executable" << Yaml::Value << executable.string() << Yaml::EndMap;
				std::ofstream file(m_OutputDirectory / (m_Name + ".export.yaml"), std::ios::trunc);
				file << out.c_str();
				file.flush();
				Finish(file.good(), "Runtime export metadata write");
				break;
			}
			default:
				break;
		}
	}

	void GoldenCapture::OnIdleTick()
	{
		if (m_WindowRestoreAt != std::chrono::steady_clock::time_point{} && std::chrono::steady_clock::now() >= m_WindowRestoreAt)
		{
			m_WindowRestoreAt = {};
			glfwRestoreWindow(Application::Get().GetWindow().GetNativeWindow());
			LUX_CORE_INFO_TAG("Editor", "[GoldenCapture] window restored");
		}
	}

	// Exercise the real ImGui panel and its render targets instead of pinning a synthetic
	// render size. Each cycle shrinks and expands the panel, with time for GPU retirement.
	static constexpr uint32_t k_DragFrames = 20;
	static constexpr uint32_t k_LegFrames = 60;

	void GoldenCapture::PrepareScenePanel() const
	{
		if (!m_PanelCycles || m_Stage != Stage::WarmUp)
			return;

		const uint32_t leg = m_PanelFrame / k_LegFrames;
		const uint32_t step = m_PanelFrame % k_LegFrames;
		const float progress = (float)std::min(step, k_DragFrames) / (float)k_DragFrames;
		// Sweep different small extents to catch caches keyed by size. Always return
		// to the same large extent so the settled memory samples remain comparable.
		const float amplitude = m_VaryPanelSizes ? 0.5f + (float)((leg / 2) % 101) / 100.0f : 1.0f;
		const float shrink = amplitude * (leg % 2 == 0 ? progress : 1.0f - progress);
		const ImGuiViewport* main = ImGui::GetMainViewport();
		ImGui::SetNextWindowViewport(main->ID);
		ImGui::SetNextWindowDockID(0);
		ImGui::SetNextWindowPos({ main->Pos.x + 10.0f, main->Pos.y + 40.0f });
		ImGui::SetNextWindowSize({ m_Size.x * (1.0f - 0.30f * shrink), m_Size.y * (1.0f - 0.25f * shrink) + ImGui::GetFrameHeight() });
	}

	void GoldenCapture::ConfigureViewport(Viewport& viewport)
	{
		if (m_PanelCycles && m_Stage == Stage::WarmUp)
		{
			const glm::uvec2 output = viewport.GetOutputSize();
			const uint32_t step = m_PanelFrame % k_LegFrames;
			if (m_PanelFrame && ((step == k_DragFrames) != (output != m_PreviousOutput)))
			{
				Finish(false, std::format("unexpected panel resize at frame {} ({}x{} -> {}x{})",
					m_PanelFrame, m_PreviousOutput.x, m_PreviousOutput.y, output.x, output.y));
				return;
			}
			m_PreviousOutput = output;
			return;
		}
		viewport.SetSize({ (float)m_Size.x, (float)m_Size.y });
	}

	void GoldenCapture::ConfigureFrame(Scene& scene, EditorCamera& camera, SceneRenderer& renderer)
	{
		if (m_Stage == Stage::OpenProject || m_Stage == Stage::OpenScene || m_Stage == Stage::ExportRuntime || m_Stage == Stage::Done)
			return;

		if (m_SceneFrames == 0)
		{
			if (UsesPrimaryCamera())
			{
				if (!scene.GetPrimaryCameraEntity())
				{
					Finish(false, "PrimaryCamera=1 requires a primary camera in the scene");
					return;
				}
			}
			else
				ComputeCameraPose(scene);
			if (scene.GetPostProcessSettings().ExposureControl == ExposureMode::Automatic)
				LUX_CORE_WARN_TAG("Editor", "[GoldenCapture] the scene uses automatic exposure; its adaptation follows frame time, so captures may differ between runs");
		}

		if (const auto it = m_Options.find("BakeProbes"); it != m_Options.end())
		{
			if (m_SceneFrames == 10)
			{
				m_Hooks.BakeProbes();
				m_SaveAfterProbeBake = it->second == "save";
			}
			else if (m_SceneFrames > 10 && m_SaveAfterProbeBake && !m_Hooks.IsBakingProbes())
			{
				m_Hooks.SaveScene();
				m_SaveAfterProbeBake = false;
			}
		}

		// Re-applied every frame: nothing the user does with the mouse may move the capture.
		camera.SetActive(false);
		// CameraSway=<amplitude radians>:<first frame>:<last frame>: sways the yaw through one full 40-frame sine period per 40 frames, so a
		// stop frame that is a multiple of 40 after the start leaves the camera exactly at its authored pose (temporal-filter checks).
		float swayYaw = 0.0f;
		if (const auto it = m_Options.find("CameraSway"); it != m_Options.end())
		{
			float amplitude = 0.0f;
			unsigned first = 0, last = 0;
			if (std::sscanf(it->second.c_str(), "%f:%u:%u", &amplitude, &first, &last) == 3 && m_SceneFrames >= first && m_SceneFrames <= last)
				swayYaw = amplitude * std::sin(static_cast<float>(m_SceneFrames - first) * 6.2831853f / 40.0f);
		}
		// CameraOrbit=<amplitude radians>:<last frame>: the yaw keeps moving, also while performance is measured (CameraSway holds still there),
		// over a 400-frame sine period, and stays where it is after the last frame.
		if (const auto it = m_Options.find("CameraOrbit"); it != m_Options.end())
		{
			float amplitude = 0.0f;
			unsigned last = 0;
			if (std::sscanf(it->second.c_str(), "%f:%u", &amplitude, &last) == 2)
				swayYaw = amplitude * std::sin(static_cast<float>(std::min(m_SceneFrames + m_PerfWarmupDone + m_PerfFramesSeen, last)) * 6.2831853f / 400.0f);
		}
		glm::vec3 focus = m_CameraPose.FocalPoint;
		if (const auto it = m_Options.find("CameraVisit"); it != m_Options.end())
		{
			float translation = 0.0f;
			unsigned first = 0, last = 0;
			if (std::sscanf(it->second.c_str(), "%f:%u:%u", &translation, &first, &last) == 3 && m_SceneFrames >= first && m_SceneFrames < last)
				focus.x += translation;
		}
		// CameraWalk=<metres per frame>: walks 40 frames along +x and 40 back, without end. Unlike CameraSway it
		// goes on while frames are timed, so it measures what a moving camera costs.
		if (const auto it = m_Options.find("CameraWalk"); it != m_Options.end())
		{
			float step = 0.0f;
			if (std::sscanf(it->second.c_str(), "%f", &step) == 1)
			{
				const uint32_t phase = m_WalkFrames++ % 80u;
				focus.x += step * static_cast<float>(phase <= 40u ? phase : 80u - phase);
			}
		}
		camera.SetOrbitState(focus, m_CameraPose.Distance, m_CameraPose.Pitch, m_CameraPose.Yaw + swayYaw);
		ApplyOptions(renderer);
		if (const auto it = m_Options.find("PTStepAtFrame"); m_Stage == Stage::WarmUp && it != m_Options.end())
		{
			uint32_t frame = 0;
			const auto end = it->second.data() + it->second.size();
			const auto parsed = std::from_chars(it->second.data(), end, frame);
			if (parsed.ec == std::errc{} && parsed.ptr == end && m_SceneFrames == frame)
				renderer.GetOptions().PathTracerStepCounter++;
		}
		// WindowCycle=<first frame>: shrinks the window, minimizes it, restores it and returns it to its first size, 30 frames apart, so the
		// swapchain is recreated and re-acquired under validation (swapchain acquire, layout and resize checks).
		if (const auto it = m_Options.find("WindowCycle"); it != m_Options.end())
		{
			uint32_t first = 0;
			const auto end = it->second.data() + it->second.size();
			const auto parsed = std::from_chars(it->second.data(), end, first);
			Window& window = Application::Get().GetWindow();
			static uint32_t s_OriginalWidth = 0, s_OriginalHeight = 0;
			if (parsed.ec == std::errc{} && parsed.ptr == end && m_SceneFrames >= first)
			{
				const uint32_t step = m_SceneFrames - first;
				if (step == 0)
				{
					s_OriginalWidth = window.GetWidth();
					s_OriginalHeight = window.GetHeight();
					window.SetSize(std::max(320u, s_OriginalWidth / 2), std::max(240u, s_OriginalHeight / 2));
				}
				else if (step == 30)
				{
					// A minimized window runs no layer updates, so the restore is timed on the wall clock from OnIdleTick.
					m_WindowRestoreAt = std::chrono::steady_clock::now() + std::chrono::seconds(2);
					glfwIconifyWindow(window.GetNativeWindow());
				}
				else if (step == 90 && s_OriginalWidth > 0)
					window.SetSize(s_OriginalWidth, s_OriginalHeight);
				if (step == 0 || step == 30 || step == 90)
					LUX_CORE_INFO_TAG("Editor", "[GoldenCapture] window cycle step {} at frame {}", step / 30u, m_SceneFrames);
			}
		}
		// GTAOOff=<first>:<last>: GTAO is off for frames [first, last) and on again after, which switches the __HZ_AO_METHOD shader macro
		// while the renderer runs (the background shader recompile check). A frame of 100 ms or more is logged from frame 4 on.
		if (const auto it = m_Options.find("GTAOOff"); it != m_Options.end())
		{
			unsigned first = 0, last = 0;
			if (std::sscanf(it->second.c_str(), "%u:%u", &first, &last) == 2)
			{
				renderer.GetOptions().EnableGTAO = !(m_SceneFrames >= first && m_SceneFrames < last);
				renderer.UpdateGTAOData(); // sets the macros; a changed one marks its shaders dirty
			}
		}
		// From frame 4 (the first frames load the project and the scene), or from frame 0 when the threshold is set.
		static const bool s_HitchSet = std::getenv("LUX_GOLDEN_HITCH_MS") != nullptr;
		if (m_SceneFrames >= 4 || s_HitchSet)
		{
			const double frameMs = Application::Get().GetFrametime().GetMilliseconds();
			static const double s_HitchMs = static_cast<double>(GetEnvUInt("LUX_GOLDEN_HITCH_MS", 100));
			if (frameMs >= s_HitchMs)
			{
				const SceneRenderer::Statistics& stats = renderer.GetStatistics();
				const Application::PerformanceTimers& timers = Application::Get().GetPerformanceTimers();
				LUX_CORE_INFO_TAG("Editor", "[GoldenCapture] frame {} took {:.0f} ms (main work {:.0f}, main wait {:.0f}, render work {:.0f}; gpu {:.1f}, renderer cpu {:.1f})", m_SceneFrames, frameMs, timers.MainThreadWorkTime, timers.MainThreadWaitTime, timers.RenderThreadWorkTime, stats.TotalGPUTime, stats.TotalCPUTime);
				// The passes that cost the most, so a spike names the pass.
				std::vector<const SceneRenderer::PassProfile*> passes;
				for (const SceneRenderer::PassProfile& profile : stats.PassProfiles)
					if (profile.Name && (profile.Active || profile.GPUActive))
						passes.push_back(&profile);
				std::ranges::sort(passes, [](const auto* a, const auto* b) { return std::max(a->GPUTime, a->CPUTime) > std::max(b->GPUTime, b->CPUTime); });
				for (size_t i = 0; i < passes.size() && i < 3; i++)
					LUX_CORE_INFO_TAG("Editor", "[GoldenCapture]   pass {}: gpu {:.1f} ms, cpu {:.1f} ms", passes[i]->Name, passes[i]->GPUTime, passes[i]->CPUTime);
			}
		}
		// ReloadShader=<name>:<frame>[:<frame>...]: forces a recompile of the library shader <name> at those frames, as an edit on disk would
		// (the background recompile, and the pipelines the reload rebuilds).
		if (const auto it = m_Options.find("ReloadShader"); it != m_Options.end())
		{
			const std::string& spec = it->second;
			const size_t colon = spec.find(':');
			if (colon != std::string::npos)
			{
				const std::string name = spec.substr(0, colon);
				size_t begin = colon + 1;
				while (begin < spec.size())
				{
					const size_t end = std::min(spec.find(':', begin), spec.size());
					uint32_t frame = 0;
					const auto parsed = std::from_chars(spec.data() + begin, spec.data() + end, frame);
					if (parsed.ec == std::errc{} && frame == m_SceneFrames)
					{
						const Ref<ShaderLibrary> library = Renderer::GetShaderLibrary();
						if (library->GetShaders().contains(name))
							library->Get(name).As<Shader>()->Reload(true);
						else
							LUX_CORE_ERROR_TAG("Editor", "[GoldenCapture] ReloadShader: no shader named '{}'", name);
					}
					begin = end + 1;
				}
			}
		}
		if (const auto it = m_Options.find("RTGIFullResolutionAtFrame"); it != m_Options.end())
		{
			uint32_t frame = 0;
			const auto end = it->second.data() + it->second.size();
			const auto parsed = std::from_chars(it->second.data(), end, frame);
			if (parsed.ec == std::errc{} && parsed.ptr == end && m_SceneFrames >= frame)
				renderer.GetOptions().RTGIHalfResolution = false;
		}

		if (m_LightmapBakeSamples > 0 && !m_LightmapBakeStarted && m_IdleFrames >= m_IdleFramesRequired && renderer.IsReady())
		{
			m_LightmapBakeStarted = renderer.StartLightmapBake(m_LightmapBakeSamples);
			if (!m_LightmapBakeStarted)
			{
				Finish(false, "could not start the requested lightmap bake");
				return;
			}
		}

		// TexLibFetch and TexLibCached exercise material creation and reuse of the saved .lmats.
		const bool textureCacheOnly = m_Options.contains("TexLibCached");
		const auto textureTest = m_Options.find(textureCacheOnly ? "TexLibCached" : "TexLibFetch");
		if (textureTest != m_Options.end() && !m_TextureFixture)
		{
			const size_t separator = textureTest->second.find(':');
			auto fixture = Ref<TextureFixture>::Create();
			fixture->IDs = { textureTest->second.substr(0, separator), separator == std::string::npos ? "" : textureTest->second.substr(separator + 1) };
			if (!TextureLibrary::ValidId(fixture->IDs[0]) || !TextureLibrary::ValidId(fixture->IDs[1]) || !JobSystem::IsMultithreaded())
			{
				Finish(false, "texture fixture requires two asset IDs and the multithreaded editor");
				return;
			}
			m_TextureFixture = fixture;
			if (textureCacheOnly)
				fixture->Done.store(true, std::memory_order_release);
			else
			{
				JobSystem::Submit([fixture, assets = Project::GetActiveAssetDirectory()]() mutable {
					for (size_t i = 0; i < fixture->IDs.size(); ++i)
					{
						std::vector<TextureLibrary::Entry> entries;
						const bool listed = i ? TextureLibrary::ListAmbientCG(fixture->IDs[i], entries, fixture->Error)
							: TextureLibrary::ListPolyHaven(entries, fixture->Error);
						const auto entry = std::find_if(entries.begin(), entries.end(), [fixture, i](const auto& e) { return e.Id == fixture->IDs[i]; });
						std::vector<uint8_t> preview;
						int width = 0, height = 0, channels = 0;
						if (!listed || entry == entries.end() || !TextureLibrary::HttpGet(entry->Thumbnail, preview, fixture->Error) ||
							!stbi_info_from_memory(preview.data(), static_cast<int>(preview.size()), &width, &height, &channels))
						{
							fixture->Error = std::format("index or thumbnail unavailable for {} ({})", fixture->IDs[i], fixture->Error);
							break;
						}
						LUX_CORE_INFO_TAG("Editor", "[TextureLibrary] {} index: {} entries, decoded {}x{} preview", entry->Source, entries.size(), width, height);
						TextureLibrary::MaterialRequest request;
						std::copy(entry->Id.begin(), entry->Id.end(), request.Id.begin());
						request.Resolution = i ? 1 : 2;
						request.AmbientCG = i != 0;
						fixture->Error.clear();
						if (!TextureLibrary::FetchPack(assets, request, fixture->Error))
							break;
					}
					fixture->Done.store(true, std::memory_order_release);
				});
			}
		}
		if (m_TextureFixture && !m_TextureFixtureApplied && m_TextureFixture->Done.load(std::memory_order_acquire))
		{
			if (!m_TextureFixture->Error.empty())
			{
				Finish(false, m_TextureFixture->Error);
				return;
			}
			for (size_t i = 0; i < m_TextureFixture->IDs.size(); ++i)
			{
				const std::string& id = m_TextureFixture->IDs[i];
				TextureLibrary::MaterialRequest request;
				std::copy(id.begin(), id.end(), request.Id.begin());
				request.Resolution = i ? 1 : 2;
				request.AmbientCG = i != 0;
				Entity target = scene.TryGetEntityWithTag(i ? "Back Wall" : "Floor");
				const AssetHandle material = TextureLibrary::ImportPack(request);
				if (!target || !target.HasComponent<StaticMeshComponent>() || !material ||
					!SceneHierarchyPanel::ApplyMaterial(target.GetComponent<StaticMeshComponent>(), material, i ? std::optional<uint32_t>(0) : std::nullopt))
				{
					Finish(false, std::format("could not import or assign texture fixture {}", id));
					return;
				}
				LUX_CORE_INFO_TAG("Editor", "[TextureLibrary] {} {} {}K", textureCacheOnly ? "reopened" : "imported", id, request.Resolution);
			}
			m_TextureFixtureApplied = true;
			m_IdleFrames = 0;
		}

		// PosePulse=<degrees>: every skeleton with a DebugBone bends it by degrees * sin(frame / 10) each frame, so skinned meshes change
		// pose every frame (the BLAS refit check).
		if (const auto it = m_Options.find("PosePulse"); it != m_Options.end())
		{
			float degrees = 0.0f;
			std::from_chars(it->second.data(), it->second.data() + it->second.size(), degrees);
			for (const entt::entity handle : scene.GetAllEntitiesWith<SkeletonComponent>())
			{
				auto& skeletonComponent = Entity{ handle, &scene }.GetComponent<SkeletonComponent>();
				if (!skeletonComponent.DebugBone.empty())
					skeletonComponent.DebugBendDegrees = degrees * std::sin(static_cast<float>(m_SceneFrames) * 0.1f);
			}
		}

		// (PTFog is applied in ApplyOptions.)
		// Select=<entity name>: selects that entity once, so its outline and selection draws are captured.
		if (const auto it = m_Options.find("Select"); it != m_Options.end() && !m_Selected)
		{
			if (Entity entity = scene.FindEntityByName(it->second))
			{
				SelectionManager::DeselectAll();
				SelectionManager::Select(SelectionContext::Scene, entity.GetUUID());
				m_Selected = true;
			}
		}

		// Attach=<entity name>:<bone name>: attaches that entity to a bone of the first skinned mesh, as a script's
		// AttachToBone would, and applies it every frame (no Play needed), so the follow-the-bone path is captured.
		if (const auto it = m_Options.find("Attach"); it != m_Options.end() && m_AttachedScene != &scene)
		{
			const size_t colon = it->second.find(':');
			Entity child = colon == std::string::npos ? Entity{} : scene.FindEntityByName(it->second.substr(0, colon));
			for (const entt::entity handle : scene.GetAllEntitiesWith<SkeletonComponent>())
			{
				auto& skeletonComponent = Entity{ handle, &scene }.GetComponent<SkeletonComponent>();
				Ref<Skeleton> skeleton = AssetManager::GetAsset<Skeleton>(skeletonComponent.SkeletonAsset);
				const uint32_t bone = skeleton && colon != std::string::npos ? skeleton->GetBoneIndex(it->second.substr(colon + 1)) : Skeleton::NullIndex;
				if (child && bone != Skeleton::NullIndex && !skeletonComponent.State.ModelPose.empty()) // after the first pose: starting the animator clears its state
				{
					skeletonComponent.State.Attachments.push_back({ static_cast<uint64_t>(child.GetUUID()), bone });
					m_AttachedScene = &scene;
				}
				break;
			}
		}

		if (m_AttachedScene == &scene)
			scene.ApplyBoneAttachments();

		if (m_MoveEntityCount > 0)
			MoveEntities(scene);
		// SculptTerrain=R: a brush of R metres works on every terrain every frame, as a drag in the editor does.
		if (m_SculptRadius > 0)
		{
			TerrainBrush brush;
			brush.Radius = (float)m_SculptRadius;
			brush.Strength = 1.0f;
			brush.Layer = 1;
			const uint32_t phase = (m_SculptFrame++ / 30) % 3;
			brush.Mode = phase == 0 ? TerrainBrushMode::Raise : phase == 1 ? TerrainBrushMode::Paint : TerrainBrushMode::Lower;
			for (auto entity : scene.GetAllEntitiesWith<TerrainComponent>())
			{
				const AssetHandle handle = scene.GetAllEntitiesWith<TerrainComponent>().get<TerrainComponent>(entity).Terrain;
				if (Ref<Terrain> terrain = AssetManager::GetAsset<Terrain>(handle))
				{
					terrain->SetSculpting(true);
					terrain->ApplyBrush(brush, 20.0f, -40.0f, 1.0f / 60.0f);
				}
			}
		}
		if (m_Play && m_Stage == Stage::WarmUp && m_SceneFrames >= m_MinFrames && !m_AudioVerified)
			VerifyAudio(scene); // Last: failure can stop Play and release this Scene.
	}

	void GoldenCapture::MoveEntities(Scene& scene)
	{
		if (m_MoveStopped)
			return;

		if (!m_MovedScene)
		{
			m_MovedScene = &scene;

			std::vector<std::pair<UUID, glm::vec3>> candidates;
			for (const entt::entity handle : scene.GetAllEntitiesWith<StaticMeshComponent>())
			{
				Entity entity = { handle, &scene };
				candidates.emplace_back(entity.GetUUID(), entity.GetComponent<TransformComponent>().Translation);
			}

			std::sort(candidates.begin(), candidates.end(), [](const auto& lhs, const auto& rhs) { return (uint64_t)lhs.first < (uint64_t)rhs.first; });
			candidates.resize(std::min<size_t>(candidates.size(), m_MoveEntityCount));
			m_MovedEntities = std::move(candidates);
			LUX_CORE_INFO_TAG("Editor", "[GoldenCapture] moving {} static-mesh entities every frame", m_MovedEntities.size());
		}

		m_MovePhase = m_MoveFrame++ % k_MovePeriod;
		const float angle = glm::two_pi<float>() * (float)m_MovePhase / (float)k_MovePeriod;
		const glm::vec3 offset = k_MoveAmplitude * glm::vec3(std::sin(angle), 0.0f, 1.0f - std::cos(angle));

		for (const auto& [entityID, original] : m_MovedEntities)
		{
			if (Entity entity = scene.TryGetEntityWithUUID(entityID))
				entity.GetComponent<TransformComponent>().Translation = original + offset;
		}
	}

	void GoldenCapture::RestoreMovedEntities()
	{
		if (!m_MovedScene)
			return;

		for (const auto& [entityID, original] : m_MovedEntities)
		{
			if (Entity entity = m_MovedScene->TryGetEntityWithUUID(entityID))
				entity.GetComponent<TransformComponent>().Translation = original;
		}

		m_MovedEntities.clear();
		m_MovedScene = nullptr;
	}

	void GoldenCapture::ComputeCameraPose(Scene& scene)
	{
		Entity cameraEntity = scene.GetPrimaryCameraEntity();
		if (!cameraEntity)
		{
			LUX_CORE_WARN_TAG("Editor", "[GoldenCapture] scene has no primary camera; using the default orbit pose");
			return;
		}

		// EditorCamera orientation is glm::quat(vec3(-pitch, -yaw, 0)) and it looks down -Z, so a
		// camera entity's forward vector F gives pitch = -asin(F.y), yaw = -atan2(-F.x, -F.z).
		const TransformComponent transform = scene.GetWorldSpaceTransform(cameraEntity);
		const glm::vec3 forward = glm::normalize(glm::rotate(transform.GetRotation(), glm::vec3(0.0f, 0.0f, -1.0f)));

		m_CameraPose.Pitch = -std::asin(glm::clamp(forward.y, -1.0f, 1.0f));
		m_CameraPose.Yaw = -std::atan2(-forward.x, -forward.z);
		m_CameraPose.Distance = k_CameraOrbitDistance;
		m_CameraPose.FocalPoint = transform.Translation + forward * k_CameraOrbitDistance;

		const glm::vec3 check = glm::rotate(glm::quat(glm::vec3(-m_CameraPose.Pitch, -m_CameraPose.Yaw, 0.0f)), glm::vec3(0.0f, 0.0f, -1.0f));
		if (glm::length(check - forward) > 0.01f)
			LUX_CORE_WARN_TAG("Editor", "[GoldenCapture] camera pose does not reproduce the scene camera's direction exactly; the capture is still deterministic");
	}

	void GoldenCapture::EndFrame(const Ref<SceneRenderer>& renderer, Ref<Scene> scene)
	{
		switch (m_Stage)
		{
			case Stage::WarmUp:
			{
				m_SceneFrames++;

				const Ref<EditorAssetManager> assetManager = Project::GetEditorAssetManager();
				const bool streamingIdle = !assetManager || assetManager->GetPendingAsyncLoadCount() == 0;
				// Pipelines and shaders still compiling in the background (LUX_GOLDEN_ASYNC_WARMUP, LUX_ASYNC_PIPELINES) would leave passes out of
				// the image, and the passes they enable need their settling frames after the compile, not during it.
				const bool compilingInBackground = RHIDevice::BackgroundCompileCount() > 0
					|| (ShaderCompiler::IsAvailable() && ShaderCompiler::Get().PendingRecompiles && ShaderCompiler::Get().PendingRecompiles() > 0);
				m_IdleFrames = streamingIdle && !compilingInBackground ? m_IdleFrames + 1 : 0;
				if (compilingInBackground)
					++m_CompilingFrames;
				const uint32_t timedFrames = m_SceneFrames - std::min(m_SceneFrames, m_CompilingFrames);
				const bool rendererReady = m_IdleFrames >= m_IdleFramesRequired && renderer && renderer->IsReady() && !compilingInBackground;
				if (m_PanelCycles && m_PanelFrame / (2 * k_LegFrames) < m_PanelCycles)
				{
					if (!m_PanelFrame && !rendererReady)
					{
						if (timedFrames >= m_TimeoutFrames)
							Finish(false, "scene not ready for panel resize test");
						break;
					}
					const uint32_t step = m_PanelFrame % k_LegFrames;
					if (step == 0 || step == k_DragFrames || step == k_DragFrames + 2 || step == k_LegFrames - 1)
					{
						const auto memory = Renderer::GetGPUMemoryStats();
						const auto& stats = renderer->GetStatistics().MemoryStats;
						const uint32_t samples = renderer->GetPathTraceSampleCount();
						LUX_CORE_INFO_TAG("Editor", "[PanelCycle] frame={} size={}x{} samples={} used={} budget={} targets={} textures={} buffers={}",
							m_PanelFrame, renderer->GetViewportWidth(), renderer->GetViewportHeight(), samples,
							memory.Used, memory.TotalAvailable, stats.RenderTargetBytes, stats.TextureBytes, stats.BufferBytes);
						if (step == k_LegFrames - 1 && m_Options.contains("PathTracer") && ParseBool(m_Options.at("PathTracer")) && !samples)
						{
							Finish(false, "path tracer produced no samples after resize");
							break;
						}
					}
					++m_PanelFrame;
					const uint32_t next = m_PanelFrame % k_LegFrames;
					if (next == 1 || next == k_DragFrames)
						ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, next == 1);
					break;
				}
				const bool lightmapReady = m_LightmapBakeSamples == 0 || m_LightmapBakeCompleted;
				if (!lightmapReady && m_LightmapBakeStarted && rendererReady && !renderer->IsLightmapBaking())
				{
					const std::string status = renderer->GetLightmapBakeStatus();
					if (status != "done")
					{
						Finish(false, std::format("lightmap bake failed: {}", status));
						break;
					}
					// The bake completes after this frame's G-buffer. Capture from the next rendered frame.
					m_LightmapBakeCompleted = true;
				}

				// Match the same pose during motion and after the static shadow cache takes over.
				const uint32_t capturePhase = m_Options.contains("MoveHalfway") && ParseBool(m_Options.at("MoveHalfway")) ? k_MovePeriod / 2 : 0;
				const bool atCapturePose = m_MoveEntityCount == 0 || m_MovePhase == capturePhase;
				const bool textureReady = (!m_Options.contains("TexLibFetch") && !m_Options.contains("TexLibCached")) || m_TextureFixtureApplied;
				const bool canCapture = (!m_Play || m_AudioVerified) && m_SceneFrames >= m_MinFrames && rendererReady && lightmapReady && textureReady;
				if (m_MoveEntityCount > 0 && m_MoveStopFrames > 0)
				{
					// Stop at the requested pose, then capture exactly MoveStop frames later.
					if (m_MoveStopped)
						m_FramesSinceMoveStop++;
					else if (canCapture && atCapturePose)
						m_MoveStopped = true;

					if (m_MoveStopped && m_FramesSinceMoveStop == m_MoveStopFrames)
					{
						m_ReadyAfterFrames = m_SceneFrames;
						RequestReadback(renderer);
						m_Stage = Stage::WaitForReadback;
					}
					else if (timedFrames >= m_TimeoutFrames)
					{
						Finish(false, std::format("asset streaming never went idle within {} frames", m_TimeoutFrames));
					}
					break;
				}
				if (canCapture && atCapturePose)
				{
					m_ReadyAfterFrames = m_SceneFrames;
					RequestReadback(renderer);
					m_Stage = Stage::WaitForReadback;
				}
				// Frames are not the measure while a compile runs in the background: a cold ray-tracing pipeline takes a minute.
				else if (timedFrames >= m_TimeoutFrames)
				{
					Finish(false, std::format("the scene was not ready for capture within {} frames", m_TimeoutFrames));
				}
				break;
			}
			case Stage::WaitForReadback:
			{
				if (!m_Result->Finished.load(std::memory_order_acquire))
					break;

				if (!m_Result->Succeeded.load(std::memory_order_relaxed))
				{
					Finish(false, "final image readback failed");
					break;
				}

				if (m_RunSelfTest)
					RunSelfTest();
				m_Stage = Stage::Perf;
				break;
			}
			case Stage::Perf:
			{
				if (m_Options.contains("Pick") && renderer && scene && !RunPicks(*renderer, *scene))
					break;

				if (m_PerfWarmupDone < m_PerfWarmupFrames)
				{
					m_PerfWarmupDone++;
					break;
				}

				// A frame where asset streaming restarted measures loading, not rendering: dropped and
				// counted. Four times the wanted frames at most, so a scene that never settles still ends
				// (its perf.json then says complete: false).
				m_PerfFramesSeen++;
				const Ref<EditorAssetManager> assetManager = Project::GetEditorAssetManager();
				if (assetManager && assetManager->GetPendingAsyncLoadCount() > 0)
					m_LostReadinessFrames++;
				else if (renderer)
					AccumulatePerf(*renderer);

				if (m_PerfSamples >= m_PerfFrames || m_PerfFramesSeen >= m_PerfFrames * 4)
				{
					// Recheck once at completion: the first ready snapshot is insufficient
					// evidence for later movement or failures. Retain Scene through StopPlay.
					if (m_Play && !m_PlainPlay)
					{
						if (!scene)
						{
							Finish(false, "No running Scene at final Soundwave verification");
							return;
						}
						m_AudioVerified = false;
						VerifyAudio(*scene);
						if (m_Stage == Stage::Done)
							return;
						if (!m_AudioVerified)
						{
							Finish(false, "Soundwave geometry is not ready at final Play verification");
							return;
						}
					}
					WritePerf();
					Finish(true, {});
				}
				break;
			}
			default:
				break;
		}
	}

	void GoldenCapture::RequestReadback(Ref<SceneRenderer> renderer)
	{
		const auto raw = m_Options.find("PTRawHDR");
		const bool rawPathTrace = raw != m_Options.end() && ParseBool(raw->second);
		Ref<Image2D> image = rawPathTrace ? renderer->GetPathTraceReferenceImage() : renderer->GetFinalPassImage();
		if (!image)
		{
			Finish(false, rawPathTrace ? "PTRawHDR=1 requires an accumulated path-traced sample" : "the scene renderer has no final image");
			return;
		}

		const std::filesystem::path path = m_OutputDirectory / (m_Name + ".lximg");
		Ref<CaptureResult> result = m_Result;

		// Queued after this frame's scene rendering in the same submission queue, so the copy reads
		// the finished frame. CopyToHostBuffer records, submits and waits on its own command list.
		Renderer::Submit([image, path, result]() mutable
		{
			Buffer pixels;
			image->CopyToHostBuffer(pixels);

			const ImageSpecification& spec = image->GetSpecification();
			GoldenImageHeader header;
			header.Width = spec.Width;
			header.Height = spec.Height;
			header.ImageFormat = (uint32_t)spec.Format;
			header.BytesPerPixel = Utils::GetImageFormatBPP(spec.Format);
			const FormatLayout layout = DescribeFormat(spec.Format);
			header.Channels = layout.Channels;
			header.ComponentType = (uint32_t)layout.Type;

			const uint64_t expectedSize = (uint64_t)header.Width * header.Height * header.BytesPerPixel;
			bool succeeded = pixels && pixels.Size >= expectedSize;
			if (succeeded)
			{
				std::ofstream file(path, std::ios::binary | std::ios::trunc);
				file.write(reinterpret_cast<const char*>(&header), sizeof(header));
				file.write(static_cast<const char*>(pixels.Data), (std::streamsize)expectedSize);
				succeeded = file.good();
			}
			pixels.Release();

			if (succeeded)
				LUX_CORE_INFO_TAG("Editor", "[GoldenCapture] wrote {} ({}x{}, format {})", path.string(), header.Width, header.Height, header.ImageFormat);

			result->Succeeded.store(succeeded, std::memory_order_relaxed);
			result->Finished.store(true, std::memory_order_release);
		});
	}

	void GoldenCapture::AccumulatePerf(const SceneRenderer& renderer)
	{
		const SceneRenderer::Statistics& stats = renderer.GetStatistics();
		const Application::PerformanceTimers& timers = Application::Get().GetPerformanceTimers();
		m_PathTraceSamples = renderer.GetPathTraceSampleCount();

		m_GPUTime += stats.TotalGPUTime;
#ifndef LUX_DIST
		// SceneRenderer counts mesh draw-list entries, excluding shadow and full-screen passes.
		m_MeshDraws += stats.DrawCalls;
		m_IndirectMeshDraws += stats.IndirectDraws;
		m_MeshInstances += stats.Instances;
#endif
		m_CPUTime += stats.TotalCPUTime;
		m_MainThreadWorkTime += timers.MainThreadWorkTime;
		m_RenderThreadWorkTime += timers.RenderThreadWorkTime;
		m_FrameTime += Application::Get().GetFrametime().GetMilliseconds();
		m_FrameSamples.push_back(Application::Get().GetFrametime().GetMilliseconds());
		m_GPUSamples.push_back(stats.TotalGPUTime);
		m_ClusterEntries = stats.ClusterPointIndicesRequested + stats.ClusterSpotIndicesRequested;
		m_ClusterLightsDropped = std::max(m_ClusterLightsDropped, stats.ClusterPointLightsDropped + stats.ClusterSpotLightsDropped);
		m_StreamedTextures = stats.StreamedTextures;
		m_StreamingPromotions = stats.TextureStreamingPromotions;
		m_StreamingEvictions = stats.TextureStreamingEvictions;
		m_PeakFineTextureBytes = std::max(m_PeakFineTextureBytes, stats.TextureStreamingFineBytes);
		m_VirtualPages = std::max(m_VirtualPages, stats.VirtualTexturePages);
		m_VirtualPageUploads = stats.VirtualTexturePageUploads;
		m_VirtualPageEvictions = stats.VirtualTexturePageEvictions;

		for (const SceneRenderer::PassProfile& profile : stats.PassProfiles)
		{
			if ((!profile.Active && !profile.GPUActive) || !profile.Name)
				continue;

			PassTiming& timing = m_PassTimings[profile.Name];
			timing.CPUTime += profile.CPUTime;
			timing.GPUTime += profile.GPUTime;
			timing.Samples++;
		}

		m_PerfSamples++;
	}

	// mean, median, p95, p99, min, max and standard deviation of `values`, as a JSON object.
	static std::string SummarizeSamples(std::vector<double> values)
	{
		if (values.empty())
			return "null";
		std::sort(values.begin(), values.end());
		const auto percentile = [&](double p) { return values[std::min(values.size() - 1, (size_t)std::ceil(p * values.size()) - (p > 0.0 ? 1 : 0))]; };
		double sum = 0.0;
		for (double value : values)
			sum += value;
		const double mean = sum / (double)values.size();
		double variance = 0.0;
		for (double value : values)
			variance += (value - mean) * (value - mean);
		const double stddev = std::sqrt(variance / (double)values.size());
		return std::format("{{ \"mean\": {:.4f}, \"median\": {:.4f}, \"p95\": {:.4f}, \"p99\": {:.4f}, \"min\": {:.4f}, \"max\": {:.4f}, \"stddev\": {:.4f} }}",
			mean, percentile(0.5), percentile(0.95), percentile(0.99), values.front(), values.back(), stddev);
	}

	void GoldenCapture::WritePerf() const
	{
		const double samples = glm::max(1.0, (double)m_PerfSamples);
		std::string json = "{\n";
		json += std::format("  \"scene\": \"{}\",\n", m_ScenePath.generic_string());
		json += std::format("  \"width\": {},\n  \"height\": {},\n", m_Size.x, m_Size.y);
		// How the numbers were taken, so two runs can be checked for comparability before comparing them.
		json += std::format("  \"build\": \"{}\",\n", LUX_VERSION_LONG);
		json += std::format("  \"gpu\": \"{}\",\n", RHIDevice::GetDesc().adapterDesc.name);
		json += "  \"vsync\": false,\n";
		json += std::format("  \"readyAfterFrames\": {},\n  \"idleFramesRequired\": {},\n", m_ReadyAfterFrames, m_IdleFramesRequired);
		json += std::format("  \"warmupFrames\": {},\n", m_PerfWarmupDone);
		json += std::format("  \"lostReadinessFrames\": {},\n", m_LostReadinessFrames);
		json += std::format("  \"clusterLightEntries\": {},\n  \"clusterLightsDropped\": {},\n", m_ClusterEntries, m_ClusterLightsDropped);
		json += std::format("  \"textureStreaming\": {{ \"textures\": {}, \"promotions\": {}, \"evictions\": {}, \"measuredFineBytes\": {}, "
			"\"virtualPages\": {}, \"pageUploads\": {}, \"pageEvictions\": {} }},\n",
			m_StreamedTextures, m_StreamingPromotions, m_StreamingEvictions, m_PeakFineTextureBytes,
			m_VirtualPages, m_VirtualPageUploads, m_VirtualPageEvictions);
		json += std::format("  \"complete\": {},\n", m_PerfSamples >= m_PerfFrames ? "true" : "false");
		json += std::format("  \"frameStats\": {},\n", SummarizeSamples(m_FrameSamples));
		json += std::format("  \"gpuStats\": {},\n", SummarizeSamples(m_GPUSamples));
		json += std::format("  \"frames\": {},\n", m_PerfSamples);
		json += std::format("  \"pathTraceSamples\": {},\n", m_PathTraceSamples);
#ifndef LUX_DIST
		json += std::format("  \"meshListsPerFrame\": {{ \"draws\": {:.2f}, \"indirect\": {:.2f}, \"instances\": {:.2f} }},\n",
			m_MeshDraws / samples, m_IndirectMeshDraws / samples, m_MeshInstances / samples);
#endif
		json += std::format("  \"frameMs\": {:.4f},\n", m_FrameTime / samples);
		json += std::format("  \"gpuMs\": {:.4f},\n", m_GPUTime / samples);
		json += std::format("  \"sceneRendererCpuMs\": {:.4f},\n", m_CPUTime / samples);
		json += std::format("  \"mainThreadMs\": {:.4f},\n", m_MainThreadWorkTime / samples);
		json += std::format("  \"renderThreadMs\": {:.4f},\n", m_RenderThreadWorkTime / samples);
		json += "  \"passes\": {";

		bool first = true;
		for (const auto& [name, timing] : m_PassTimings)
		{
			const double passSamples = glm::max(1.0, (double)timing.Samples);
			json += std::format("{}\n    \"{}\": {{ \"cpuMs\": {:.4f}, \"gpuMs\": {:.4f}, \"frames\": {} }}", first ? "" : ",", name, timing.CPUTime / passSamples, timing.GPUTime / passSamples, timing.Samples);
			first = false;
		}
		json += "\n  }\n}\n";

		std::ofstream file(m_OutputDirectory / (m_Name + ".perf.json"), std::ios::trunc);
		file << json;
	}

	void GoldenCapture::VerifyAudio(Scene& scene)
	{
		std::string report, error;
		// A scene without audio has nothing to verify: Play captures of it (clouds changed by scripts) still count.
		const auto status = scene.GetAllEntitiesWith<AudioSourceComponent>().empty()
			? (report = "Backend: none (no audio sources)\n", SceneAudioVerificationStatus::Passed)
			: CaptureSceneAudioVerification(scene, report, error);
		if (status == SceneAudioVerificationStatus::Pending)
			return;
		if (status == SceneAudioVerificationStatus::Failed)
		{
			Finish(false, error);
			return;
		}
		std::ofstream file(m_OutputDirectory / (m_Name + ".audio.yaml"), std::ios::trunc);
		file << report;
		file.flush();
		if (!file.good())
		{
			Finish(false, "Could not write Soundwave Play evidence");
			return;
		}
		m_AudioVerified = true;
	}

	bool GoldenCapture::RunPicks(const SceneRenderer& renderer, Scene& scene)
	{
		const std::string& points = m_Options.at("Pick");
		if (m_PickOffset >= points.size())
			return true;

		glm::vec2 uv{};
		int length = 0;
		if (std::sscanf(points.c_str() + m_PickOffset, "%f/%f%n", &uv.x, &uv.y, &length) != 2)
		{
			Finish(false, "Pick takes u/v points separated by ':'");
			return false;
		}
		if (!m_Pick)
		{
			m_Pick = renderer.RequestPick(uv);
			if (!m_Pick)
				Finish(false, "the renderer has no object ID image to pick from");
			return false;
		}
		if (!m_Pick->Done)
			return false;

		Entity gpu = m_Pick->ObjectID ? scene.TryGetEntityWithUUID(renderer.FindPickedEntity(m_Pick->ObjectID)) : Entity{};
		Timer timer;
		Entity cpu = m_Hooks.CpuPick ? m_Hooks.CpuPick(uv) : Entity{};
		const float cpuMs = timer.ElapsedMillis();
		m_PickReport += std::format("{:.4f}/{:.4f}\t{}\t{}\t{:.3f}\t{:.3f}\n", uv.x, uv.y, gpu ? gpu.Name() : "-", cpu ? cpu.Name() : "-", m_Pick->Milliseconds, cpuMs);
		m_Pick.reset();
		m_PickOffset += length + 1;
		if (m_PickOffset < points.size())
			return false;
		std::ofstream file(m_OutputDirectory / (m_Name + ".pick.txt"), std::ios::trunc);
		file << m_PickReport;
		return true;
	}

	void GoldenCapture::RunSelfTest() const
	{
		std::vector<std::string> failures;
		const bool passed = RenderGraph::RunValidationSelfTests(&failures);

		std::ofstream file(m_OutputDirectory / "rendergraph-selftest.txt", std::ios::trunc);
		file << (passed ? "PASS" : "FAIL") << "\n";
		for (const std::string& failure : failures)
			file << failure << "\n";

		if (passed)
			LUX_CORE_INFO_TAG("Editor", "[GoldenCapture] RenderGraph self-tests passed");
		else
			LUX_CORE_ERROR_TAG("Editor", "[GoldenCapture] RenderGraph self-tests failed ({} failures)", failures.size());

		// The scene round trip (every component written, read back and copied) rides along: no editor clicks needed.
		std::vector<std::string> sceneFailures;
		bool scenePassed = SceneSerializer::RunRoundTripSelfTests(&sceneFailures);
		scenePassed = RunAnimationGraphSelfTests(&sceneFailures) && scenePassed;
		std::ofstream sceneFile(m_OutputDirectory / "scene-serializer-selftest.txt", std::ios::trunc);
		sceneFile << (scenePassed ? "PASS" : "FAIL") << "\n";
		for (const std::string& failure : sceneFailures)
			sceneFile << failure << "\n";
		if (scenePassed)
			LUX_CORE_INFO_TAG("Editor", "[GoldenCapture] scene serializer self-tests passed");
		else
			LUX_CORE_ERROR_TAG("Editor", "[GoldenCapture] scene serializer self-tests failed ({} failures)", sceneFailures.size());
	}

	void GoldenCapture::Finish(bool success, const std::string& reason)
	{
		if (m_Stage == Stage::Done)
			return;
		RestoreMovedEntities();
		if (m_PlayStarted)
		{
			m_PlayStarted = false;
			m_Hooks.StopPlay();
		}

		if (success && !m_ExportDirectory.empty() && m_Stage != Stage::ExportRuntime)
		{
			std::string error;
			if (m_Hooks.StartRuntimeExport && m_Hooks.PollRuntimeExport && m_Hooks.StartRuntimeExport(m_ExportDirectory, error))
			{
				m_Stage = Stage::ExportRuntime;
				return;
			}
			Finish(false, error.empty() ? "Could not start runtime export" : error);
			return;
		}
		m_Stage = Stage::Done;

		// golden_run.py reads this marker to tell a finished capture from a crash or timeout.
		std::ofstream file(m_OutputDirectory / (m_Name + ".status"), std::ios::trunc);
		file << (success ? "OK" : "FAILED") << "\n" << reason << "\n";

		if (success)
			LUX_CORE_INFO_TAG("Editor", "[GoldenCapture] finished '{}'", m_Name);
		else
			LUX_CORE_ERROR_TAG("Editor", "[GoldenCapture] failed: {}", reason);

		if (m_ExitWhenDone)
			Application::Get().QueueEvent([]() { Application::Get().DispatchEvent<WindowCloseEvent, true>(); });
	}

}

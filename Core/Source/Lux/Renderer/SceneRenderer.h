// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Renderer/GrassRenderer.h"
#include "Lux/Renderer/SceneProbes.h"
#include "Lux/Renderer/Clouds/CloudRenderer.h"
#include "Lux/Core/Base.h"
#include "Lux/Renderer/Camera.h"
#include "Lux/Renderer/RenderCommandBuffer.h"
#include "Lux/Renderer/RenderPass.h"
#include "Lux/Renderer/ComputePass.h"
#include "Lux/Renderer/RenderGraph.h"
#include "Lux/Renderer/PostProcessSettings.h"
#include "Lux/Renderer/Pipeline.h"
#include "Lux/Renderer/PipelineCompute.h"
#include "Lux/Renderer/Framebuffer.h"
#include "Lux/Renderer/GPUScene.h"
#include "Lux/Renderer/Material.h"
#include "Lux/Renderer/Mesh.h"
#include "Lux/Renderer/Texture.h"
#include "Lux/Renderer/UniformBufferSet.h"
#include "Lux/Renderer/StorageBufferSet.h"
#include "Lux/Renderer/StorageImageClear.h"
#include "Lux/Renderer/SceneEnvironment.h"
#include "Lux/Renderer/Renderer.h"
#include "Lux/Renderer/Renderer2D.h"
#include "Lux/Renderer/DebugRenderer.h"
#include "Lux/Renderer/RHI/RHIResources.h"

#include <atomic>
#include "Lux/Renderer/RendererTypes.h"
#include "Lux/Renderer/ShaderDefs.h"
#include "Lux/Core/Math/Frustum.h"
#include "Lux/Core/Timer.h"
#include "Lux/Debug/Profiler.h"
#include "Lux/Project/TieringSettings.h"
#include "Lux/Scene/Scene.h"

#include <glm/glm.hpp>
#include <array>
#include "Lux/Renderer/DebugPalette.h"
#include "Lux/Renderer/Lightmaps/Lightmap.h"
#include "Lux/Renderer/RayTracing/RayTracingScene.h"
#include <memory>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <optional>
#include <span>

namespace Lux {

	struct ProjectSceneRendererSettings;
	class RenderScene;
	class PathTraceLightBuffer;
	struct PackedPathTraceLights;
	class TextureStreamingCache;
	struct StaticMeshRenderProxy;

	// ─────────────────────────────────────────────────────────────────────────
	// Quality presets
	// ─────────────────────────────────────────────────────────────────────────

	// One quality tier. Used both for the overall preset and for each individual
	// category, so a project can say "High overall, but Shadows at Ultra".
	//
	// Custom means "this category's knobs were edited by hand" - the values are then
	// owned by the project file rather than by a tier, and nothing will overwrite them.
	// It is only ever entered explicitly; no tier resolves to it.
	enum class QualityPreset : uint32_t
	{
		Low = 0,
		Medium = 1,
		High = 2,
		Ultra = 3,
		Cinematic = 4,
		Custom = 5
	};

	// The groups a user picks a tier for, mirroring a game's graphics menu. Each group
	// owns a disjoint set of SceneRendererOptions fields; see the Apply*Quality methods
	// on SceneRenderer for exactly which.
	enum class QualityCategory : uint32_t
	{
		Shadows = 0,
		AmbientOcclusion,
		Reflections,
		AntiAliasing,
		Textures,
		ResolutionScale,
		PostProcessing,
		Atmosphere,
		COUNT
	};

	// Per-category tiers. The overall preset is just "set every category to this tier",
	// so the two can never disagree in a way the UI cannot show.
	struct RendererQualityCategories
	{
		QualityPreset Shadows = QualityPreset::Medium;
		QualityPreset AmbientOcclusion = QualityPreset::Medium;
		QualityPreset Reflections = QualityPreset::Medium;
		QualityPreset AntiAliasing = QualityPreset::Medium;
		QualityPreset Textures = QualityPreset::Medium;
		QualityPreset ResolutionScale = QualityPreset::Medium;
		QualityPreset PostProcessing = QualityPreset::Medium;
		QualityPreset Atmosphere = QualityPreset::Medium;

		QualityPreset& Get(QualityCategory category);
		QualityPreset Get(QualityCategory category) const;
		void SetAll(QualityPreset level);

		// The tier every category shares, or Custom when they differ - which is what the
		// overall "Quality" dropdown displays.
		QualityPreset Unified() const;
	};

	const char* QualityPresetToDisplayString(QualityPreset preset);
	const char* QualityCategoryToDisplayString(QualityCategory category);

	// ─────────────────────────────────────────────────────────────────────────
	// Light structures
	// These are NOT yet stored on the Scene; instead they are supplied each
	// frame via SceneRenderer::SetLightEnvironment() / SetEnvironment().
	// ─────────────────────────────────────────────────────────────────────────

	struct DirectionalLight
	{
		glm::vec3 Direction = { 0.0f, -1.0f,  0.0f };
		float     Padding0 = 0.0f;
		glm::vec3 Radiance = { 1.0f,  1.0f,  1.0f };
		float     Intensity = 0.0f;     // 0 = disabled
		float     ShadowAmount = 1.0f;
		bool      CastShadows = true;
		bool      SoftShadows = true;
		float     LightSize = 0.5f;
		float     ShadowDistance = 0.0f; // 0 = use renderer MaxShadowDistance
		uint32_t  ShadowResolutionTier = 2; // 0=1K, 1=2K, 2=4K, 3=8K
	};

	struct PointLight
	{
		glm::vec3 Position = { 0.0f, 0.0f, 0.0f };
		float     Intensity = 0.0f;      // 0 = disabled
		glm::vec3 Radiance = { 1.0f, 1.0f, 1.0f };
		uint32_t  ShadowIndex = 0;   // first of six spot-atlas tiles (+X, -X, +Y, -Y, +Z, -Z); set by SceneRenderer
		float     Radius = 25.0f;    // range: the falloff window reaches zero here
		float     AtlasScale = 1.0f; // atlas tile size in UV; set by SceneRenderer
		float     LightSize = 0.5f;
		uint32_t  ShadowFlags = 0;   // PointLightShadowFlags
	};

	// PointLight::ShadowFlags; mirrors POINT_LIGHT_SHADOW_* in Buffers.glslh.
	enum PointLightShadowFlags : uint32_t
	{
		PointLightShadowCasts = 1u << 0,
		PointLightShadowSoft = 1u << 1,
	};

	struct SpotLight
	{
		glm::vec3 Position = { 0.0f, 0.0f, 0.0f };
		float     Intensity = 0.0f;
		glm::vec3 Direction = { 0.0f, -1.0f, 0.0f };
		float     AngleAttenuation = 1.0f;
		glm::vec3 Radiance = { 1.0f, 1.0f, 1.0f };
		float     Range = 25.0f;
		float     Angle = 45.0f;
		float     LightSize = 1.0f; // emitter diameter in metres (SpotLightComponent::Falloff), sets the PCSS penumbra
		uint32_t  ShadowIndex = 0;
		uint32_t  SoftShadows = 0;
		uint32_t  CastsShadows = 0;
		float     AtlasOffsetX = 0.0f;
		float     AtlasOffsetY = 0.0f;
		float     AtlasScale = 1.0f;
		float     ShadowDistance = 0.0f; // 0 = use Range
		uint32_t  ShadowResolutionTier = 1; // 0=1K, 1=2K, 2=4K, 3=8K
		glm::vec2 Padding2 = { 0.0f, 0.0f };
	};

	// An area light: its centre and two half-extent vectors. A rect or disk spans HalfRight x HalfUp and
	// emits along -normalize(cross(HalfRight, HalfUp)); a sphere's radius is length(HalfRight); a tube's
	// axis and half-length are HalfRight and its radius length(HalfUp). Intensity is luminance.
	// Mirrors AreaLight in LTC.glslh.
	struct AreaLight
	{
		glm::vec3 Position = { 0.0f, 0.0f, 0.0f };
		float     Intensity = 0.0f;
		glm::vec3 Radiance = { 1.0f, 1.0f, 1.0f };
		float     Range = 10.0f;
		glm::vec3 HalfRight = { 0.5f, 0.0f, 0.0f };
		uint32_t  Shape = 0; // AreaLightShape
		glm::vec3 HalfUp = { 0.0f, 0.5f, 0.0f };
		uint32_t  Flags = 0; // AreaLightFlags
		uint32_t  ShadowIndex = 0;        // first spot-atlas tile; set by SceneRenderer
		float     AtlasScale = 1.0f;      // atlas tile size in UV; set by SceneRenderer
		uint32_t  ShadowFlags = 0;        // AreaLightShadowFlags; the scene requests, SceneRenderer keeps it only with a tile
		float     ShadowEmitterDepth = 0.0f; // the emitter's linear depth in its tile (the apex sits behind it); set by SceneRenderer
	};

	// AreaLight::Flags; mirrors AREA_LIGHT_* in LTC.glslh.
	enum AreaLightFlags : uint32_t
	{
		AreaLightTwoSided = 1u << 0,
	};

	// AreaLight::ShadowFlags; mirrors AREA_LIGHT_SHADOW_* in LTC.glslh.
	enum AreaLightShadowFlags : uint32_t
	{
		AreaLightShadowCasts = 1u << 0,
		AreaLightShadowSoft = 1u << 1,
		AreaLightRTShadow = 1u << 2,
		AreaLightRTShadowSoft = 1u << 3,
	};

	// The spot-atlas tile a one-sided rect or disk area light renders its shadow into: a 120-degree cone
	// across the shape's short side with its apex behind the emitter (SceneRenderer.cpp). Reads
	// Position, HalfRight, HalfUp and Range. The editor draws it as the light's shadow frustum.
	struct AreaLightShadowFrustum
	{
		glm::mat4 ViewProjection{ 1.0f }; // [0, 1] depth
		float EmitterDepth = 0.0f;        // linear depth of the emitter's plane from the apex
	};
	AreaLightShadowFrustum ComputeAreaLightShadowFrustum(const AreaLight& light);

	static_assert(sizeof(PointLight) == 48, "PointLight must match the GLSL std140 layout.");
	static_assert(sizeof(AreaLight) == 80, "AreaLight must match the GLSL std140 layout.");
	static_assert(sizeof(SpotLight) == 96, "SpotLight must match the GLSL std140 layout.");

	struct LightEnvironment
	{
		static constexpr uint32_t MaxDirectionalLights = 1;
		static constexpr uint32_t MaxAreaLights = 32; // MAX_AREA_LIGHTS in LTC.glslh

		DirectionalLight        DirectionalLights[MaxDirectionalLights];
		std::vector<PointLight> PointLights;
		std::vector<SpotLight>  SpotLights;
		std::vector<AreaLight>  AreaLights; // every area light; the renderer keeps the nearest MaxAreaLights
		bool HasDirectionalLight = false;
		bool AtmosphericSunlight = false; // the primary light, sky and shadows share a physical sun
		float Stars = 0.0f;    // SkyLightComponent's night sky
		float MoonSize = 0.0f; // degrees across
		glm::vec4 Bolt{ 0.0f };       // the lightning bolt on screen: xyz its top, w its length
		glm::vec4 BoltColour{ 0.0f }; // rgb radiance (0: no bolt), w its shape
		// Max draw distance of each light above (0 = unlimited). Only the raster upload applies them: ray
		// tracing and lightmap bakes see every light.
		std::vector<float> PointLightDistances, SpotLightDistances, AreaLightDistances;

		uint64_t GetPointLightsSize() const
		{
			return PointLights.size() * sizeof(PointLight);
		}

		uint64_t GetSpotLightsSize() const
		{
			return SpotLights.size() * sizeof(SpotLight);
		}
	};

	// ─────────────────────────────────────────────────────────────────────────
	// Renderer options / spec
	// ─────────────────────────────────────────────────────────────────────────

	// The ray tracing options that belong to the scene are inherited from SceneRayTracingSettings (Scene/Scene.h).
	struct SceneRendererOptions : SceneRayTracingSettings
	{
		CloudRenderSettings Clouds;
		// Set on the renderer capturing a reflection probe's first bounce: no probes, and surfaces get no sky light.
		bool ProbeCaptureFirstBounce = false;
		uint32_t TextureStreamingBudgetMiB = 64;
		enum class RenderResolutionScaleMode : uint32_t
		{
			Native = 0,
			Scale75 = 1,
			Scale50 = 2,
			Dynamic = 3,
			// Render at an absolute resolution (FixedRenderWidth x FixedRenderHeight) regardless of
			// how large the output viewport is, then scale the result to fit. Lets a 4K editor
			// display show the exact pixel count - and therefore the cost - of a 1080p target.
			// Unlike the modes above this is not a fraction of the output, so the render aspect can
			// differ from the viewport's; the presenter is expected to letterbox rather than stretch.
			FixedResolution = 4,
			// CustomRenderScale of the output on each axis. Above 1 is supersampling.
			Custom = 5
		};

		enum class EffectResolutionScale : uint32_t
		{
			Full = 1,
			Half = 2,
			Quarter = 4
		};

		enum class SSRQualityPreset : uint32_t
		{
			Full = 0,
			HalfBilateral = 1,
			QuarterDebug = 2
		};

		enum class ShadowResolutionTier : uint32_t
		{
			Tier_1K = 0,
			Tier_2K = 1,
			Tier_4K = 2,
			Tier_8K = 3
		};

		enum class ShadowFilterMode : uint32_t
		{
			TunedPCF = 0,
			PCSS = 1,
			Hybrid = 2
		};

		bool  ShowGrid = true;
		bool  ShowGrassTiles = false; // debug view: blade grass coloured by its tile's level of detail
		bool  ShowSelectedInWireframe = false;
		bool  ShowPhysicsColliders = false;
		enum class PhysicsColliderView
		{
			SelectedEntity = 0, All = 1
		};
		PhysicsColliderView PhysicsColliderMode = PhysicsColliderView::SelectedEntity;
		bool  ShowPhysicsCollidersOnTop = false;
		// Tints collider debug items by their DebugCategoryPalette index (the acoustic material
		// view) with a translucent fill plus outline. Takes over the collider draw list while on.
		bool  ShowDebugCategories = false;
		glm::vec4 SimplePhysicsCollidersColor = { 0.2f, 1.0f, 0.2f, 1.0f };
		glm::vec4 ComplexPhysicsCollidersColor = { 0.5f, 0.5f, 1.0f, 1.0f };
		bool  ShowShadowCascades = false;
		bool  ShowCascadeFrustums = false;
		bool  ShowLightComplexity = false;
		bool  ShowMaterialComplexity = false;
		// Opt-in path tracer (editor-only ground-truth reference, docs/GI_PLAN.md, #213). Session-only: never saved into
		// the project, off by default, and the raster renderer is untouched while it is off (RayTracing/PathTracePass.cpp).
		bool     EnablePathTracer = false;
		bool     PathTracerReconstruction = false;
		uint32_t PathTracerReconstructionMode = 0; // trace resolution: 0 native, 1 Quality, 2 Balanced, 3 Performance
		uint32_t PathTracerReconstructionSamples = 4; // light samples per traced pixel, 1 to 16
		// The fast mode ends paths in a world-space radiance cache (RadianceHash.glslh) until a still view has gathered enough samples.
		bool     PathTracerRadianceCache = true;
		// Use the scene's baked lightmap (a sidecar written by the baker) as indirect diffuse. No effect without one.
		bool     EnableLightmaps = true;
		// Ray-traced GI: per-pixel indirect diffuse by ray queries, denoised and added to scene colour after the raster
		// lighting (RayTracing/RTGI.cpp). RT-only and off by default; use it instead of lightmaps / probes.
		bool     EnableRTGI = false;
		bool     RTGINRD = false;
		// Radiance cascades (RayTracing/RadianceCascades.cpp, docs/RADIANCE_CASCADES.md): replaces the per-pixel RTGI trace with screen-space
		// probe cascades traced by ray queries (one bounce of direct light at hits), merged top-down and cosine-integrated per pixel. The RTGI
		// filters and denoisers still follow it. Not combined with ReSTIR GI reuse or NRD, which keep their own traces.
		bool     RTGIRadianceCascades = false;
		bool     RealtimeGIProbeVisibility = true;
		// Debug: a uniform white environment and no lights, for the white-furnace test (an albedo-1 sphere must
		// converge to the environment radiance).
		float    PathTracerFurnaceRadiance = 1.0f; // radiance of the uniform environment (the furnace test); other values calibrate the tone mapper in the checks
		bool     PathTracerUniformEnvironment = false;
		// Replace the view with an error heat map of the raster frame against the converged path-traced reference
		// (PathTraceDiff.glsl). Needs EnablePathTracer. The raster frame is whatever indirect-diffuse source is active.
		bool     PathTracerDiffHeatmap = false;
		float    PathTracerDiffScale = 0.2f; // linear error mapped to full red
		float    PathTracerDiffPeak = 1.0f;  // linear radiance mapped to 1 before comparing; above 1 the error covers bright (HDR) areas too
		uint32_t PathTracerMaxBounces = ScenePathTracingSettings{}.MaxBounces;
		// Edge-aware denoise of a finished lightmap bake (a-trous in atlas space, weights from the texel's world normal, position and luminance), so low-sample bakes come out clean.
		bool     LightmapDenoise = true;
		// Log what an automatic xatlas unwrap (vertex splitting, charts, atlas use) would give for every submesh whose lightmap UVs overlap. Writing the unwrapped UVs back into the mesh is not done yet (#227).
		bool     LightmapUnwrapReport = false;
		// Acceleration-structure tuning (RayTracing/RayTracingScene.h Tuning): compact static BLASes, refit skinned BLASes in place on a new pose, refit the TLAS on transform-only changes. All on; off restores the plain rebuilds (A/B).
		bool     RTCompactBLAS = true;
		bool     RTRefitSkinned = true;
		bool     RTUpdateTLAS = true;
		// Debug: show each pixel's sample count (1.0 = 256 samples) instead of the image.
		bool     PathTracerSampleHeatmap = false;
		// Debug view replacing the image: 0 none, 1 bounces per path, 2 rays per path, 3 noise estimate, 4 sample count (the heat map above).
		uint32_t PathTracerDebugView = 0;
		uint32_t PathTracerTargetSamples = ScenePathTracingSettings{}.TargetSamples;
		// PathTraceQuality tier shown by the panel; the three cost fields (bounces, target samples, firefly clamp) are what renders.
		uint32_t PathTracerQuality = ScenePathTracingSettings{}.Quality;
		float PathTracerFireflyClamp = ScenePathTracingSettings{}.FireflyClamp;
		bool PathTracerPaused = false;
		uint32_t PathTracerStepCounter = 0;
		uint32_t PathTracerResetCounter = 0; // bumped by the panel's Reset button; the backend restarts accumulation when it changes
		bool  SoftShadows = true;
		bool  EnableShadowCulling = true;
		bool  EnableMainViewCulling = true;
		float MaxShadowDistance = 200.0f;
		float ShadowFade = 25.0f;
		uint32_t ActiveShadowCascadeCount = 3;
		float ShadowCascadeSplitLambda = 0.82f;
		float ShadowCascadeNearPlaneOffset = 0.0f;
		float ShadowCascadeFarPlaneOffset = 50.0f;
		float ShadowCascadeTransitionFade = 1.0f;
		ShadowFilterMode ShadowFilter = ShadowFilterMode::Hybrid;
		uint32_t DirectionalPCSSCascadeCount = 1;
		// PCSS taps per pixel, 1..SceneRenderer::ShadowKernelSize. Set by the shadow quality tier.
		uint32_t ShadowBlockerSamples = 16;
		uint32_t ShadowFilterSamples = 24;
		float ShadowPCFRadiusTexels = 1.25f;
		float SpotShadowPCFRadiusTexels = 1.5f;
		ShadowResolutionTier ShadowResolution = ShadowResolutionTier::Tier_2K;
		// Overall tier. Kept in sync with QualityCategories: it is whatever every
		// category agrees on, or Custom when they differ.
		QualityPreset Quality = QualityPreset::Medium;
		RendererQualityCategories QualityCategories;
		bool  EnableGTAO = true;
		bool  GTAOBentNormals = false;
		int   GTAODenoisePasses = 3;
		// XeGTAO sampling: SliceCount * StepsPerSlice * 2 depth samples per pixel, and
		// the dominant cost of the GTAO pass. Driven by the AO quality tier - see
		// ApplyAmbientOcclusionQuality - using XeGTAO's own preset values.
		uint32_t GTAOSliceCount = 9;
		uint32_t GTAOStepsPerSlice = 3;
		// Visibility-bitmask GTAO: occluders are GTAOThickness metres deep instead of infinitely
		// thick, so thin objects darken less. Off = XeGTAO's horizon integral.
		bool  GTAOVisibilityBitmask = false;
		float GTAOThickness = 0.5f;
		// 1..3 sampling passes per pixel with shifted noise, averaged (spatial, no history).
		uint32_t GTAONoisePasses = 1;
		bool  EnableSSR = true;
		ShaderDef::AOMethod ReflectionOcclusionMethod = ShaderDef::AOMethod::None;
		bool  EnableJumpFlood = true;
		bool  EnableFrustumCulling = true;
		bool  EnableOcclusionCulling = true;
		float OcclusionDepthBias = 0.003f;
		float OcclusionBoundsScale = 1.15f;
		bool  EnableGPUDrivenRendering = true;
		bool  EnableMeshLODs = true;
		bool  LODCrossFade = true; // dither between levels near a switch distance (GPU-culled meshes)
		float WindTime = -1.0f; // golden captures: freeze the wind at this second; below 0 the scene's clock
		float MeshLODDistanceScale = 1.0f;
		bool SkinnedMeshLODs = false; // LODs for rigged meshes too; applies to meshes loaded after
		bool CompactMeshIndices = false; // 16-bit index buffers where a mesh fits; applies to meshes loaded after
		float MaxDrawDistance = 0.0f; // static meshes further than this from the camera are not drawn; 0 = unlimited
		bool  EnableVariableRateShading = true;
		// Experimental: task/mesh-shader PreDepth with per-meshlet culling.
		// Requires VK_EXT_mesh_shader; ignored (classic path) when unsupported.
		bool  EnableMeshShaders = false;
		EffectResolutionScale GTAOResolutionScale = EffectResolutionScale::Half;
		SSRQualityPreset SSRQuality = SSRQualityPreset::HalfBilateral;
		EffectResolutionScale SSRResolutionScale = EffectResolutionScale::Half;
		// NOTE: this engine ships no temporal/reprojection techniques. TAA, SMAA T2x, and
		// GTAO/SSR/cloud temporal accumulation were removed outright rather than left
		// off-by-default, because every one of them trades ghosting and smearing behind
		// moving geometry for its performance win. Quality is bought spatially instead:
		// more denoise passes, higher effect resolution, more ray steps, lower SMAA
		// threshold. Do not reintroduce them.
		//
		// SMAA 1x. Runs on the tone-mapped image at the very end of the post chain. Purely
		// spatial: it cleans up staircase edges within a frame, and cannot smear.
		bool  EnableSMAA = false;
		float SMAAThreshold = 0.1f;                        // edge sensitivity; lower catches more
		float SMAALocalContrastAdaptationFactor = 2.0f;    // suppresses doubled edges on silhouettes
		// Visibility MSAA (1, 2, 4 or 8). Extra hardware depth samples guide a spatial resolve.
		// Deliberately outside the automatic quality tiers so manual coverage stays put.
		uint32_t MSAASamples = 1;
		// Schedule independent compute passes (cluster light-cull, GTAO, SSR,
		// bloom) on the async compute queue overlapping graphics work. Off by
		// default while the cross-queue path is brought up one pass at a time;
		// nothing submits async until a pass is wired to honor this flag.
		bool  EnableAsyncCompute = true;
		bool  EnableMergedDraws = false;
		bool  EnableGPUAnimatedCulling = false;
		bool  EnableGPUPicking = false;
		bool  EnableGPU2DParticles = false;
		RenderResolutionScaleMode ResolutionScaleMode = RenderResolutionScaleMode::Native;
		// Only meaningful for RenderResolutionScaleMode::Custom, 0.5 to 2.
		float CustomRenderScale = 1.0f;
		// Sharpening applied after the upscale (render size below output size), 0 to 1.
		float UpscaleSharpness = 0.5f;
		// Only meaningful for RenderResolutionScaleMode::FixedResolution.
		uint32_t FixedRenderWidth = 1920;
		uint32_t FixedRenderHeight = 1080;
		float DynamicResolutionScale = 1.0f;
		float DynamicResolutionMinScale = 0.5f;
		float DynamicResolutionMaxScale = 1.0f;
		float DynamicResolutionTargetGPUTime = 16.67f;
		float TextureMipBias = 0.0f;
		bool  EnableDistanceMipBias = false;
		float DistanceMipBiasStart = 50.0f;
		float DistanceMipBiasEnd = 250.0f;
		float DistanceMipBiasMax = 2.0f;
	};

	struct BloomSettings
	{
		bool  Enabled = true;
		SceneRendererOptions::EffectResolutionScale ResolutionScale = SceneRendererOptions::EffectResolutionScale::Half;
		float Threshold = 1.0f;
		float Knee = 0.1f;
		float UpsampleScale = 1.0f; // unused since the FFT bloom; kept so project files round-trip
		float Intensity = 1.0f;
		float DirtIntensity = 1.0f;
		// The glare kernel the FFT bloom convolves with (rebuilt when these change).
		static constexpr uint32_t MaxStreakCount = 8; // MAX_STREAK_LINES in BloomFFT.glsl
		uint32_t StreakCount = 6;     // streak lines through the centre (each makes two rays); 0 = none
		float StreakLength = 1.0f;
		float StreakIntensity = 1.0f;
		float StreakRotation = 11.5f; // degrees
		float HaloIntensity = 1.0f;
		float ChromaticSpread = 0.08f; // red glare this much wider, blue this much narrower
	};

	struct DOFSettings
	{
		bool  Enabled = false;
		SceneRendererOptions::EffectResolutionScale ResolutionScale = SceneRendererOptions::EffectResolutionScale::Full;
		float FocusDistance = 0.0f;
		float BlurSize = 1.0f;
	};

	struct SSROptionsUB
	{
		glm::vec2 HZBUvFactor = { 1.0f, 1.0f };
		glm::vec2 FadeIn = { 0.1f, 0.15f };
		float Brightness = 1.0f;
		float DepthTolerance = 0.8f;
		float FacingReflectionsFading = 0.1f;
		int MaxSteps = 70;
		uint32_t NumDepthMips = 1;
		float RoughnessDepthTolerance = 1.0f;
		bool HalfRes = true;
		char Padding[3]{ 0, 0, 0 };
		bool EnableConeTracing = true;
		char Padding1[3]{ 0, 0, 0 };
		uint32_t ResolutionScale = 2;
		// NOTE: mirrors the u_SSRInfo block in SSR.glsl field-for-field - edit both.
	};

	// One particle system's particles for the frame (Scene::CaptureParticles): drawn by the Particles pass as one instanced
	// draw. A null texture draws a soft round dot.
	struct SceneRendererParticleBatch
	{
		std::shared_ptr<const Particles::Ring> GPU; // GPU-driven: no Instances, the records are read by the shader
		Particles::GPUHeader Header{};
		Ref<Texture2D> Texture;
		Particles::Blend BlendMode = Particles::Blend::Alpha;
		float SoftDistance = 0.5f;
		std::vector<Particles::Instance> Instances;
		// GPU mesh particles: each one is these submeshes, drawn into the G-buffer instead of as a billboard.
		Ref<Lux::MeshSource> MeshSource;
		std::vector<uint32_t> Submeshes;
		float Roughness = 0.6f;
		float Metalness = 0.0f;
	};

	struct SceneRendererCamera
	{
		Camera    Camera;
		glm::mat4 ViewMatrix;
		float     Near = 0.1f;
		float     Far = 1000.0f;
		float     FOV = 45.0f;    // vertical FOV in degrees
	};

	struct SceneRendererSpecification
	{
		uint32_t ViewportWidth = 0;   // 0 = use window size
		uint32_t ViewportHeight = 0;
		Tiering::Renderer::RendererTieringSettings Tiering;

		// Editor-only render targets (selection outline, wireframe, AO/GBuffer
		// debug views) cost ~180 MB of full-viewport images. The standalone
		// runtime sets this false so they are never created; their passes
		// null-guard and never execute there.
		bool EnableEditorRenderTargets = true;
	};

	// ─────────────────────────────────────────────────────────────────────────
	// SceneRenderer
	// Handles the full 3-D render pipeline for a Scene.
	//
	// Minimal usage pattern:
	//   renderer->BeginScene(camera);
	//   renderer->SetLightEnvironment(lights);
	//   renderer->SetEnvironment(env, intensity);
	//   renderer->SubmitStaticMesh(...);    // repeat for every mesh
	//   renderer->EndScene();
	// ─────────────────────────────────────────────────────────────────────────

	class SceneRenderer : public RefCounted
	{
	public:
		static constexpr uint32_t ShadowCascadeCount = 4;
		// Entries in RendererData.ShadowKernel, mirrored by SHADOW_KERNEL_SIZE in Buffers.glslh.
		static constexpr uint32_t ShadowKernelSize = 32;

		// The editor floor grid's look (Grid.glsl). Colours are display-space RGBA, since the grid
		// draws over the composited image; widths are in pixels.
		struct GridSettings
		{
			glm::vec4 XAxisColor = { 0.86f, 0.30f, 0.30f, 0.90f };
			glm::vec4 ZAxisColor = { 0.30f, 0.50f, 0.92f, 0.90f };
			glm::vec4 MinorColor = { 0.55f, 0.55f, 0.55f, 0.30f };
			glm::vec4 MajorColor = { 0.70f, 0.70f, 0.70f, 0.55f };
			float CellSize = 1.0f;       // finest cell, metres
			float FadeDistance = 150.0f; // the grid fades out by this distance from the camera
			float AxisLineWidth = 2.0f;
			float MinorLineWidth = 1.0f;
			float MajorLineWidth = 1.5f;
		};
		static constexpr uint32_t MaxSpotShadows = 16;
		// Point lights take six spot-atlas tiles each (one per cube face).
		static constexpr uint32_t MaxPointShadows = 8;
		// Shadowed area lights. They take the atlas tiles spot and point lights leave free.
		static constexpr uint32_t MaxAreaShadows = 8;
		// Tiles in the shared spot/point shadow atlas; mirrors SHADOW_ATLAS_MAX_TILES in Buffers.glslh.
		static constexpr uint32_t MaxShadowAtlasTiles = 64;
		static_assert(MaxSpotShadows + 6 * MaxPointShadows <= MaxShadowAtlasTiles);
		// Clustered (froxel) light culling grid — see CLUSTERED_DEFERRED_PLAN.md.
		static constexpr uint32_t ClusterGridX = 16;
		static constexpr uint32_t ClusterGridY = 9;
		static constexpr uint32_t ClusterGridZ = 32;
		static constexpr uint32_t ClusterCount = ClusterGridX * ClusterGridY * ClusterGridZ;
		// Global packed light-index list caps (dynamic packing). Must match the
		// CLUSTER_MAX_*_INDICES defines in Cluster.glslh.
		static constexpr uint32_t ClusterAvgLightsPerCluster = 16;
		static constexpr uint32_t MaxClusterPointIndices = ClusterCount * ClusterAvgLightsPerCluster;
		static constexpr uint32_t MaxClusterSpotIndices = ClusterCount * ClusterAvgLightsPerCluster;

		// The cluster light counters, copied each frame into a CPU-readable buffer per frame in flight and
		// read when that slot comes round again (the GPU is done with it then). Shared with render-thread
		// lambdas, so it outlives a SceneRenderer destroyed with work still queued.
		struct ClusterCounterReadback : public RefCounted
		{
			std::vector<NRIBuffer> Buffers;     // render thread
			std::vector<bool> Written;          // render thread
			std::atomic<uint32_t> PointRequested{ 0 };
			std::atomic<uint32_t> SpotRequested{ 0 };
		};
		struct PassProfile
		{
			const char* Name = "";
			float CPUTime = 0.0f;
			float GPUTime = 0.0f;
			bool Active = false;
			bool GPUActive = false;
		};

		struct Statistics
		{
			struct MemoryStatistics
			{
				uint64_t BudgetBytes = 0;
				uint64_t UsedBytes = 0;
				uint64_t TextureBytes = 0;
				uint64_t BufferBytes = 0;
				uint64_t RenderTargetBytes = 0;
				uint32_t TextureCount = 0;
				uint32_t BufferCount = 0;
				uint32_t RenderTargetCount = 0;
				uint32_t FramebufferCount = 0;
				uint32_t DescriptorSetCount = 0;
				uint64_t RenderGraphTransientBytes = 0;
				uint64_t RenderGraphAliasedBytes = 0;
				uint64_t RenderGraphSavedBytes = 0;
				uint32_t RenderGraphPassCount = 0;
				uint32_t RenderGraphTransientCount = 0;
				uint32_t RenderGraphAliasGroupCount = 0;
			};

			uint32_t DrawCalls = 0;
			uint32_t Meshes = 0;
			uint32_t SubmittedInstances = 0;
			uint32_t Instances = 0;
			uint32_t VisibleInstances = 0;
			uint32_t GPUVisibleInstances = 0;
			uint32_t CulledInstances = 0;
			// Cluster light lists (read back a few frames late): entries the froxels asked for, and lights
			// dropped from them because the list was full (nonzero = some froxels are missing lights).
			uint32_t ClusterPointIndicesRequested = 0;
			uint32_t ClusterSpotIndicesRequested = 0;
			uint32_t ClusterPointLightsDropped = 0;
			uint32_t ClusterSpotLightsDropped = 0;
			uint32_t FrustumCulledInstances = 0;
			uint32_t MainViewCulledInstances = 0;
			uint32_t ShadowCulledInstances = 0;
			uint32_t OcclusionCulledInstances = 0;
			uint32_t FullyCulledInstances = 0;
			uint32_t IndirectDraws = 0;
			uint32_t SavedDraws = 0;
			uint32_t SpotlightShadowcasters = 0;
			uint32_t SpotlightShadowsCulled = 0;

			// The retained render scene: what this frame changed, and what is kept between frames.
			struct RetainedSceneStatistics
			{
				uint32_t Proxies = 0;
				uint32_t ChangedProxies = 0;      // created or changed in this frame's sync
				uint32_t RemovedProxies = 0;
				uint32_t CachedSubmitEntries = 0; // proxies whose submit data is cached and current
				uint32_t CullGroups = 0;
				uint32_t CullGroupInstances = 0;
				uint32_t ShadowCullGroups = 0;
				uint32_t StaticShadowCasters = 0;
				bool     GPUCullGroups = false;   // the main view and grouped shadows are culled on the GPU
				bool     CullGroupsKept = false;  // kept from last frame: no per-instance CPU work
				bool     ShadowCullRan = false;   // the GPU culled moving or static shadow casters
			} RetainedScene;

			float    TotalCPUTime = 0.0f;
			float    TotalGPUTime = 0.0f;
			PipelineStatistics PipelineStats;
			MemoryStatistics MemoryStats;
			uint32_t StreamedTextures = 0;
			uint32_t StreamedFineTextures = 0;
			uint32_t TextureStreamingPromotions = 0;
			uint32_t TextureStreamingEvictions = 0;
			uint64_t TextureStreamingFineBytes = 0;
			uint32_t VirtualTexturePages = 0;
			uint32_t VirtualTexturePageUploads = 0;
			uint32_t VirtualTexturePageEvictions = 0;
			std::vector<PassProfile> PassProfiles;
		};

		struct RenderGraphResourceAccessDebugInfo
		{
			uint32_t Resource = RenderGraph::InvalidResource;
			std::string State;
		};

		struct RenderGraphTextureDebugInfo
		{
			uint32_t Resource = RenderGraph::InvalidResource;
			std::string Name;
			ImageFormat Format = ImageFormat::None;
			ImageUsage Usage = ImageUsage::None;
			TextureDimension Dimension = TextureDimension::Unknown;
			uint32_t Width = 0;
			uint32_t Height = 0;
			uint32_t Mips = 0;
			uint32_t Layers = 0;
			uint32_t Samples = 1;
			uint64_t EstimatedBytes = 0;
			uint32_t FirstPass = UINT32_MAX;
			uint32_t LastPass = UINT32_MAX;
			uint32_t AliasGroup = UINT32_MAX;
			bool Transient = false;
			bool AllowAlias = false;
			bool AliasedNow = false;
			// The state the image is in between command buffers.
			ResourceState RestingState = ResourceState::Unknown;
			uint32_t FirstWriter = UINT32_MAX;
			uint32_t LastReader = UINT32_MAX;
			std::vector<uint32_t> Consumers;
			uint32_t DiagnosticCount = 0;
			uint32_t ErrorCount = 0;
			uint32_t WarningCount = 0;
		};

		struct RenderGraphBufferDebugInfo
		{
			uint32_t Resource = RenderGraph::InvalidResource;
			std::string Name;
			uint32_t FirstPass = UINT32_MAX;
			uint32_t LastPass = UINT32_MAX;
			uint32_t FirstWriter = UINT32_MAX;
			uint32_t LastReader = UINT32_MAX;
		};

		struct RenderGraphPassDebugInfo
		{
			uint32_t Index = UINT32_MAX;
			std::string Name;
			std::vector<RenderGraphResourceAccessDebugInfo> Inputs;
			std::vector<RenderGraphResourceAccessDebugInfo> Outputs;
			uint32_t Flags = 0;
			bool Executable = false;
			bool Culled = false;
			float CPUTime = 0.0f;
			float GPUTime = 0.0f;
			std::vector<uint32_t> Diagnostics;
		};

		struct RenderGraphDiagnosticDebugInfo
		{
			RenderGraph::DiagnosticSeverity Severity = RenderGraph::DiagnosticSeverity::Info;
			RenderGraph::DiagnosticCode Code = RenderGraph::DiagnosticCode::InvalidResource;
			uint32_t PassIndex = UINT32_MAX;
			std::string PassName;
			uint32_t Resource = RenderGraph::InvalidResource;
			std::string ResourceName;
			std::string Message;
		};

		struct RenderGraphAliasGroupDebugInfo
		{
			uint32_t AliasGroup = UINT32_MAX;
			std::vector<uint32_t> Resources;
			uint64_t EstimatedBytes = 0;
			uint64_t BackingBytes = 0;
			uint64_t SavedBytes = 0;
			bool Compatible = true;
		};

		struct RenderGraphDebugSnapshot
		{
			std::vector<RenderGraphPassDebugInfo> Passes;
			std::vector<RenderGraphTextureDebugInfo> Textures;
			std::vector<RenderGraphBufferDebugInfo> Buffers;
			std::vector<RenderGraphDiagnosticDebugInfo> Diagnostics;
			std::vector<RenderGraphAliasGroupDebugInfo> AliasGroups;
			uint32_t ErrorCount = 0;
			uint32_t WarningCount = 0;
			uint32_t InfoCount = 0;
			uint32_t ExecutedPassCount = 0;
			uint32_t CulledPassCount = 0;
			uint64_t TransientBytes = 0;
			uint64_t AliasedBytes = 0;
			uint64_t SavedBytes = 0;
		};

		struct RendererFrameDebugSnapshot
		{
			bool DeferredPath = true;
			bool HasRenderScene = false;
			bool BloomEnabled = false;
			bool DOFEnabled = false;
		};

		struct GPUSceneDebugSnapshot
		{
			uint32_t PersistentInstanceCount = 0;
			uint32_t TransientInstanceCount = 0;
			uint32_t TotalUploadedInstanceCount = 0;
			uint32_t ActivePrimitiveCount = 0;
			uint32_t VisiblePrimitiveCount = 0;
			uint32_t ObjectIndexCount = 0;
			uint32_t VisibleObjectIndexCount = 0;
			uint32_t MeshCullDrawCount = 0;
			uint32_t IndirectDrawCount = 0;
			uint32_t DirtyInstanceCount = 0;
			uint32_t DirtyRangeCount = 0;
			uint32_t PersistentMaterialCount = 0;
			uint32_t TransientMaterialCount = 0;
			uint32_t UploadedMaterialCount = 0;
			uint32_t DirtyMaterialCount = 0;
			uint32_t DirtyMaterialRangeCount = 0;
			uint32_t PersistentTextureCount = 0;
			uint32_t TransientTextureCount = 0;
			uint32_t UploadedTextureCount = 0;
			uint32_t DirtyTextureCount = 0;
			uint32_t DirtyTextureRangeCount = 0;
			uint32_t InvalidTextureIndexCount = 0;
			uint32_t MissingTextureDescriptorCount = 0;
			uint32_t TextureTableOverflowCount = 0;
			uint32_t InvalidObjectIndexCount = 0;
			uint32_t InvalidVisibleObjectIndexCount = 0;
			uint32_t InvalidMaterialIDCount = 0;
			uint32_t InvalidBoundsCount = 0;
			uint32_t InvalidPreviousTransformCount = 0;
			uint32_t InvalidStoredInstanceIDCount = 0;
			uint32_t PersistentInvalidPrimitiveIDCount = 0;
			uint32_t MissingPersistentObjectIDCount = 0;
			uint32_t MissingMaterialCount = 0;
			uint32_t MissingTextureCount = 0;
			uint32_t MaxMaterialIndex = 0;
			std::vector<std::string> Diagnostics;
		};

	public:
		SceneRenderer() = default;
		SceneRenderer(Ref<Scene> scene,
			SceneRendererSpecification specification = SceneRendererSpecification());
		virtual ~SceneRenderer();

		void Init();
		void Shutdown();
		void InitOptions();

		void SetScene(Ref<Scene> scene);
		void ApplySceneRayTracingSettings();
		static bool HasNRDSdk();
		// True while the path tracer's pipelines compile on a worker (first run after a shader change): raster is shown meanwhile.
		bool IsPathTracerCompiling() const { return m_PathTracerCompiling; }
		static bool HasRayReconstruction();
		bool IsUsingRayReconstruction() const;
		void SetViewportSize(uint32_t width, uint32_t height);
		// Main thread. Values are clamped to a usable range.
		void SetGridSettings(const GridSettings& settings);
		// Records a CPU stage of the frame (render-scene sync, submit, flush) as a pass profile, between
		// BeginScene and the end of EndScene. Stages enclose pass zones, so they are kept out of
		// Statistics::TotalCPUTime. Main thread.
		void RecordStageCPUProfile(const char* name, float milliseconds);
		const GridSettings& GetGridSettings() const { return m_GridSettings; }
		void RefreshRenderResolutionScale();
		void UpdateGTAOData();
		// Rebuilds RendererData.ShadowKernel when the PCSS sample counts change.
		void UpdateShadowKernel(uint32_t blockerSamples, uint32_t filterSamples);

		// Per-category tier appliers. Each owns a disjoint slice of SceneRendererOptions
		// (plus the matching m_BloomSettings / m_DOFSettings / m_SSROptions fields) and
		// writes every field it owns on every call, so a tier is fully described by its
		// own branch and never inherits a stray value from the previously-applied tier.
		// A level of Custom is a no-op: the values stay as the project left them.
		void ApplyShadowQuality(QualityPreset level);
		void ApplyAmbientOcclusionQuality(QualityPreset level);
		void ApplyReflectionQuality(QualityPreset level);
		void ApplyAntiAliasingQuality(QualityPreset level);
		void ApplyTextureQuality(QualityPreset level);
		void ApplyResolutionScaleQuality(QualityPreset level);
		void ApplyPostProcessQuality(QualityPreset level);
		void ApplyAtmosphereQuality(QualityPreset level);

		// Recomputes the derived SSR/GTAO scratch values the appliers feed into, and
		// refreshes m_Options.Quality from the category tiers.
		void FinalizeQualityChange();
		// Rebinds Camera/samplers/GTAO inputs and rebakes the AO passes after the AO
		// shader recompiles into the GTAO-on variant. No-ops until that variant is live.
		void RebakeAOPassInputs();

		// ── Per-frame API ────────────────────────────────────────────────────

		void BeginScene(const SceneRendererCamera& camera);

		// Call before BeginScene to update the scene state consumed by the render passes.
		void SetLightEnvironment(const LightEnvironment& lightEnvironment);
		void SetEnvironment(Ref<Environment> environment, float intensity = 1.0f, float skyboxLod = 0.0f, float rotationDegrees = 0.0f);
		// Scene-wide post-processing. Replaces the removed per-volume blending: the scene
		// authors one set of values and they apply everywhere.
		void SetPostProcessSettings(const PostProcessSettings& postProcessSettings);

		// Submit a static (non-animated) mesh for rendering this frame.
		void SubmitRenderScene(const Ref<RenderScene>& renderScene);
		// Particles for this frame, drawn after the transparent meshes (they do not sort against them). Main thread, between
		// BeginScene and EndScene. Past the frame's budget the rest are dropped.
		// Overlay: a 2D system, drawn by DrawOverlayParticles inside the 2D pass instead of with the 3D ones.
		// Returns the draw's index, or -1 when it was not accepted.
		int32_t SubmitParticles(const SceneRendererParticleBatch& batch, bool overlay = false);
		// This frame's clouds, from FrameRenderPacket.
		void SetClouds(const std::vector<SceneRendererCloud>& clouds) { m_Clouds = clouds; }
		// Camera-to-world of the last frame.
		glm::mat4 GetCameraTransform() const { return glm::inverse(m_SceneData.SceneCamera.ViewMatrix); }
		void SetCloudLayer(const CloudLayerSettings& layer) { m_CloudLayer = layer; }
		// Null while the scene has no cloud.
		const Ref<CloudRenderer>& GetClouds() const { return HasClouds() ? m_CloudRenderer : m_NoCloudRenderer; }
		bool HasClouds() const { return !m_Clouds.empty() || (m_CloudLayer.Enabled && std::any_of(m_CloudLayer.Layers.begin(), m_CloudLayer.Layers.end(), [](const CloudLayer& layer) { return layer.Enabled; })); }
		void SetParticleColliders(std::shared_ptr<const std::vector<Particles::Collider>> colliders) { m_ParticleColliders = std::move(colliders); }
		// Records one overlay draw into the 2D renderer's command buffer, over the composite target.
		void DrawOverlayParticles(const Ref<RenderCommandBuffer>& commandBuffer, int32_t draw, const glm::mat4& viewProjection, const glm::mat4& view);

		void SubmitStaticMesh(Ref<StaticMesh>    staticMesh,
			Ref<MeshSource>    meshSource,
			Ref<MaterialTable> materialTable,
			const glm::mat4& transform = glm::mat4(1.0f),
			Ref<Material>      overrideMaterial = nullptr);

		void SubmitSelectedStaticMesh(Ref<StaticMesh>    staticMesh,
			Ref<MeshSource>    meshSource,
			Ref<MaterialTable> materialTable,
			const glm::mat4& transform = glm::mat4(1.0f),
			Ref<Material>      overrideMaterial = nullptr);

		// Submit a debug mesh (wireframe collider, etc.) with an explicit material.
		void SubmitPhysicsStaticDebugMesh(Ref<StaticMesh> staticMesh,
			Ref<MeshSource> meshSource,
			const glm::mat4& transform,
			bool isSimpleCollider = true,
			int32_t debugCategory = -1);

		void EndScene();
		static void WaitForThreads();

		// ── Output ────────────────────────────────────────────────────────────

		enum class DebugViewMode : uint32_t
		{
			Final = 0,
			Geometry,
			Depth,
			Normals,
			SSR,
			AO,
			Bloom,
			Composite,
			GBufferBaseColor,
			GBufferNormal,
			GBufferMetalRough,
			GBufferMaterialID,
			GBufferObjectID,
			DeferredLighting,
			GPUScenePrimitiveID,
			GPUSceneMaterialIndex,
			GPUSceneObjectID,
			GPUSceneBounds,
			GPUSceneMotion,
			GPUMaterialTextureValidity,
			GPUMaterialAlphaMode,
			GPUMaterialRoughness,
			GPUMaterialMetalness,
			GPUMaterialMissing
		};

		Ref<Image2D>     GetFinalPassImage();
		Ref<Image2D>     GetDebugViewImage(DebugViewMode mode);
		// Call after the overlays are drawn and before presenting. When the render size is smaller than the output
		// size, upscales and sharpens the final image; GetFinalPassImage then returns that until the next BeginScene.
		void             ResolveToOutput();
		DebugViewMode    GetDebugViewMode() const { return m_DebugViewMode; }
		void             SetDebugViewMode(DebugViewMode mode) { m_DebugViewMode = mode; m_UpscaledThisFrame = false; }
		Ref<Pipeline>    GetFinalPipeline();
		Ref<RenderPass>  GetFinalRenderPass();
		Ref<RenderPass>  GetCompositeRenderPass() { return m_CompositePass; }
		Ref<Framebuffer> GetDepthCompositeFramebuffer();
		// This frame's transparent depth and coverage for the world 2D overlay; null when nothing transparent drew.
		Ref<Image2D> GetGlassMask();
		Ref<Framebuffer> GetExternalCompositeFramebuffer();
		Ref<RenderCommandBuffer> GetCommandBuffer() { return m_CommandBuffer; }
		void SetWorldOverlayRenderCallback(std::function<void()> callback) { m_WorldOverlayRenderCallback = std::move(callback); }

		Ref<Renderer2D>    GetRenderer2D() { return m_Renderer2D; }
		Ref<Renderer2D>    GetScreenSpaceRenderer2D() { return m_Renderer2DScreenSpace ? m_Renderer2DScreenSpace : m_Renderer2D; }
		Ref<DebugRenderer> GetDebugRenderer() { return m_DebugRenderer; }

		// ── Settings ─────────────────────────────────────────────────────────

		SceneRendererOptions& GetOptions() { return m_Options; }
		// The lit scene before tone mapping and post-processing (probe capture reads it back).
		Ref<Image2D> GetHDRSceneColor() const { return GetSceneColorOutput(); }
		// True only when the SMAA passes exist *and* the reference lookup textures were
		// vendored. Everything SMAA-related is gated on this, so a missing AreaTex/SearchTex
		// degrades to "no antialiasing" rather than a wrong image or a failed validate. Public
		// so the renderer panel can explain why the toggle is having no effect.
		bool IsSMAAReady() const;
		uint32_t GetVisibilitySamples() const;
		BloomSettings& GetBloomSettings() { return m_BloomSettings; }
		DOFSettings& GetDOFSettings() { return m_DOFSettings; }
		// The authored settings with Bloom / DOF / Exposure overlaid from the renderer's own
		// state, which is what the passes actually consume.
		PostProcessSettings GetEffectivePostProcessSettings(float cameraExposure) const;
		const PostProcessSettings& GetPostProcessSettings() const { return m_PostProcessSettings; }
		SSROptionsUB& GetSSROptions() { return m_SSROptions; }
	void ApplyProjectSettings(const ProjectSceneRendererSettings& settings);
	void WriteProjectSettings(ProjectSceneRendererSettings& settings) const;
	void RefreshScreenSpaceEffectResources();
	void SetQualityPreset(QualityPreset preset);
	const SceneRendererSpecification& GetSpecification()  const { return m_Specification; }
	void SetShadowSettings(float nearPlane, float farPlane, float lambda, float scaleShadowToOrigin = 0.0f)
	{
		m_Options.ShadowCascadeNearPlaneOffset = nearPlane;
		m_Options.ShadowCascadeFarPlaneOffset = farPlane;
		m_Options.ShadowCascadeSplitLambda = lambda;
		m_ScaleShadowCascadesToOrigin = scaleShadowToOrigin;
	}

		void SetShadowCascades(float a, float b, float c, float d)
		{
			m_UseManualCascadeSplits = true;
			m_ShadowCascadeSplits[0] = a;
			m_ShadowCascadeSplits[1] = b;
			m_ShadowCascadeSplits[2] = c;
			m_ShadowCascadeSplits[3] = d;
		}

	void SetLineWidth(float width);

	// Sets every category to `preset` and applies all of them. Custom is ignored here:
	// "set everything to Custom" is meaningless, since Custom means "leave the values
	// alone". Use SetCategoryQuality to move a single group.
	void ApplyQualityPreset(QualityPreset preset);

	// Applies one category's tier, leaving every other category untouched. A tier of
	// Custom applies nothing - the current values simply become the project's own.
	void SetCategoryQuality(QualityCategory category, QualityPreset level);
	QualityPreset GetCategoryQuality(QualityCategory category) const { return m_Options.QualityCategories.Get(category); }

	// Marks a category as hand-edited. Call this from any UI that writes a raw option
	// so the value stops being owned - and overwritten - by a tier.
	void MarkCategoryCustom(QualityCategory category);

	// Re-applies whatever tier each category currently holds. Used after the categories
	// are loaded from a project.
	void ApplyAllCategoryQuality();

	uint32_t GetViewportWidth()  const { return m_ViewportWidth; }
	uint32_t GetViewportHeight() const { return m_ViewportHeight; }
	uint32_t GetOutputViewportWidth()  const { return m_OutputViewportWidth; }
	uint32_t GetOutputViewportHeight() const { return m_OutputViewportHeight; }
	float GetRenderResolutionScale() const;

		float GetOpacity() const { return m_Opacity; }
		void  SetOpacity(float opacity) { m_Opacity = opacity; }

		const glm::mat4& GetScreenSpaceProjectionMatrix() const { return m_ScreenSpaceProjectionMatrix; }
		const Statistics& GetStatistics() const { return m_Statistics; }
		// Main-thread statistics. The returned entry is valid until the profile list is modified.
		const PassProfile* FindPassProfile(std::string_view name) const;
		RenderGraphDebugSnapshot GetRenderGraphDebugSnapshot();
		RendererFrameDebugSnapshot GetRendererFrameDebugSnapshot() const;
		const GPUSceneDebugSnapshot& GetGPUSceneDebugSnapshot() const { return m_GPUSceneDebugSnapshot; }

		// The spot shadow atlas as this frame's light selection laid it out (main thread), for the
		// Renderer Debugger: every tile in order, and how many shadowed lights of each kind asked for one.
		struct ShadowAtlasTile
		{
			enum class LightType : uint8_t { Spot, Point, Area };
			LightType Type = LightType::Spot;
			uint32_t LightIndex = 0; // into LightEnvironment::SpotLights / PointLights, or the uploaded (nearest) area lights
			uint32_t Face = 0;       // cube faces: +X, -X, +Y, -Y, +Z, -Z; a flat area light: 0 front, 1 back
			glm::vec3 LightPosition{ 0.0f };
			bool CubeFace = false;   // a point light's, or a sphere or tube area light's, cube face
		};
		struct ShadowAtlasDebugInfo
		{
			Ref<Image2D> Image; // DEPTH32F, static and dynamic casters together
			uint32_t AtlasSize = 0;
			uint32_t GridSize = 1;
			uint32_t TileSize = 0;
			std::vector<ShadowAtlasTile> Tiles;
			// Shadowed lights within the shadow distance; those past the tile budget have no tile.
			uint32_t SpotRequested = 0;
			uint32_t PointRequested = 0;
			uint32_t AreaRequested = 0;
		};
		const ShadowAtlasDebugInfo& GetShadowAtlasDebugInfo() const { return m_ShadowAtlasDebugInfo; }
		// The snapshot's validation loops cost O(instances + materials) CPU, so it
		// is only built on frames where a consumer (Renderer Debugger panel) asks.
		void RequestGPUSceneDebugSnapshot() { m_GPUSceneDebugSnapshotRequested = true; }
		const Frustum& GetCameraFrustum() const { return m_SceneData.CameraFrustum; }

		bool IsReady() const { return m_ResourcesCreatedGPU; }

	private:
		// ── Internal draw-list key & commands ────────────────────────────────

		struct MeshKey
		{
			AssetHandle MeshHandle;
			// Zero for passes whose shaders fetch per-instance material data from
			// GPUMaterials or use a fixed pass material; nonzero for material-bound buckets.
			AssetHandle MaterialHandle;
			uint32_t    SubmeshIndex;
			uint32_t    LODIndex;
			bool        IsSelected;
			bool        StaticShadowCaster;
			// A draw expanded from a GPU cull group (the GPU picks its instances and their LOD), kept
			// apart from the CPU-bucketed draw of the same mesh, submesh and LOD.
			bool        GPUCullGroup = false;
			// The material's raster variant (MaterialScene::ResolveRasterState), so each draw has one
			// pipeline: a two-sided material's depth-prepass and G-buffer draws take those passes'
			// no-cull pipelines (a two-sided transparent draws its back faces, then its front faces), and
			// a Cutout material's prepass and shadow draws the alpha-tested ones.
			bool        TwoSided = false;
			bool        AlphaMasked = false;
			// The instances' transform mirrors (negative determinant): their draws take the clockwise
			// front-face pipelines. Not set on shadow or selection keys, whose pipelines do not cull.
			bool        Mirrored = false;

			bool operator<(const MeshKey& o) const
			{
				if (MeshHandle != o.MeshHandle)     return MeshHandle < o.MeshHandle;
				if (SubmeshIndex != o.SubmeshIndex)   return SubmeshIndex < o.SubmeshIndex;
				if (LODIndex != o.LODIndex)       return LODIndex < o.LODIndex;
				if (MaterialHandle != o.MaterialHandle) return MaterialHandle < o.MaterialHandle;
				if (StaticShadowCaster != o.StaticShadowCaster) return StaticShadowCaster < o.StaticShadowCaster;
				if (IsSelected != o.IsSelected) return IsSelected < o.IsSelected;
				if (GPUCullGroup != o.GPUCullGroup) return GPUCullGroup < o.GPUCullGroup;
				if (TwoSided != o.TwoSided) return TwoSided < o.TwoSided;
				if (AlphaMasked != o.AlphaMasked) return AlphaMasked < o.AlphaMasked;
				return Mirrored < o.Mirrored;
			}

			bool operator==(const MeshKey& o) const
			{
				return MeshHandle == o.MeshHandle
					&& MaterialHandle == o.MaterialHandle
					&& SubmeshIndex == o.SubmeshIndex
					&& LODIndex == o.LODIndex
					&& IsSelected == o.IsSelected
					&& StaticShadowCaster == o.StaticShadowCaster
					&& GPUCullGroup == o.GPUCullGroup
					&& TwoSided == o.TwoSided
					&& AlphaMasked == o.AlphaMasked
					&& Mirrored == o.Mirrored;
			}
		};

		struct MeshKeyHasher
		{
			size_t operator()(const MeshKey& key) const
			{
				// Multiply-xorshift mixing: this runs several times per submitted instance, and MSVC's
				// std::hash<uint64_t> is byte-wise FNV-1a. Draw order never depends on map order
				// (BuildSortedDrawCommandOrder sorts on every key field), so the hash is free to change.
				auto mix = [](uint64_t value)
					{
						value ^= value >> 32;
						value *= 0xd6e8feb86659fd93ull;
						value ^= value >> 32;
						value *= 0xd6e8feb86659fd93ull;
						value ^= value >> 32;
						return value;
					};

				uint64_t hash = mix((uint64_t)key.MeshHandle);
				hash = mix(hash ^ (uint64_t)key.MaterialHandle);
				hash = mix(hash ^ ((uint64_t)key.SubmeshIndex | ((uint64_t)key.LODIndex << 32)));
				hash = mix(hash ^ ((uint64_t)key.IsSelected | ((uint64_t)key.StaticShadowCaster << 1) | ((uint64_t)key.GPUCullGroup << 2)
					| ((uint64_t)key.TwoSided << 3) | ((uint64_t)key.AlphaMasked << 4) | ((uint64_t)key.Mirrored << 5)));
				return (size_t)hash;
			}
		};

		struct StaticDrawCommand
		{
			Ref<StaticMesh>    StaticMesh;
			Ref<MeshSource>    MeshSource;
			uint32_t           SubmeshIndex = 0;
			uint32_t           LODIndex = 0;
			AssetHandle        MaterialHandle = 0;
			Ref<MaterialTable> MaterialTable;
			Ref<Material>      OverrideMaterial;
			uint32_t           InstanceCount = 0;
			uint64_t           PipelineSortKey = 0;
			uint64_t           ShaderSortKey = 0;
			uint64_t           MaterialSortKey = 0;
			uint64_t           MeshSortKey = 0;
			// A skinned draw takes its vertices from the skinning pass's output instead of the mesh's buffer:
			// the output's first vertex for this draw's entity (every skinned entity's copy sits back to back),
			// and a hash of its pose, so the dynamic shadow maps render again when it changes. NoSkinnedVertices
			// for an ordinary draw.
			static constexpr uint32_t NoSkinnedVertices = ~0u;
			uint32_t           SkinnedVertexBase = NoSkinnedVertices;
			uint64_t           SkinPoseHash = 0;
		};

		using DrawCommandList = std::unordered_map<MeshKey, StaticDrawCommand, MeshKeyHasher>;
		using DrawCommandOrder = std::vector<MeshKey>;

		enum class MeshPassType : uint8_t
		{
			DepthPrepass = 0,
			ShadowDepth,
			Opaque,
			Transparent,
			SelectedMask,
			Wireframe,
			PhysicsCollider,
			Count
		};

		static constexpr size_t MeshPassTypeCount = static_cast<size_t>(MeshPassType::Count);
		static constexpr uint32_t MeshDrawCommandCacheRetireAge = 300;

		struct MeshPassState
		{
			MeshPassType Type = MeshPassType::Opaque;
			DrawCommandList DrawList;
			DrawCommandOrder DrawOrder;
			// Fingerprint of the key set DrawOrder was sorted for; when the set
			// is unchanged, last frame's sorted order is reused (DrawOrder is
			// intentionally retained across frames for this).
			uint64_t OrderCacheHash = 0;
		};

		struct MeshDrawCommandCacheKey
		{
			MeshPassType PassType = MeshPassType::Opaque;
			MeshKey Key{};
			uint64_t StaticMeshPtr = 0;
			uint64_t MeshSourcePtr = 0;
			uint64_t MaterialTablePtr = 0;
			uint64_t OverrideMaterialPtr = 0;
			uint64_t PipelineSortKey = 0;
			uint64_t ShaderSortKey = 0;
			uint64_t MaterialSortKey = 0;
			uint64_t MeshSortKey = 0;

			bool operator==(const MeshDrawCommandCacheKey& o) const
			{
				return PassType == o.PassType
					&& Key == o.Key
					&& StaticMeshPtr == o.StaticMeshPtr
					&& MeshSourcePtr == o.MeshSourcePtr
					&& MaterialTablePtr == o.MaterialTablePtr
					&& OverrideMaterialPtr == o.OverrideMaterialPtr
					&& PipelineSortKey == o.PipelineSortKey
					&& ShaderSortKey == o.ShaderSortKey
					&& MaterialSortKey == o.MaterialSortKey
					&& MeshSortKey == o.MeshSortKey;
			}
		};

		struct MeshDrawCommandCacheKeyHasher
		{
			size_t operator()(const MeshDrawCommandCacheKey& key) const
			{
				auto combine = [](size_t& seed, uint64_t value)
					{
						seed ^= std::hash<uint64_t>{}(value) + 0x9e3779b97f4a7c15ull + (seed << 6) + (seed >> 2);
					};

				size_t seed = std::hash<uint8_t>{}(static_cast<uint8_t>(key.PassType));
				seed ^= MeshKeyHasher{}(key.Key) + 0x9e3779b97f4a7c15ull + (seed << 6) + (seed >> 2);
				combine(seed, key.StaticMeshPtr);
				combine(seed, key.MeshSourcePtr);
				combine(seed, key.MaterialTablePtr);
				combine(seed, key.OverrideMaterialPtr);
				combine(seed, key.PipelineSortKey);
				combine(seed, key.ShaderSortKey);
				combine(seed, key.MaterialSortKey);
				combine(seed, key.MeshSortKey);
				return seed;
			}
		};

		struct CachedStaticDrawCommand
		{
			StaticDrawCommand Command;
			uint32_t LastUsedFrame = 0;
		};

		struct TransformMapData
		{
			uint32_t IndirectCount = 1;
			std::vector<uint32_t> ObjectIndices; // persistent GPUScene IDs or encoded transient IDs
			uint32_t              ObjectIndexBase = 0;  // offset into ObjectIndexes SSBO
			uint32_t              VisibleObjectIndexBase = 0;
			uint32_t              VisibleInstanceCount = 0;
			uint32_t              IndirectDrawOffsetBytes = std::numeric_limits<uint32_t>::max();
			// Cull-group draws only: the early cull's instances (in ObjectIndexes) and indirect args,
			// which the depth prepass draws.
			uint32_t              EarlyCandidateCount = 0;
			uint32_t              EarlyObjectIndexBase = 0;
			uint32_t              EarlyIndirectDrawOffsetBytes = std::numeric_limits<uint32_t>::max();
			// Drawn by a merged multi-draw (late args, early args) rather than on its own.
			bool                  Merged = false;
			bool                  EarlyMerged = false;
			// This bucket's draw in each pass, set by its first instance: later instances only count.
			// Valid for the frame (the draw lists and this map are cleared together).
			std::array<StaticDrawCommand*, MeshPassTypeCount> PassCommands{};
		};

		// Snapshot of the TransformMapData scalars RT_DrawStaticMesh needs.
		// Captured by value into the render-command lambda instead of the full
		// TransformMapData, which would copy the ObjectIndices heap vector per draw.
		// Must be a snapshot: ClearFrameMeshPasses wipes the transform map on the
		// main thread while the render thread executes a frame behind.
		struct MeshDrawParams
		{
			uint32_t IndirectCount = 1;
			uint32_t ObjectIndexBase = 0;
			uint32_t VisibleObjectIndexBase = 0;
			uint32_t VisibleInstanceCount = 0;
			uint32_t IndirectDrawOffsetBytes = std::numeric_limits<uint32_t>::max();

			MeshDrawParams() = default;
			explicit MeshDrawParams(const TransformMapData& tmd)
				: IndirectCount(tmd.IndirectCount)
				, ObjectIndexBase(tmd.ObjectIndexBase)
				, VisibleObjectIndexBase(tmd.VisibleObjectIndexBase)
				, VisibleInstanceCount(tmd.VisibleInstanceCount)
				, IndirectDrawOffsetBytes(tmd.IndirectDrawOffsetBytes)
			{
			}

			// The depth prepass's view of a cull-group draw: the early cull's instances and args.
			static MeshDrawParams EarlyCull(const TransformMapData& tmd)
			{
				MeshDrawParams params;
				params.IndirectCount = tmd.IndirectCount;
				params.VisibleInstanceCount = tmd.EarlyCandidateCount;
				params.ObjectIndexBase = tmd.EarlyObjectIndexBase;
				params.IndirectDrawOffsetBytes = tmd.EarlyIndirectDrawOffsetBytes;
				return params;
			}
		};

		// One workgroup of MeshCulling.glsl. Mirrors the three uvec4 its MeshCullDrawData block reads per
		// draw: edit both in the same change.
		struct MeshCullDrawData
		{
			uint32_t ObjectIndexBase = 0;
			uint32_t InstanceCount = 0;
			uint32_t VisibleObjectIndexBase = 0; // LOD l's visible instances at + l * InstanceCount
			uint32_t IndirectArgsBase = 0;       // LOD l's args at + l; the early cull's at + LOD count + l
			uint32_t LODCountAndFlags = 1;       // low byte LOD count, MeshCullEarlyDrawFlag when the early cull draws it
			float    LODDistanceMultipliers[3] = {}; // SubmeshLOD::DistanceMultiplier of LOD 1..3
			uint32_t EarlyObjectIndexBase = 0;   // the early cull writes LOD l's instances at + l * InstanceCount
			float    MaxDrawDistance = 0.0f; // the global limit for this mesh
			uint32_t Padding[2] = {};
		};
		static_assert(sizeof(MeshCullDrawData) == 48, "MeshCullDrawData is three uvec4 in MeshCulling.glsl");
		static constexpr uint32_t MeshCullEarlyDrawFlag = 0x100u;
		static constexpr uint32_t MaxCullGroupLODs = 4;

		// A main-view GPU cull group: every proxy instance of one mesh submesh (and, when transparent,
		// one material key). MeshCulling.glsl culls the instances and sorts them into one draw per LOD,
		// so no per-instance visibility or LOD work runs on the CPU for the main view. Groups persist
		// across frames and are rebuilt only when the submitted scene's static meshes change.
		struct CullGroup
		{
			MeshKey Key{};                // LODIndex 0; the per-LOD draws differ only in LODIndex
			Ref<StaticMesh> StaticMesh;
			Ref<MeshSource> MeshSource;
			Ref<MaterialTable> MaterialTable; // transparent draws only
			AssetHandle MaterialHandle = 0;   // transparent draws only
			Ref<Material> OverrideMaterial;   // transparent draws only
			uint64_t ShaderSortKey = 0;
			uint64_t MaterialSortKey = 0;
			uint64_t MeshSortKey = 0;
			uint32_t SubmeshIndex = 0;
			bool Transparent = false;
			std::vector<uint32_t> ObjectIndices; // persistent GPUScene rows
			// This frame's layout, set by FlushDrawList.
			uint32_t LODCount = 1;
			uint32_t ObjectIndexBase = 0;
			uint32_t VisibleObjectIndexBase = 0;
			uint32_t EarlyObjectIndexBase = 0;
		};

		// Separate moving and static casters of one submesh. ShadowCulling.glsl writes one
		// indirect draw per (target, LOD) for the dynamic overlay or the static cache.
		// Built and kept with the main cull groups.
		struct ShadowCullGroup
		{
			MeshKey Key{}; // LODIndex 0; the draws set LODIndex
			Ref<StaticMesh> StaticMesh;
			Ref<MeshSource> MeshSource;
			uint64_t MeshSortKey = 0;
			uint32_t SubmeshIndex = 0;
			std::vector<uint32_t> ObjectIndices;
			// This frame's layout, set by FlushDrawList.
			uint32_t LODCount = 1;
			uint32_t ObjectIndexBase = 0;
			uint32_t OutputBase = 0;
			uint32_t IndirectArgsBase = 0;
		};
		static constexpr uint32_t ShadowCullTargetCount = 5; // the cascades, then the spot atlas (ShadowCulling.glsl)
		static_assert(ShadowCascadeCount == 4, "ShadowCulling.glsl has four cascade targets");

		// Internal helper for the debug-mesh submission path.
		void SubmitStaticDebugMesh(MeshPassType passType,
			Ref<StaticMesh>  staticMesh,
			Ref<MeshSource>  meshSource,
			const glm::mat4& transform,
			Ref<Material>    material);

		// Camera-independent submit data of one submesh: which material it draws with, how it sorts,
		// whether it is transparent or casts shadows. A proxy's is cached (m_ProxySubmitCache).
		struct SubmeshSubmitData
		{
			AssetHandle MaterialHandle = 0;
			Ref<MaterialAsset> MaterialAsset;
			Ref<Material> OverrideMaterial;      // the explicit override, or the default material when the asset is missing
			Ref<Material> MaterialSceneOverride; // what a transient material row is built from
			AssetHandle MeshKeyHandle = 0;
			AssetHandle KeyMaterialHandle = 0;
			uint64_t MeshSortKey = 0;
			uint64_t MaterialSortKey = 0;
			uint64_t ShaderSortKey = 0;
			bool Transparent = false;
			bool CastsShadows = false;
			// MaterialScene::ResolveRasterState
			bool TwoSided = false;
			bool AlphaMasked = false;
		};

		// A proxy's SubmeshSubmitData, parallel to its SubmeshInstances. Valid while the proxy's
		// Revision and m_ProxySubmitCacheEpoch are unchanged.
		struct ProxySubmitCacheEntry
		{
			uint64_t Epoch = 0;
			uint64_t ProxyRevision = 0;
			UUID EntityID = 0;
			std::vector<SubmeshSubmitData> Submeshes;
		};

		// Sort keys of the fixed per-pass materials and pipelines, read once per frame instead of
		// once per submesh.
		struct PassSortKeys
		{
			uint32_t Frame = std::numeric_limits<uint32_t>::max();
			uint64_t GeometryPipeline = 0;
			uint64_t GeometryTwoSidedPipeline = 0;
			uint64_t GeometryMirroredPipeline = 0;
			uint64_t GeometryTwoSidedMirroredPipeline = 0;
			uint64_t TransparentGeometryPipeline = 0;
			uint64_t PreDepthPipeline = 0;
			uint64_t PreDepthTwoSidedPipeline = 0;
			uint64_t PreDepthMirroredPipeline = 0;
			uint64_t PreDepthMaskedPipeline = 0;
			uint64_t PreDepthMaskedTwoSidedPipeline = 0;
			uint64_t PreDepthMaskedMirroredPipeline = 0;
			uint64_t PreDepthShader = 0;
			uint64_t PreDepthMaterial = 0;
			uint64_t SelectedPipeline = 0;
			uint64_t SelectedShader = 0;
			uint64_t SelectedMaterial = 0;
			uint64_t WireframePipeline = 0;
			uint64_t WireframeShader = 0;
			uint64_t WireframeMaterial = 0;
			uint64_t ShadowPipeline = 0;
			uint64_t ShadowMaskedPipeline = 0;
			uint64_t ShadowShader = 0;
			uint64_t ShadowMaterial = 0;
		};

		void SubmitStaticMeshProxy(const StaticMeshRenderProxy& proxy);
		void SubmitStaticMeshInternal(const Ref<StaticMesh>& staticMesh,
			const Ref<MeshSource>& meshSource,
			const Ref<MaterialTable>& materialTable,
			const glm::mat4& transform,
			const Ref<Material>& overrideMaterial,
			bool               isSelected,
			const StaticMeshRenderProxy* renderProxy = nullptr);
		static SubmeshSubmitData BuildSubmeshSubmitData(const Ref<StaticMesh>& staticMesh,
			const Ref<MeshSource>& meshSource,
			const Ref<MaterialTable>& materialTable,
			const Ref<Material>& overrideMaterial,
			uint32_t submeshIndex);
		// The proxy's cached submit data, rebuilt when the proxy or any material input changed.
		const ProxySubmitCacheEntry& GetProxySubmitData(const StaticMeshRenderProxy& proxy);
		const PassSortKeys& GetPassSortKeys();
		// The prepass pipeline a draw's raster variant takes, as a sort key, so the prepass switches
		// pipeline once per variant.
		static uint64_t GetPreDepthPipelineSortKey(const PassSortKeys& keys, const MeshKey& key);
		static uint64_t GetGeometryPipelineSortKey(const PassSortKeys& keys, const MeshKey& key);
		TransformMapData& GetMeshTransformBucket(const MeshKey& key);
		// True when the main view is culled and LOD-selected on the GPU through cull groups this frame:
		// GPU-driven rendering on and the mesh-shader prepass (which needs CPU LOD buckets) not in use.
		bool CanUseGPUCullGroups() const;
		// staticCaster: the instance has not moved for StaticShadowCasterStableFrames.
		void AddToCullGroup(const SubmeshSubmitData& data, const Ref<StaticMesh>& staticMesh, const Ref<MeshSource>& meshSource,
			const Ref<MaterialTable>& materialTable, uint32_t submeshIndex, uint32_t sceneInstanceIndex, bool staticCaster, bool mirrored);
		void ClearCullGroups();
		// Adds every cull group's per-LOD draws to the pass draw lists (FlushDrawList, before sorting).
		void ExpandCullGroupDraws();
		bool IsMainViewVisible(const BoundingSphere& bounds) const;
		uint32_t GetDirectionalShadowCascadeMask(const BoundingSphere& bounds) const;
		bool IsSpotShadowCasterVisible(const BoundingSphere& bounds) const;
		bool ShouldCullTinyDirectionalShadowCaster(const BoundingSphere& bounds, uint32_t cascade) const;
		// The global draw distance as it applies to this mesh (terrain is exempt).
		float GetMaxDrawDistance(const MeshSource& meshSource) const;
		uint32_t SelectStaticMeshLOD(const MeshSource& meshSource, uint32_t submeshIndex, const BoundingSphere& bounds) const;
		void ApplyCoarseFragmentShadingRate();
		void BuildSortedDrawCommandOrder(const DrawCommandList& drawList, DrawCommandOrder& drawOrder, uint64_t& orderCacheHash) const;
		MeshPassState& GetMeshPass(MeshPassType passType);
		const MeshPassState& GetMeshPass(MeshPassType passType) const;
		RenderMaterialID GetOrCreateTransientRenderMaterialID(AssetHandle materialHandle, const Ref<MaterialAsset>& materialAsset, const Ref<Material>& overrideMaterial, bool transparent);
		GPUTextureIndex ResolveTransientGPUTextureIndex(const GPUTextureSlot& slot);
		StaticDrawCommand& SubmitMeshPassDraw(MeshPassType passType,
			const MeshKey& key,
			const Ref<StaticMesh>& staticMesh,
			const Ref<MeshSource>& meshSource,
			const Ref<MaterialTable>& materialTable,
			uint32_t submeshIndex,
			uint32_t lodIndex,
			AssetHandle materialHandle,
			const Ref<Material>& overrideMaterial,
			uint64_t pipelineSortKey,
			uint64_t shaderSortKey,
			uint64_t materialSortKey,
			uint64_t meshSortKey);
		void ClearFrameMeshPasses();
		void PruneMeshDrawCommandCache();
		void CalculateShadowCasterHashes(uint64_t& outStaticDirectionalHash, uint64_t& outDynamicDirectionalHash, uint64_t& outStaticSpotHash, uint64_t& outDynamicSpotHash) const;
		bool UpdateShadowCasterMotion(uint32_t sceneInstanceIndex, const GPUSceneInstanceData* instanceData);
		bool IsShadowCasterStatic(uint32_t sceneInstanceIndex) const;

		// ── Render passes ────────────────────────────────────────────────────

		void FlushDrawList();

		void ShadowMapPass();
		void SpotShadowMapPass();
		struct DepthVariants
		{
			Ref<Pipeline> TwoSided, Mirrored;
			Ref<RenderPass> Masked, Meshlet;
			Ref<Pipeline> MaskedTwoSided, MaskedMirrored;
			Ref<Pipeline> MeshletTwoSided, MeshletMirrored;
		};

		Ref<RenderPass> CreateDepthPass(const VertexBufferLayout& layout, uint32_t samples, DepthVariants& variants);
		void UpdateVisibilityMSAA();
		bool IsVisibilityReady() const;
		void VisibilityDepthPass();
		void VisibilityResolve();
		void VisibilityCopy();
		void PreDepthPass();
		void DrawDepth(const Ref<RenderPass>& pass, const DepthVariants& variants);
		void DrawDepthMeshlets(const DepthVariants& variants);
		void HZBCompute();
		void SurfaceDepthPass();
		void BuildDepthPyramid(bool farPyramid);
		void PreIntegration();
		void MeshCullingPass();
		void SkinningPass();
		// `proxy`'s entry in m_SkinnedMeshes (its skinned copy's place in this frame's shared output),
		// registering the proxy for skinning the first time it is asked for in a frame.
		uint32_t GetSkinnedMeshIndex(const StaticMeshRenderProxy& proxy, const Ref<MeshSource>& meshSource);
		Ref<ComputePass> GetSkinMeshPass(const Ref<MeshSource>& meshSource);
		void EarlyMeshCullingPass();
		void ShadowMeshCullingPass();
		void ClusterBuildPass();
		// Opt-in path tracer, RayTracing/PathTracePass.cpp. Off (and not even created) unless
		// SceneRendererOptions::EnablePathTracer is set and the device supports ray queries.
		struct PathTraceState;
		struct PathTraceReconstruction;
		struct PathTraceFast;
		void PathTracePass();
		// The path-traced image overwrites this frame's raster lighting, so passes that only light it can be skipped.
		bool PathTracerCoversRaster() const;
		// Lightmaps, Lightmaps/LightmapBake.cpp.
		struct LightmapBakeState;
		// Realtime GI, RayTracing/RealtimeGI.cpp.
		struct RealtimeGIState;
		struct RTGIState;
		void RTGIPass();
		bool EnsureRTGIResources();
		bool EnsureBuiltinRTGI();
		void RealtimeGIPass();
		bool EnsureRealtimeGI();
		void SyncRealtimeGI();
		void LightmapBakePass();
		void UpdateLightmapRects();
		void RefreshLightmap();
	public:
		// Editor-only: bakes the scene's lightmap over the next frames (needs ray queries), saves it as a sidecar and
		// uses it. False when a bake is already running or the device or build cannot bake.
		uint32_t GetRealtimeGIUpdateCount() const; // probe updates dispatched so far
		bool StartLightmapBake(uint32_t samples = 128, float texelsPerMetre = 16.0f);
		bool IsLightmapBaking() const;
		// Drops the bake; render work already queued keeps its own reference and finishes harmlessly.
		void CancelLightmapBake() { m_LightmapBake.reset(); }
		float GetLightmapBakeProgress() const; // 0..1
		std::string GetLightmapBakeStatus() const;
		bool HasLightmap() const { return m_Lightmap != nullptr; }
		void SetLightmap(Ref<LightmapData> lightmap);
		void ClearLightmap();
		// Samples accumulated by the path tracer so far (0 while it is off or has nothing to trace).
		uint32_t GetPathTraceSampleCount() const;
		Ref<Image2D> GetPathTraceReferenceImage() const;
		// MAE and PSNR (linear light, [0, 1]) of the last diff; false until one has been read back.
		bool GetPathTraceDiffStats(float& mae, float& psnr) const;
	private:
		bool EnsurePathTracer();
		bool EnsurePathTraceVariant(const char* name, Ref<ComputePass>& pass, bool& unavailable);
		void EnsurePathTraceLights();
		Ref<PathTraceReconstruction> EnsurePathTraceReconstruction();
		Ref<PathTraceFast> EnsurePathTraceFast();
		bool EnsurePathTraceSER();
		Ref<ComputePass> CreatePathTracePass(const Ref<Shader>& shader, const PathTraceReconstruction* reconstruction = nullptr);
		// Binds the scene's radiance map (or a black cube) and its sampler to a ray-traced compute pass; returns what the push constants need.
		PathTraceEnvParams PreparePathTraceEnvironment(Ref<ComputePass> pass, bool initialize = false);
		// The table the sky is importance sampled from, rebuilt when the radiance map changes. A map updated in
		// place leaves it behind, which costs noise, not correctness.
		Ref<TextureCube> GetEnvironmentLuminance(const Ref<TextureCube>& radiance);
		bool EnsurePathTraceDiff();
		void ClusterLightCullingPass();
		void SkyboxPass();
		void SelectedGeometryPass();
		void GBufferPass();
		bool HasGrass() const;
		void DrawGrassShadows(uint32_t cascades);
		bool GrassCastsShadows() const;
		uint64_t m_GrassShadowKey = 0; // of the grass in the shadow map
		void GrassGeneratePass();
		void GrassPass();
		void DeferredLightingPass();
		void JoinAsyncClusters();
		bool m_AsyncClustersPending = false;
		void AreaLightPass();
		void ParticleSimulatePass();
		void ParticleMeshPass();
		// Hands the mesh particles to the ray tracing scene, which has the GPU write their instances.
		void SubmitRayTracingParticles();
		void ParticleShadowPass();
		bool HasMeshParticles() const;
		bool ParticlesCastShadows() const;
		bool ParticlesCastSpotShadows() const;
		void DrawParticleShadowCasters(float target);
		void ParticleSpotShadowPass();
		void ParticlesPass();
		void TransparentForwardPass();
		void GeometryWireframePass();
		void GBufferDebugPass();
		void GTAOCompute();
		void GTAODenoiseCompute();
		void AOComposite();
		void AODebugPass();
		void PreConvolutionCompute();
		void SSRCompute();
		void SSRCompositePass();
		void BloomCompute();
		void HeightFogPass();
		// Volumetric fog (SceneRendererFog.cpp).
		bool VolumetricFogActive() const;
		void UpdateVolumetricFog();
		void VolumetricFogPass();
		// Water bodies (SceneRendererWater.cpp).
		void UpdateWater();
		void WaterPass();
		void DispatchRTReflections(bool water);
		void AutoExposurePass();
		float ComputeFinalExposure(const PostProcessSettings& settings) const;
		void CompositePass();
		void DOFPass();
		// One entry point: the three (or four, with T2x) dispatches are sequential and
		// share push constants, so splitting them across graph nodes bought nothing.
		void SMAAPass();
		// Image SMAA reads and replaces: the DOF output when DOF is resolving separately,
		// otherwise the composite output.
		Ref<Image2D> GetPostProcessInputImage();
		bool CanCompositeDOFIntoFinalTarget();
		void JumpFloodPass();
		void JumpFloodCompositePass();
		void GridPass();

		void UpdateStatistics();
		void ResetProfilingData();
		size_t FindPassProfileIndex(std::string_view name) const;
		PassProfile& GetOrCreatePassProfile(const char* name);
		void RecordCPUProfile(const char* name, float cpuTime);
		void BeginProfiledGPU(const char* name);
		void EndProfiledGPU();
		void UpdateGPUProfileTimes();
		void UpdateMemoryStatistics();
		void UpdateRenderGraphStatistics();
		bool UpdateDynamicRenderResolution();
		float ResolveRenderResolutionScale() const;
		void ResizeBloomResources();
		void CreateBloomPassMaterials();
		void ResizeScreenSpaceEffectResources();
		enum SceneRenderPassInput : uint32_t
		{
			PassInputNone = 0,
			PassInputCamera = 1u << 0,
			PassInputScene = 1u << 1,
			PassInputScreen = 1u << 2,
			PassInputRenderer = 1u << 3,
			PassInputShadowData = 1u << 5,
			PassInputLights = 1u << 6,
			PassInputSamplers = 1u << 7,
			PassInputDepth = 1u << 8,
			PassInputEnvironment = 1u << 9,
			PassInputShadowMaps = 1u << 10,
			PassInputMaterialScene = 1u << 11,
			PassInputGBuffer = 1u << 12,
			PassInputSceneColor = 1u << 13
		};
		static constexpr uint32_t PassInputFrameUniforms = PassInputCamera | PassInputScene | PassInputScreen | PassInputRenderer;
		static constexpr uint32_t PassInputLightingBuffers = PassInputShadowData | PassInputLights;
		static constexpr uint32_t PassInputCommonScene = PassInputFrameUniforms | PassInputLightingBuffers | PassInputSamplers;
		static constexpr uint32_t PassInputPBRLighting = PassInputCommonScene | PassInputEnvironment | PassInputShadowMaps;
		void BindSceneRenderPassInputs(Ref<RenderPass> renderPass, uint32_t inputMask);
		void BindCommonSceneRenderPassInputs(Ref<RenderPass> renderPass, bool bindDepth = false);
		bool UsesDeferredPath() const;
		Ref<Image2D> GetSceneColorOutput() const;
		Ref<Image2D> GetGeometryBaseColorOutput() const;
		Ref<Image2D> GetGeometryNormalOutput() const;
		Ref<Image2D> GetGeometryMetalRoughOutput() const;
		Ref<Image2D> GetGeometryMaterialIDOutput() const;
		Ref<Image2D> GetGeometryObjectIDOutput() const;
	public:
		// GPU picking: the answer arrives a frame later. ObjectID 0: no mesh under that pixel.
		struct PickRequest
		{
			std::atomic<bool> Done{ false };
			uint32_t ObjectID = 0;
			float Milliseconds = 0.0f; // the render thread's wait for the copy
		};
		// uv: 0..1 across the rendered image, from its top left. Main thread.
		std::shared_ptr<PickRequest> RequestPick(glm::vec2 uv) const;
		// The entity behind an ObjectID of the last submitted scene; 0 when none.
		UUID FindPickedEntity(uint32_t objectID) const;
	private:
		void CreateHZBPassMaterials();
		void CreatePreIntegrationPassMaterials();
		void CreatePreConvolutionPassMaterials();
		// Creates the SMAA passes and loads the reference lookup textures. Safe to call
		// when the vendored SMAA headers are absent: the lookup textures stay null, the
		// weight-and-blend pass is not created, and IsSMAAReady() reports false.
		void CreateSMAAPasses();
		void BuildRenderGraph(bool executable = false);
		void ApplyRenderTargetAliasing();
		void ClearRenderTargetAliasing(bool recreateResources);
		void RecreateRenderTargetFramebuffers();
		void RefreshRenderTargetImageViews();
		bool IsRenderGraphAliasCandidate(const Ref<Image2D>& image);
		struct ResolvedFrameEnvironment
		{
			bool DeferredPath = true;
			Ref<Environment> Environment;
			float EnvironmentIntensity = 1.0f;
			float SkyboxLod = 0.0f;
			float EnvironmentRotation = 0.0f; // degrees about +Y
			PostProcessSettings PostProcess;
			bool BloomEnabled = false;
			bool DOFEnabled = false;
		};
		ResolvedFrameEnvironment ResolveFrameEnvironment() const;
		void RefreshFrameEnvironment();
		PostProcessSettings GetResolvedPostProcessSettings() const;

		struct CascadeData
		{
			glm::mat4 ViewProj{ 1.0f };
			float SplitDepth = 0.0f;
			// The bounding sphere of the cascade's slice of the view, and the radius ViewProj covers
			// around Center: wider than the slice, so the camera can move before it has to be refitted.
			glm::vec3 Center{ 0.0f };
			float SliceRadius = 0.0f;
			float Radius = 0.0f;
		};
		void CalculateCascades(CascadeData* cascades, const SceneRendererCamera& sceneCamera, const glm::vec3& lightDirection, float maxShadowDistance, uint32_t activeCascadeCount) const;

		void BuildIndirectDrawCommand(const StaticDrawCommand& dc,
			const TransformMapData& tmd,
			std::vector<DrawIndexedIndirectCommand>& drawCommands);

		// Times a stage for RecordStageCPUProfile.
		struct ScopedStageProfile
		{
			ScopedStageProfile(SceneRenderer& renderer, const char* name) : Renderer(renderer), Name(name) {}
			~ScopedStageProfile() { Renderer.RecordStageCPUProfile(Name, ProfileTimer.ElapsedMillis()); }

			SceneRenderer& Renderer;
			const char* Name = "";
			Timer ProfileTimer;
		};

		struct ScopedCPUProfile
		{
			ScopedCPUProfile(SceneRenderer& renderer, const char* name);
			~ScopedCPUProfile();

			SceneRenderer& Renderer;
			const char* Name = "";
			Timer ProfileTimer;
#if LUX_ENABLE_PROFILING
			TracyCZoneCtx ProfileZone;   // Tracy zone spanning this object's lifetime
#endif
		};

		// Render-thread draw helper (must be called inside Renderer::Submit).
		void RT_DrawStaticMesh(Ref<RenderCommandBuffer> cmd,
			const StaticDrawCommand& dc,
			MeshDrawParams           params,
			bool                     bindMaterial,
			uint32_t                 lightIndex = 0,
			bool                     useVisibleObjectIndexes = false,
			bool                     useIndirect = false,
			Ref<Shader>              pipelineShader = nullptr);

		// Mesh-shader PreDepth (task/mesh culled meshlets).
		// Whether this frame's prepass, G-buffer and shadows draw meshlets. Skinned and merged draws keep
		// the vertex pipelines: meshlets read a mesh's own vertices, and merging replaces them.
		bool UsesMeshlets() const;
		// One bucket drawn with `pipeline`'s meshlet shaders, a task dispatch per LOD of its batched indirect
		// args. `drawCmd.InstanceCount` is the candidates the dispatch covers; `lightIndex` for shadows.
		void DrawMeshletBucket(const Ref<Pipeline>& pipeline, const StaticDrawCommand& drawCmd, const MeshDrawParams& params, bool indirect, uint32_t lightIndex = NoMeshletLight);
		static constexpr uint32_t NoMeshletLight = ~0u;
		void RT_DrawStaticMeshMeshlets(const RHIShader& shader, const StaticDrawCommand& dc, const MeshDrawParams& params, uint32_t lightIndex);

		// ── Uniform buffer GPU structs ────────────────────────────────────────

		struct UBCamera
		{
			glm::mat4 ViewProjection;
			glm::mat4 InverseViewProjection;
			glm::mat4 Projection;
			glm::mat4 InverseProjection;
			glm::mat4 View;
			glm::mat4 InverseView;
			glm::vec2 NDCToViewMul;
			glm::vec2 NDCToViewAdd;
			glm::vec2 DepthUnpackConsts;
			glm::vec2 CameraTanHalfFOV;
			// TAA: unjittered current + previous VP for motion-vector reprojection,
			// and the sub-pixel clip-space jitter applied to the rasterized VP above.
			glm::mat4 UnjitteredViewProjection = glm::mat4(1.0f);
			glm::mat4 PreviousViewProjection = glm::mat4(1.0f);
			glm::vec2 Jitter = { 0.0f, 0.0f };
			glm::vec2 PreviousJitter = { 0.0f, 0.0f };
			// Non-zero for an orthographic projection; DepthUnpackConsts is then affine.
			int32_t   IsOrthographic = 0;
			int32_t   Padding[3]{};
		} m_CameraUB;

		struct DirLightGPU
		{
			glm::vec3 Direction;
			float     ShadowAmount;
			glm::vec3 Radiance;
			float     Intensity;
		};

		struct UBScene
		{
			DirLightGPU Lights;
			glm::vec3   CameraPosition;
			float       EnvironmentMapIntensity = 1.0f;
			float       EnvironmentMapRotation = 0.0f; // degrees about +Y
			glm::vec3   Padding{};
			glm::vec4   FogMedium{ 0.0f };
			glm::vec4   FogCenter{ 0.0f };
		} m_SceneUB;
		static_assert(offsetof(UBScene, FogMedium) == 64 && offsetof(UBScene, FogCenter) == 80);

		struct UBShadow
		{
			glm::mat4 ViewProjection[ShadowCascadeCount];
		} m_ShadowUB;

		// Shadow UBO upload gate: last uploaded contents + how many more uploads
		// remain (one per frame-in-flight buffer after a change; starts above any
		// realistic frames-in-flight count so startup initializes every buffer).
		UBShadow m_LastUploadedShadowUB{};
		uint32_t m_ShadowUBUploadsRemaining = 8;

		struct UBSpotShadow
		{
			glm::mat4 ViewProjection[MaxShadowAtlasTiles];
			uint32_t Count = 0;
			glm::vec3 Padding{};
		} m_SpotShadowUB;

		struct UBRendererData
		{
			glm::vec4 CascadeSplits;
			uint32_t  TilesCountX = 0;
			bool      ShowCascades = false;
			char      Pad0[3] = { 0, 0, 0 };
			bool      SoftShadows = true;
			char      Pad1[3] = { 0, 0, 0 };
			float     LightSize = 0.5f;
			float     MaxShadowDistance = 200.0f;
			float     ShadowFade = 1.0f;
			bool      CascadeFading = false;
			char      Pad2[3] = { 0, 0, 0 };
			float     CascadeTransitionFade = 1.0f;
			bool      ShowLightComplexity = false;
			char      Pad3[3] = { 0, 0, 0 };
			bool      ShowMaterialComplexity = false;
			char      Pad4[3] = { 0, 0, 0 };
			float     TextureMipBias = 0.0f;
			bool      EnableDistanceMipBias = false;
			char      Pad5[3] = { 0, 0, 0 };
			float     DistanceMipBiasStart = 50.0f;
			float     DistanceMipBiasEnd = 250.0f;
			float     DistanceMipBiasMax = 2.0f;
			uint32_t  GPUSceneDebugMode = 0;
			glm::vec4 ClusterZParams = { 0.1f, 1000.0f, 0.0f, 0.0f }; // x=zNear, y=zFar
			uint32_t  ActiveShadowCascadeCount = 3;
			uint32_t  ShadowFilterMode = (uint32_t)SceneRendererOptions::ShadowFilterMode::Hybrid;
			uint32_t  DirectionalPCSSCascadeCount = 1;
			uint32_t  ShadowBlockerSampleCount = 16;
			glm::vec4 ShadowFilterParams = { 1.25f, 1.5f, 0.0f, 0.0f }; // x=dir PCF texels, y=spot PCF texels
			uint32_t  ShadowFilterSampleCount = 24;
			float     Time = 0.0f; // seconds, for material graphs
			uint32_t  RTShadows = 0;
			float     SunSlopeSquared = 0.0f;
			glm::vec4 ShadowCascadeTexelSize{ 0.01f };
			glm::vec4 ShadowCascadeDepthRange{ 100.0f };
			// xy = filter tap i, zw = blocker-search tap i; each a Vogel disk over its own count.
			glm::vec4 ShadowKernel[ShadowKernelSize] = {};
			glm::vec4 Wind{ 1.0f, 0.0f, 0.0f, 0.0f };
			glm::vec4 WindGusts{ 0.0f };
		} m_RendererDataUB;
		static_assert(sizeof(UBRendererData) == 720, "UBRendererData must match the GLSL std140 RendererData block.");

		struct UBScreenData
		{
			glm::vec2 InvFullResolution = { 1.0f, 1.0f };
			glm::vec2 FullResolution = { 1.0f, 1.0f };
			glm::vec2 InvHalfResolution = { 1.0f, 1.0f };
			glm::vec2 HalfResolution = { 1.0f, 1.0f };
			glm::vec2 InvQuarterResolution = { 1.0f, 1.0f };
			glm::vec2 QuarterResolution = { 1.0f, 1.0f };
		} m_ScreenDataUB;

		struct CBGTAOData
		{
			glm::vec2 NDCToViewMul_x_PixelSize = { 1.0f, 1.0f };
			float EffectRadius = 0.5f;
			float EffectFalloffRange = 0.62f;
			float RadiusMultiplier = 1.46f;
			float FinalValuePower = 2.2f;
			float DenoiseBlurBeta = 1.2f;
			uint32_t ResolutionScale = 2;
			float SampleDistributionPower = 2.0f;
			float ThinOccluderCompensation = 0.0f;
			float DepthMIPSamplingOffset = 3.3f;
			int NoiseIndex = 0;
			glm::vec2 HZBUVFactor = { 1.0f, 1.0f };
			uint32_t SliceCount = 9;
			uint32_t StepsPerSlice = 3;
			float Thickness = 0.5f;
			uint32_t VisibilityBitmask = 0;
			uint32_t NoisePassCount = 1;
			float Padding0 = 0.0f;
			glm::vec2 Padding = { 0.0f, 0.0f };
		} m_GTAODataCB;
		static_assert(sizeof(CBGTAOData) == 88, "CBGTAOData must match GTAOConstants in GTAO.hlsl.");

		struct GTAODenoiseConstants
		{
			float DenoiseBlurBeta = 1.2f;
			uint32_t ResolutionScale = 2;
		} m_GTAODenoiseConstants;

		static constexpr uint32_t MaxPointLights = 1000; // PointLightData in Buffers.glslh
		struct UBPointLights
		{
			uint32_t   Count = 0;
			glm::vec3  Padding{};
			PointLight PointLights[MaxPointLights]{};
		} m_PointLightsUB;

		struct UBAreaLights
		{
			uint32_t  Count = 0;
			glm::vec3 Padding{};
			AreaLight AreaLights[LightEnvironment::MaxAreaLights]{};
		} m_AreaLightsUB;
		uint32_t m_AreaLightCount = 0; // this frame's uploaded area lights; the area pass runs only when > 0
		// The submitted render scene holds a refractive material: Pre-Convolution runs for it, and the
		// transparent pass reads its output. Set in SubmitRenderScene, cleared in BeginScene.
		bool m_FrameHasRefraction = false;
		bool m_AreaLightCapWarned = false;
		bool m_AreaShadowBudgetWarned = false; // logged once when shadowed area lights get no atlas tile

		struct UBSpotLights
		{
			uint32_t Count = 0;
			glm::vec3 Padding{};
			SpotLight SpotLights[256]{};
		} m_SpotLightsUB;

		// ── Private data ──────────────────────────────────────────────────────

		Ref<Scene>                 m_Scene;
		SceneRendererSpecification m_Specification;
		Ref<RenderCommandBuffer>   m_CommandBuffer;       // render commands (graphics queue)
		Ref<RenderCommandBuffer>   m_UploadCommandBuffer; // UB/SB data uploads
		Ref<RenderCommandBuffer>   m_ComputeCommandBuffer; // async-compute queue (EnableAsyncCompute)
		RenderGraph                m_RenderGraph;
		std::vector<Ref<Image2D>>   m_RenderGraphAliasedImages;
		bool                       m_RenderTargetAliasingApplied = false;
		size_t                     m_LastRenderGraphDiagnosticHash = 0;
		// Cached render-graph compilation. The graph is rebuilt every frame (cheap),
		// but Compile() (the lifetime/alias analysis) is skipped and the cached result
		// reused while the graph's structure hash is unchanged.
		RenderGraph::CompileResult m_CachedRenderGraphResult;
		uint64_t                   m_RenderGraphStructureHash = 0;
		bool                       m_RenderGraphResultValid = false;

		// Display-only memory statistics are refreshed every N frames, not every frame.
		static constexpr uint32_t  MemoryStatsRefreshFrameInterval = 8;
		uint32_t                   m_MemoryStatsCountdown = 0;

		Ref<Renderer2D>    m_Renderer2D;
		Ref<Renderer2D>    m_Renderer2DScreenSpace;
		Ref<DebugRenderer> m_DebugRenderer;
		Ref<RenderScene>   m_SubmittedRenderScene;
		GPUSceneDebugSnapshot m_GPUSceneDebugSnapshot;
		bool m_GPUSceneDebugSnapshotRequested = false;
		std::function<void()> m_WorldOverlayRenderCallback;

		glm::mat4 m_ScreenSpaceProjectionMatrix{ 1.0f };

		// Scene data populated each frame in BeginScene / SetLightEnvironment.
		struct SceneInfo
		{
			SceneRendererCamera SceneCamera;
			Frustum             CameraFrustum;
			glm::vec3           CameraPosition{ 0.0f };
			Ref<Environment>    SceneEnvironment;
			float               SceneEnvironmentIntensity = 1.0f;
			float               SkyboxLod = 0.0f;
			float               EnvironmentRotation = 0.0f; // degrees about +Y
			LightEnvironment    SceneLightEnvironment;
		} m_SceneData;
		ResolvedFrameEnvironment m_FrameEnvironment;

		// ── Uniform / Storage buffer sets ─────────────────────────────────────
		Ref<UniformBufferSet> m_UBSCamera;
		Ref<UniformBufferSet> m_UBSScene;
		Ref<UniformBufferSet> m_UBSShadow;
		Ref<UniformBufferSet> m_UBSSpotShadow;
		Ref<UniformBufferSet> m_UBSRendererData;
		Ref<UniformBufferSet> m_UBSScreenData;
		Ref<UniformBufferSet> m_UBSPointLights;
		Ref<UniformBufferSet> m_UBSAreaLights;
		Ref<UniformBufferSet> m_UBSSpotLights;

		Ref<StorageBufferSet> m_SBSObjectIndexes;       // uint32_t[] - maps draw instance to GPUScene instance
		Ref<StorageBufferSet> m_SBSVisibleObjectIndexes;
		Ref<StorageBufferSet> m_SBSGPUSceneInstances;
		Ref<StorageBufferSet> m_SBSGPUMaterials;
		// Reflection probes and decals (SceneRendererProbes.cpp).
		Ref<StorageBufferSet> m_SBSReflectionProbes;
		Ref<StorageBufferSet> m_SBSDecals;
		void CreateProbeAndDecalBuffers();
		// Empty slots until a frame's probes are known; every probe pass needs them before Validate.
		template<typename TPass>
		void BindProbeInputs(Ref<TPass> pass)
		{
			pass->SetInput("ReflectionProbeList", m_SBSReflectionProbes);
			for (uint32_t i = 0; i < MaxReflectionProbes; i++)
			{
				pass->SetInput("u_ProbeRadiance", Renderer::GetBlackCubeTexture(), i);
				pass->SetInput("u_ProbeIrradiance", Renderer::GetBlackCubeTexture(), i);
			}
		}
		void UploadProbesAndDecals();
		Ref<StorageBufferSet> m_SBSMeshCullDrawData;
		Ref<StorageBufferSet> m_SBSIndirectDrawCommands;
		Ref<StorageBufferSet> m_SBSClusterAABBs; // per-cluster view-space AABB grid
		// Clustered light assignment outputs (parallel point/spot grids + packed
		// index lists, dynamically allocated via m_SBSClusterLightCounter).
		Ref<StorageBufferSet> m_SBSPointLightGrid;
		Ref<StorageBufferSet> m_SBSSpotLightGrid;
		Ref<StorageBufferSet> m_SBSPointLightIndexList;
		Ref<StorageBufferSet> m_SBSSpotLightIndexList;
		Ref<StorageBufferSet> m_SBSClusterLightCounter;

		// ── Directional shadow maps ─────────────────────────────────────────
		Ref<Image2D>     m_ShadowMapImage;
		std::array<Ref<RenderPass>, ShadowCascadeCount> m_ShadowMapPasses;
		Ref<RenderPass>  m_ShadowMapPass; // Alias for cascade 0, used for shared shadow texture binding
		Ref<Material>    m_ShadowPassMaterial;
		// Static shadow caching: static casters render into a cached depth array
		// only when the static set changes; per frame the cache is copied into the
		// live map and only dynamic casters render on top (no-clear passes).
		Ref<Image2D>     m_ShadowMapStaticCacheImage;
		std::array<Ref<RenderPass>, ShadowCascadeCount> m_ShadowMapStaticCachePasses;
		std::array<Ref<RenderPass>, ShadowCascadeCount> m_ShadowMapDynamicPasses;
		// Never begun: alpha-masked casters (MeshKey::AlphaMasked) switch to its alpha-tested pipeline
		// and sets inside whichever cascade pass is open.
		Ref<RenderPass>  m_ShadowMapMaskedPass;

		// ── Spot shadow atlas ───────────────────────────────────────────────
		Ref<Image2D>     m_SpotShadowMapImage;
		Ref<RenderPass>  m_SpotShadowMapPass;
		Ref<Image2D>     m_SpotShadowStaticCacheImage;
		Ref<RenderPass>  m_SpotShadowStaticCachePass;
		Ref<RenderPass>  m_SpotShadowDynamicPass;
		// The spot atlas's m_ShadowMapMaskedPass.
		Ref<RenderPass>  m_SpotShadowMaskedPass;
		Ref<Material>    m_SpotShadowPassMaterial;
		uint32_t         m_SpotShadowMapSize = 2048;
		uint32_t         m_SpotShadowAtlasGridSize = 1;
		uint32_t         m_SpotShadowTileSize = 2048;
		uint32_t         m_SpotShadowCount = 0;      // atlas tiles in use: spot lights + 6 per point light + area lights
		uint32_t         m_SpotShadowLightCount = 0; // spot lights with shadows
		ShadowAtlasDebugInfo m_ShadowAtlasDebugInfo;

		// ── Pre-depth pass ────────────────────────────────────────────────────
		Ref<Material> m_PreDepthMaterial;
		Ref<RenderPass> m_PreDepthPass;
		DepthVariants m_PreDepthVariants;
		// Opt-in, separately owned depth. The G-buffer and HZB keep their pixel-centre sample.
		uint32_t m_VisibilitySamples = 1;
		Ref<RenderPass> m_VisibilityDepthPass;
		DepthVariants m_VisibilityVariants;
		Ref<ComputePass> m_VisibilityResolve;
		Ref<Image2D> m_VisibilityOutput;
		// The G-buffer's and the shadow passes' meshlet pipelines. G-buffer: two-sided 1, mirrored 2.
		std::array<Ref<Pipeline>, 4> m_GeometryMeshletPipelines;
		Ref<RenderPass>  m_GeometryMeshletPass;
		// [spot][masked]
		std::array<std::array<Ref<RenderPass>, 2>, 2> m_ShadowMeshletPasses;

		// ── Tiled light culling ──────────────────────────────────────────────
		Ref<ComputePass> m_MeshCullingPass;

		// ── Skinning (R12) ───────────────────────────────────────────────────
		// Skinning.glsl: one dispatch per skinned proxy over its mesh's vertices, every proxy's palette and
		// output placed back to back in two per-frame buffers. A ComputePass per skinned mesh holds that
		// mesh's source and influence buffers; proxies sharing a mesh share it.
		struct SkinnedMeshFrame
		{
			Ref<MeshSource> Mesh;
			uint32_t VertexCount = 0;
			uint32_t PaletteBase = 0; // first matrix of the proxy's palette in the shared palette buffer
			uint32_t OutputBase = 0;  // first vertex of the proxy's output in the shared skinned-vertex buffer
		};
		struct SkinMeshPass
		{
			Ref<ComputePass> Pass;
			uint32_t LastUsedFrame = 0;
		};
		Ref<PipelineCompute> m_SkinningPipeline;
		Ref<StorageBufferSet> m_SBSSkinPalette;     // mat4[]: every skinned proxy's palette
		Ref<StorageBufferSet> m_SBSSkinnedVertices; // PackedVertex[]: every skinned proxy's copy (also a vertex buffer)
		std::vector<SkinnedMeshFrame> m_SkinnedMeshes; // this frame's skinned proxies, in submit order
		std::vector<glm::mat4> m_SkinPaletteData;      // this frame's palettes, back to back
		std::unordered_map<RenderPrimitiveID, uint32_t> m_SkinnedMeshIndex; // proxy -> its entry in m_SkinnedMeshes this frame
		uint32_t m_SkinnedVertexTotal = 0;
		std::unordered_map<const MeshSource*, SkinMeshPass> m_SkinMeshPasses;
		uint32_t m_SkinFrame = 0;
		// The same shader in early mode: frustum and LOD only, before the depth prepass, writing into
		// ObjectIndexes (its VisibleObjectIndexes binding is the ObjectIndexes buffer).
		Ref<ComputePass> m_MeshEarlyCullingPass;
		// ShadowCulling.glsl: per cascade and for the spot atlas, before the shadow passes; its output binding
		// is the ObjectIndexes buffer too.
		Ref<ComputePass> m_ShadowCullingPass;

		// Merged draws (EnableMergedDraws): MergeDraws.glsl rewrites the cull groups' indirect commands into
		// runs that draw different meshes from one geometry pool with one multi-draw per pipeline.
		struct MergedDrawEntry // mirrors MergeDraws.glsl
		{
			uint32_t SourceCommand = 0;
			uint32_t FirstIndexAdd = 0;
			uint32_t VertexOffsetAdd = 0;
			uint32_t FirstInstanceAdd = 0;
		};
		struct MergedBatch
		{
			uint32_t Variant = 0; // prepass and G-buffer: masked 1, two-sided 2, mirrored 4; shadows: masked 1, static caster 2
			uint32_t First = 0;   // in the merged commands
			uint32_t Count = 0;
		};
		struct MergedPass
		{
			std::vector<MergedBatch> Batches;
			uint32_t First = 0;
			uint32_t Count = 0;
		};
		enum : uint32_t { MergedPreDepth = 0, MergedGBuffer, MergedSpotShadow, MergedCascade0, MergedPassCount = MergedCascade0 + ShadowCascadeCount };
		struct PooledMesh
		{
			Ref<MeshSource> Source;
			Ref<VertexBuffer> Vertices;
			Ref<VertexBuffer> Attributes;
			Ref<IndexBuffer> Indices;
			uint32_t VertexBase = 0;
			uint32_t IndexBase = 0;
		};
		std::array<MergedPass, MergedPassCount> m_MergedPasses;
		std::vector<MergedDrawEntry> m_MergedEntries;
		std::array<std::vector<MergedDrawEntry>, 8> m_MergedVariantScratch;
		Ref<ComputePass> m_MergeDrawsPass;
		Ref<StorageBufferSet> m_SBSMergedDrawEntries;
		Ref<StorageBufferSet> m_SBSMergedDrawCommands;
		// One copy of every merged mesh's vertices, attributes and indices.
		std::unordered_map<const MeshSource*, PooledMesh> m_GeometryPool;
		std::vector<PooledMesh> m_PendingPoolCopies;
		Ref<VertexBuffer> m_PoolVertices;
		Ref<VertexBuffer> m_PoolAttributes;
		Ref<IndexBuffer> m_PoolIndices;
		void UpdateGeometryPool();
		void BuildMergedDraws();
		// Before the render pass that draws them: copies pooled meshes not yet copied, then writes the commands.
		void DispatchMergedDraws(uint32_t first, uint32_t count);
		void DrawMergedBatch(const MergedBatch& batch, uint32_t lightIndex);

		// GPU Animated Culling: SkinnedCulling.glsl tests each skinned draw against the camera, cascades and spot
		// atlas, and writes its depth and shadow commands and the mesh's skinning dispatch.
		struct SkinnedCullRecord
		{
			glm::vec4 Sphere{ 0.0f };
			uint32_t Mesh = 0;     // in m_SkinnedMeshes
			MeshKey Key{};         // its depth prepass bucket
			MeshKey ShadowKey{};
			bool Prepass = false;
			bool Shadow = false;
			bool Forced = false;   // selected: skinned even when unseen
		};
		std::vector<SkinnedCullRecord> m_SkinnedCullRecords;
		bool m_UseGPUSkinnedCulling = false; // this frame's skinned draws are culled on the GPU
		Ref<ComputePass> m_SkinnedCullingPass;
		Ref<StorageBufferSet> m_SBSSkinnedCullData;
		Ref<StorageBufferSet> m_SBSSkinnedDispatchArgs;
		struct SkinnedCullingConstants // SkinnedCulling.glsl's push constants
		{
			glm::mat4 ViewProjection{ 1.0f };
			uint32_t RecordBase = 0;
			uint32_t RecordCount = 0;
			uint32_t FrustumCullingEnabled = 0;
			uint32_t ShadowCullingEnabled = 0;
			uint32_t CascadeCount = 0;
			uint32_t SpotCount = 0;
		} m_SkinnedCullConstants;
		std::vector<glm::uvec4> m_SkinnedCullData; // this frame's planes and records
		// FlushDrawList: the skinned draws' indirect commands (appended to `commands`) and the cull's inputs.
		void BuildSkinnedCulling(std::vector<DrawIndexedIndirectCommand>& commands);
		Ref<ComputePass> m_ClusterBuildPass;        // builds m_SBSClusterAABBs
		bool m_PathTracerCompiling = false;         // pipelines are compiling on a worker: raster is shown until they are ready
		bool m_PathTracerUnavailable = false;       // shader failed to load: do not retry every frame
		Ref<RayTracingScene> m_RayTracingScene;
		Ref<TextureCube> m_EnvironmentLuminance, m_EnvironmentLuminanceSource;
		struct RayTracingInstanceInputs
		{
			uint64_t SceneGeneration = 0;
			uint64_t MaterialVersion = 0;
			uint64_t MaterialAssetRevision = 0;
			uint64_t MaterialTableRevision = 0;
			uint64_t AssetGeneration = 0;
			bool CollectCutouts = false;
			bool CollectMeshEmitters = false;

			bool operator==(const RayTracingInstanceInputs&) const = default;
		};
		Ref<RayTracingScene::InstanceSnapshot> m_FrameRayTracingInstances;
		RayTracingInstanceInputs m_RayTracingInstanceInputs;
		uint32_t m_RayTracingInstanceSceneFrame = 0;
		bool m_RayTracingInstancesSubmitted = false;
		std::array<Ref<RayTracingScene::InstanceSnapshot>, 3> m_RayTracingInstancePool;
		Ref<RayTracingScene::InstanceSnapshot> GetRayTracingInstances();
		Ref<ComputePass> m_PathTracePass;
		Ref<ComputePass> m_PathTraceCutoutPass;
		Ref<ComputePass> m_PathTraceCloudsPass;
		Ref<ComputePass> m_PathTraceCloudsCutoutPass;
		Ref<ComputePass> m_PathTraceSERPass;
		Ref<RefCounted> m_PathTraceReconstruction;
		Ref<RefCounted> m_PathTraceFast;
		Ref<StorageBuffer> m_PathTraceCache;
		bool m_PathTraceFastUnavailable = false;
		bool m_PathTraceCutoutUnavailable = false;
		bool m_PathTraceCloudsUnavailable = false;
		bool m_PathTraceCloudsCutoutUnavailable = false;
		bool m_PathTraceReconstructionUnavailable = false;
		bool m_PathTraceSERUnavailable = false;
		Ref<Image2D> m_PathTraceMomentsImage;
		bool EnsureReSTIRDI();
		bool EnsurePathTraceWavefront();
		Ref<ComputePass> m_PathTraceWavefrontPass;
		Ref<StorageBuffer> m_PTWStates, m_PTWKeys, m_PTWBins, m_PTWSorted;
		bool m_PathTraceWavefrontUnavailable = false;
		Ref<ComputePass> m_ReSTIRDIPasses[2];
		Ref<Image2D> m_ReSTIRResA[2], m_ReSTIRResB[2], m_ReSTIRGPos[2], m_ReSTIRGNormal[2], m_ReSTIRDirect;
		bool m_ReSTIRDIUnavailable = false;
		Ref<Image2D> m_PathTraceAccumImage;         // RGBA32F running mean
		Ref<Image2D> m_PathTraceImage;              // RGBA16F, copied into scene colour
		Ref<PathTraceLightBuffer> m_PathTraceLights;
		Ref<PackedPathTraceLights> m_AnalyticRayTracingLights, m_RayTracingLightsWithMesh;
		std::optional<size_t> m_LastChangedMeshEmitter;
		uint64_t m_MeshLightSnapshotID = 0;
		bool m_RayTracingLightsWithMeshValid = false;
		bool m_RayTracingPowerSampling = false;
		bool m_RayTracingLightsUsed = false;
		Ref<PackedPathTraceLights> GetRayTracingLights(const RayTracingScene::InstanceSnapshot* meshSnapshot = nullptr);
		Ref<LightmapData> m_Lightmap;
		using LightmapRectKey = std::pair<uint64_t, uint32_t>;
		struct LightmapRectKeyHasher
		{
			size_t operator()(const LightmapRectKey& key) const noexcept
			{
				const size_t seed = std::hash<uint64_t>{}(key.first);
				return seed ^ (std::hash<uint32_t>{}(key.second) + 0x9e3779b97f4a7c15ull + (seed << 6) + (seed >> 2));
			}
		};
		std::unordered_map<LightmapRectKey, glm::vec4, LightmapRectKeyHasher> m_LightmapRectLookup;
		Ref<StorageBuffer> m_GIProbes;              // grid header + SH probes (G-buffer pass input, written by the probe pass)
		Ref<ComputePass> m_GIProbePass;
		Ref<ComputePass> m_RTGITracePass;
		// Radiance cascades, RayTracing/RadianceCascades.cpp.
		bool EnsureRadianceCascades(uint32_t width, uint32_t height, uint32_t levels, uint32_t spacing);
		Ref<ComputePass> m_RCProbePass, m_RCLinkPass, m_RCTracePasses[2], m_RCResolvePass;
		Ref<Image2D> m_RCProbePos, m_RCProbeNormal, m_RCProbeLinks, m_RCCascades[2];
		bool m_RCUnavailable = false;
		bool EnsureRTGIReSTIR();
		void RTReflectionsPass();
		void RTShadowsPass();
		void RTCausticsPass();
		bool EnsureRTCaustics();
		Ref<ComputePass> m_RTCausticTrace;
		Ref<ComputePass> m_RTCausticResolve;
		Ref<Image2D> m_RTCausticFlux;
		Ref<Image2D> m_RTCausticResult;
		struct RTCausticBounds
		{
			glm::vec3 Centre{ 0.0f };
			float Radius = 0.0f;
			float DirectionalDistance = 0.0f;
		};
		std::optional<RTCausticBounds> m_RTCausticBounds;
		uint64_t m_RTCausticBoundsSnapshotID = 0;
		bool m_RTCausticHasRefraction = false;
		Ref<StorageImageClear> m_RTCausticClear;
		bool m_RTCausticsUnavailable = false;
		bool EnsureRTShadows();
		bool EnsureRTVisibilityFilter();
		uint32_t GetRTVisibilityFlags() const;
		static constexpr uint32_t k_RTFullDirectionalShadow = 1u;
		static constexpr uint32_t k_RTContactShadow = 2u;
		static constexpr uint32_t k_RTAmbientOcclusion = 4u;
		static constexpr uint32_t k_RTGIReplacesAmbient = 8u;
		static constexpr uint32_t k_GrassContactShadows = 16u; // in RendererData.RTShadows; DeferredLighting.glsl
		Ref<ComputePass> m_RTShadowPass;
		Ref<Image2D> m_RTShadowMask;
		Ref<StorageImageClear> m_RTShadowMaskClear;
		Ref<ComputePass> m_RTVisibilityFilter;
		Ref<Image2D> m_RTFilteredVisibility;
		bool m_RTShadowUnavailable = false;
		bool m_RTVisibilityFilterUnavailable = false;
		uint32_t m_RTShadowFrame = 0;
		// Screen-space reflections, unless ray-traced reflections replace them (they trace the same surfaces and would add on top of SSR).
		bool SSRActive() const;
		bool EnsureRTReflections();
		bool EnsureRTReflectionDenoiser();
		Ref<ComputePass> m_RTReflPass;
		Ref<Image2D> m_RTReflResult;
		Ref<ComputePass> m_RTReflDenoisePass;
		Ref<Image2D> m_RTReflDenoisedResult;
		bool m_RTReflUnavailable = false;
		bool m_RTReflDenoiseUnavailable = false;
		uint32_t m_RTReflFrame = 0;
		void ApplyRTTuning()
		{
			RayTracingScene::Tuning tuning;
			tuning.CompactBLAS = m_Options.RTCompactBLAS;
			tuning.RefitSkinned = m_Options.RTRefitSkinned;
			tuning.UpdateTLAS = m_Options.RTUpdateTLAS;
			RayTracingScene::SetTuning(tuning);
			for (const char* pass : { "RTBLASBuild", "RTBLASRefit", "RTTLASBuild", "RTTLASRefit" })
				GetOrCreatePassProfile(pass).GPUActive = true;
		}
		bool EnsureRTGIDenoiser();
		struct RTGINrdState;
		Ref<RTGINrdState> EnsureRTGINrd(uint32_t width, uint32_t height);
		Ref<RefCounted> m_RTGINrd;
		bool m_RTGINrdUnavailable = false;
		bool EnsureRTGIUpscale();
		Ref<ComputePass> m_RTGITemporalPasses[2];
		Ref<ComputePass> m_RTGIVarFilters[3];
		Ref<ComputePass> m_RTGIUpscalePass;
		bool m_RTGIUpscaleUnavailable = false;
		Ref<Image2D> m_TDHist0[2], m_TDHist1[2], m_TDNormal[2], m_TDDenoised, m_TDVarC, m_TDVarD;
		bool m_RTGIDenoiserUnavailable = false;
		Ref<ComputePass> m_RTGIReSTIRPasses[2];
		Ref<Image2D> m_RGSample[2], m_RGSampleNormal[2], m_RGRadiance[2], m_RGGPos[2], m_RGGNormal[2];
		bool m_RTGIReSTIRUnavailable = false;
		Ref<ComputePass> m_RTGIFilterPasses[3];
		Ref<Image2D> m_RTGIAccum, m_RTGIAlbedo, m_RTGINormal, m_RTGITempA, m_RTGITempB, m_RTGIResult;
		std::shared_ptr<RTGIState> m_RTGIState;
		bool m_RTGIBuiltinUnavailable = false;
		std::shared_ptr<RealtimeGIState> m_RealtimeGIState;
		bool m_RealtimeGIUnavailable = false;
		bool m_GIProbesActive = false;
		bool m_ClearGIProbes = false;
		Ref<StorageBuffer> m_LightmapRects;         // [0] atlas size, [1 + GPU-scene instance ID] rect (G-buffer pass input)
		Ref<StorageBuffer> m_LightmapAtlas;         // RGBA16F texels packed into uvec2 (G-buffer pass input)
		struct LightmapRectItem
		{
			uint32_t InstanceID;
			glm::vec4 Rect;
		};
		enum class LightmapRectState { Empty, Uploaded, NeedsUpload };
		std::vector<LightmapRectItem> m_LightmapRectItems;
		LightmapRectState m_LightmapRectState = LightmapRectState::Empty;
		uint32_t m_LightmapRectActiveBytes = 0;
		std::shared_ptr<LightmapBakeState> m_LightmapBake;
		Ref<ComputePass> m_LightmapBakePass;
		Ref<StorageBuffer> m_LightmapBakeTexels;
		Ref<StorageBuffer> m_LightmapBakeAccum;
		Ref<ComputePass> m_PathTraceDiffPass;
		Ref<Image2D> m_PathTraceDiffImage;          // RGBA16F heat map
		Ref<StorageBuffer> m_PathTraceDiffPartials; // per-workgroup sums copied to frame-slot readback
		std::shared_ptr<PathTraceState> m_PathTraceState; // render-thread accumulation state
		Ref<ComputePass> m_ClusterLightCullingPass; // assigns lights to clusters
		uint32_t         m_MeshCullDrawCount = 0;

		struct MippedTexture
		{
			Ref<Texture2D> Texture;
			std::vector<Ref<ImageView>> ImageViews;
		};

		// ── HZB / SSR prepasses ───────────────────────────────────────────────
		Ref<ComputePass> m_HierarchicalDepthPass;
		MippedTexture    m_HierarchicalDepthTexture;
		MippedTexture    m_HierarchicalFarDepthTexture;   // same pyramid keeping the farthest depth: what occlusion culling tests against
		std::vector<Ref<Material>> m_HZBFarMaterials;
		std::vector<Ref<Material>> m_HZBMaterials;

		Ref<ComputePass> m_PreIntegrationPass;
		MippedTexture    m_PreIntegrationVisibilityTexture;
		// Mip 0 of the visibility texture, cleared to fully visible every frame; rebuilt with the
		// texture's views.
		Ref<StorageImageClear> m_PreIntegrationVisibilityClear;
		std::vector<Ref<Material>> m_PreIntegrationMaterials;

		Ref<ComputePass> m_PreConvolutionComputePass;
		MippedTexture    m_PreConvolutedTexture;
		std::vector<Ref<Material>> m_PreConvolutionMaterials;

		// ── GTAO / AO ────────────────────────────────────────────────────────
		Ref<ComputePass> m_GTAOComputePass;
		Ref<ComputePass> m_GTAODenoisePass[2];
		Ref<Material>    m_GTAODenoiseMaterial[2];
		Ref<Image2D>     m_GTAOOutputImage;
		Ref<Image2D>     m_GTAODenoiseImage;
		Ref<Image2D>     m_GTAOFinalImage;
		Ref<Image2D>     m_GTAOEdgesOutputImage;
		glm::uvec3       m_GTAOWorkGroups{ 1 };
		glm::uvec3       m_GTAODenoiseWorkGroups{ 1 };

		Ref<RenderPass>  m_AOCompositePass;
		Ref<Material>    m_AOCompositeMaterial;
		Ref<RenderPass>  m_AODebugPass;
		Ref<Material>    m_AODebugMaterial;

		// Tracks the AO shader variant (__HZ_AO_METHOD) currently applied. Toggling
		// GTAO on recompiles AO-Composite/AO-Debug into a variant that newly declares
		// Camera/samplers/GTAO textures; the reload preserves inputs by name but can't
		// restore ones absent from the previous variant, so we must rebind + rebake
		// the full set once the new variant is live. See RebakeAOPassInputs().
		int  m_AppliedAOMethod = -1;
		int  m_AppliedGTAOBentNormals = -1;
		bool m_AOPassInputsDirty = false;

		// ── SSR ──────────────────────────────────────────────────────────────
		Ref<Image2D>     m_SSRImage;
		Ref<Image2D>     m_SSRFinalImage;
		Ref<ComputePass> m_SSRPass;
		Ref<RenderPass>  m_SSRCompositePass;
		Ref<Material>    m_SSRCompositeMaterial;
		glm::uvec3       m_SSRWorkGroups{ 1 };

		// ── Bloom (FFT convolution) ───────────────────────────────────────────
		// The 512x512 transform grid (R+G complex, B complex), the kernel spectrum in the same layout,
		// the resolved bloom the composite adds, and one material for the frame's dispatches and one
		// for the kernel's.
		static constexpr uint32_t BloomFFTSize = 512; // FFT_SIZE in BloomFFT.glsl
		Ref<ComputePass>     m_BloomFFTPass;
		Ref<Texture2D>       m_BloomFFTGrid[2];
		Ref<Texture2D>       m_BloomFFTKernel[2];
		Ref<Texture2D>       m_BloomTexture;
		Ref<Material>        m_BloomFFTMaterial;
		Ref<Material>        m_BloomFFTKernelMaterial;
		bool                 m_BloomFFTKernelReady = false;
		glm::vec4            m_BloomFFTKernelKey[2]{}; // the kernel settings it was built from
		Ref<Texture2D> m_BloomDirtTexture;

		// ── DOF ──────────────────────────────────────────────────────────────
		Ref<RenderPass> m_DOFPass;
		Ref<Material>   m_DOFMaterial;

		// SMAA - compute passes writing storage images, matching the GTAO/SSR pattern:
		// edge detection -> blending weights -> neighbourhood blending (-> T2x resolve).
		Ref<ComputePass> m_SMAAEdgeComputePass;
		// Weight calculation and neighbourhood blending are one dispatch: the blending
		// weights stay in shared memory instead of a full-screen intermediate target.
		Ref<ComputePass> m_SMAAWeightAndBlendComputePass;
		Ref<Image2D>     m_SMAAEdgesImage;         // RG8, storage
		Ref<Image2D>     m_SMAAOutputImage;        // RGBA8, storage
		// Precomputed lookup tables from the SMAA reference implementation. Null until the
		// vendored headers are present, in which case no SMAA resources are created at all
		// and the renderer reports SMAA unavailable rather than producing garbage.
		Ref<Texture2D>   m_SMAAAreaTexture;
		Ref<Texture2D>   m_SMAASearchTexture;
		glm::uvec3       m_SMAAWorkGroups{ 1 };

		// Spatial upscale (ResolveToOutput). Created on first use, so native resolution costs nothing.
		bool CreateUpscaleResources();
		Ref<RenderCommandBuffer> m_UpscaleCommandBuffer;
		Ref<ComputePass> m_UpscaleEASUPass;
		Ref<ComputePass> m_UpscaleRCASPass;
		Ref<Image2D>     m_UpscaleEASUImage;
		Ref<Image2D>     m_UpscaleImage;
		bool             m_UpscaleUnavailable = false;
		bool             m_UpscaledThisFrame = false;

		// ── Jump flood selected outline ──────────────────────────────────────
		Ref<RenderPass> m_JumpFloodInitPass;
		Ref<RenderPass> m_JumpFloodPasses[2];
		Ref<RenderPass> m_JumpFloodCompositePass;
		Ref<Material>   m_JumpFloodInitMaterial;
		Ref<Material>   m_JumpFloodPassMaterials[2];
		Ref<Material>   m_JumpFloodCompositeMaterial;

		// ── Geometry pass ─────────────────────────────────────────────────────
		Ref<Framebuffer> m_GeometryPassFramebuffer;     // GBuffer attachments
		Ref<GrassRenderer> m_Grass;
		Ref<Framebuffer> m_SceneColorFramebuffer;       // HDR scene color shared by deferred/forward lighting
		Ref<Pipeline>    m_GeometryPipeline;            // opaque GBuffer
		Ref<Pipeline>    m_GeometryTwoSidedPipeline;    // opaque GBuffer without culling (MeshKey::TwoSided)
		Ref<Pipeline>    m_TransparentGeometryPipeline; // transparent forward PBR
		Ref<Pipeline>    m_TransparentBackFacesPipeline; // the same, back faces only: a two-sided transparent's first draw
		// The four above with clockwise front faces, for mirrored instances (MeshKey::Mirrored): culling and
		// the two-sided shaders' gl_FrontFacing normal flip see the sides as authored.
		Ref<Pipeline>    m_GeometryMirroredPipeline;
		Ref<Pipeline>    m_GeometryTwoSidedMirroredPipeline;
		Ref<Pipeline>    m_TransparentMirroredPipeline;
		Ref<Pipeline>    m_TransparentBackFacesMirroredPipeline;
		Ref<Pipeline>    m_DeferredLightingPipeline;    // fullscreen deferred lighting
		Ref<RenderPass>  m_GeometryPass;                // opaque GBuffer
		Ref<RenderPass>  m_GeometryPassTransparent;     // transparent forward
		Ref<RenderPass>  m_DeferredLightingPass;        // fullscreen deferred lighting
		Ref<RenderPass>  m_AreaLightPass;               // fullscreen LTC area lights, added over deferred lighting
		Ref<Material>    m_AreaLightMaterial;
		bool EnsureRTAreaLightPass();
		Ref<RenderPass> m_RTAreaLightPass;
		Ref<Material> m_RTAreaLightMaterial;
		bool m_RTAreaLightUnavailable = false;

		// Particles (docs/PARTICLES_PLAN.md): one color-only pass per blend mode on scene color (the shader reads PreDepth for the
		// depth test and the soft edge), one shared quad, and one instance buffer per frame in flight.
		static constexpr uint32_t c_MaxParticlesPerFrame = 50000;
		static constexpr uint32_t c_MaxParticleTextures = 16;
		// GPU-driven systems: a region each (header, then ring records), written only where new. The buffers start
		// at this size and grow to the frame's need, 3 vec4 a slot, up to a million slots (about 100 MB).
		static constexpr uint32_t c_ParticleRecordVec4s = 4 * c_MaxParticlesPerFrame * 3;
		static constexpr uint32_t c_MaxParticleRecordVec4s = 3 * 1'000'000;
		uint32_t m_ParticleRecordCapacity = c_ParticleRecordVec4s;
		uint32_t m_ParticleRecordsNeeded = 0; // this frame, including the systems that did not fit
		void GrowParticleBuffers();
		struct ParticleUpload
		{
			uint32_t Base = 0;
			uint64_t Written = 0;
		};
		Ref<StorageBuffer> m_ParticleRecords;
		// ParticleSimulate.glsl: each slot's moving state, the sorted slot list and sort histograms of alpha systems.
		static constexpr uint32_t c_MaxSortedParticleSystems = 64;
		static constexpr uint32_t c_ParticleSortBuckets = 1024;
		Ref<StorageBuffer> m_ParticleState;
		Ref<StorageBuffer> m_ParticleSorted;
		Ref<StorageBuffer> m_ParticleHistogram;
		// A count, then the frame's Particles::Collider list (3D then 2D).
		static constexpr uint32_t c_MaxParticleColliders = 256;
		Ref<StorageBuffer> m_ParticleColliderBuffer;
		std::shared_ptr<const std::vector<Particles::Collider>> m_ParticleColliders;
		Ref<ComputePass> m_ParticleSimulatePass;
		Ref<ComputePass> m_ParticleRTInstancePass;
		bool m_ParticlesNeedCutout = false; // a textured mesh particle is traced: hits test its alpha
		uint32_t m_ParticleSortedCursor = 0;
		uint32_t m_ParticleSortedSystems = 0;
		void SimulateParticles();
		std::unordered_map<uint64_t, ParticleUpload> m_ParticleUploads; // by ring id, from the last pass
		uint32_t m_ParticleRecordCursor = 0;
		struct ParticleDraw
		{
			std::shared_ptr<const Particles::Ring> GPU;
			Particles::GPUHeader Header{};
			uint32_t RegionBase = 0;
			uint32_t SortBase = 0;
			uint32_t Histogram = 0xffffffffu; // its 1024 buckets; none: drawn in ring order
			int32_t TextureSlot = -1;
			Particles::Blend BlendMode = Particles::Blend::Alpha;
			Ref<Lux::MeshSource> MeshSource;
			std::vector<uint32_t> Submeshes;
			float Roughness = 0.6f;
			float Metalness = 0.0f;
			float SoftDistance = 0.5f;
			uint32_t FirstInstance = 0;
			uint32_t InstanceCount = 0;
			bool Overlay = false;
		};
		void DrawParticles(const Ref<RenderCommandBuffer>& commandBuffer, const Ref<RenderPass>& pass, const ParticleDraw& draw);
		std::array<Ref<RenderPass>, 3> m_ParticlePasses; // Alpha, Additive, Premultiplied
		Ref<RenderPass> m_ParticleMeshPass;              // mesh particles, into the G-buffer with depth
		std::array<Ref<RenderPass>, ShadowCascadeCount> m_ParticleShadowPasses; // mesh particles, over the sun's cascades
		bool m_ParticleShadowsDrawn = false;             // the cascades hold particles to be cleared next frame
		Ref<RenderPass> m_ParticleSpotShadowPass;        // mesh particles, over the spot and point light atlas
		bool m_ParticleSpotShadowsDrawn = false;         // the atlas holds particles to be cleared next frame
		Ref<Material> m_ParticleMeshMaterial;
		Ref<RenderPass> m_OverlayParticlePass;           // 2D systems, onto the composite target
		Ref<UniformBufferSet> m_UBSOverlayCamera;
		Ref<Material> m_ParticleMaterial;
		Ref<VertexBuffer> m_ParticleQuadVertices;
		Ref<IndexBuffer> m_ParticleQuadIndices;
		std::vector<Ref<VertexBuffer>> m_ParticleInstanceBuffers;
		std::vector<ParticleDraw> m_ParticleDraws;
		std::vector<Particles::Instance> m_ParticleInstances;
		std::vector<Ref<Texture2D>> m_ParticleTextures; // this frame's table, up to c_MaxParticleTextures
		uint32_t m_ParticlesDropped = 0;
		Ref<Material>    m_DeferredLightingMaterial;
		Ref<RenderPass>  m_GBufferDebugPass;
		Ref<Material>    m_GBufferDebugMaterial;
		std::vector<Ref<Texture2D>> m_GPUMaterialTextures;
		Ref<BindlessTextureTable> m_BindlessTextures;
		Scope<TextureStreamingCache> m_TextureStreamingCache;
		struct VirtualTextureFeedbackState;
		Ref<StorageBufferSet> m_SBSVirtualTextureFeedback;
		Ref<VirtualTextureFeedbackState> m_VirtualTextureFeedback;
		uint64_t m_TextureFeedbackSequence = 0;
		bool m_VirtualTextureFeedbackSupported = false;
		void PrepareVirtualTextureFeedback();
		void CopyVirtualTextureFeedback(uint64_t generation);
		uint32_t m_ResolvedTextureSlotCount = 0;

		// ── Selected / wireframe ──────────────────────────────────────────────
		Ref<RenderPass>  m_SelectedGeometryPass;
		Ref<Material>    m_SelectedGeometryMaterial;
		Ref<RenderPass>  m_GeometryWireframePass;
		Ref<RenderPass>  m_PhysicsColliderPass;
		Ref<RenderPass>  m_DebugCategoryFillPass;
		Ref<Material>    m_WireframeMaterial;

		// ── Skybox ────────────────────────────────────────────────────────────
		Ref<Pipeline>    m_SkyboxPipeline;
		Ref<Material>    m_SkyboxMaterial;
		Ref<RenderPass>  m_SkyboxPass;

		// ── Composite (tone-map + opacity) ────────────────────────────────────
		Ref<Framebuffer> m_CompositingFramebuffer;
		Ref<Material>    m_CompositeMaterial;
		Ref<RenderPass>  m_CompositePass;
		DebugViewMode    m_DebugViewMode = DebugViewMode::Final;

		// Latest histogram auto-exposure result (linear multiplier). Driven by the
		// auto-exposure passes; consumed when ExposureMode::Automatic is active.
		float            m_AutoExposure = 1.0f;
		bool             m_AutoExposureValid = false;

		// ── Histogram auto-exposure ───────────────────────────────────────────
		Ref<ComputePass> m_LuminanceHistogramPass;
		Ref<ComputePass> m_LuminanceAveragePass;
		Ref<StorageBufferSet> m_SBSLuminanceHistogram;   // 256-bin histogram (per-frame)
		Ref<StorageBufferSet> m_SBSExposureState;        // { adapted luminance, exposure }
		Ref<ComputePass> m_HeightFogPass;
		Ref<Image2D> m_HeightFogResult;
		bool m_HeightFogUnavailable = false;

		static constexpr uint32_t s_LuminanceHistogramBins = 256;
		static constexpr float s_AutoExposureMinLogLuminance = -10.0f; // log2 luminance for bin 1
		static constexpr float s_AutoExposureMaxLogLuminance = 2.0f;   // log2 luminance for bin 255

		// ── Editor grid ───────────────────────────────────────────────────────
		Ref<RenderPass>  m_GridRenderPass;
		Ref<Material>    m_GridMaterial;
		GridSettings     m_GridSettings;

		// ── Physics collider debug ────────────────────────────────────────────
		Ref<Material>    m_SimpleColliderMaterial;
		Ref<Material>    m_ComplexColliderMaterial;
		std::array<Ref<Material>, DebugCategoryPalette.size()> m_DebugCategoryMaterials;

		// ── Mesh passes ───────────────────────────────────────────────────────
		std::array<MeshPassState, MeshPassTypeCount> m_MeshPasses;
		std::unordered_map<MeshDrawCommandCacheKey, CachedStaticDrawCommand, MeshDrawCommandCacheKeyHasher> m_MeshDrawCommandCache;
		uint32_t m_MeshDrawCommandCacheFrame = 0;

		// GPUScene indirection for all submitted meshes this frame.
		std::unordered_map<MeshKey, TransformMapData, MeshKeyHasher>  m_MeshTransformMap;
		// ObjectIndices vectors of last frame's buckets, handed to this frame's new buckets so the
		// per-frame maps do not regrow their vectors from empty every frame.
		std::vector<std::vector<uint32_t>> m_ObjectIndexVectorPool;

		// Submit data per proxy, indexed by RenderPrimitiveID, for m_ProxySubmitCacheScene. The epoch
		// moves (dropping every entry) when the scene, any MaterialTable or any material asset changes.
		std::vector<ProxySubmitCacheEntry> m_ProxySubmitCache;
		const RenderScene* m_ProxySubmitCacheScene = nullptr;
		uint64_t m_ProxySubmitCacheEpoch = 1;
		uint64_t m_ProxySubmitCacheSceneGeneration = 0;
		uint64_t m_ProxySubmitCacheTableRevision = 0;
		uint64_t m_ProxySubmitCacheMaterialRevision = 0;
		PassSortKeys m_PassSortKeys;

		// Main-view cull groups (CanUseGPUCullGroups). Rebuilt during a submit only when the scene's
		// static meshes changed since the frame they were built for; otherwise kept ("frozen").
		std::unordered_map<MeshKey, CullGroup, MeshKeyHasher> m_CullGroups;
		bool m_UseGPUCullGroups = false;        // this frame (BeginScene)
		bool m_RequiresIndexedGeometry = false; // a submitted depth, opaque or shadow draw lacks meshlets
		bool m_CullGroupsFrozen = false;        // this frame keeps last frame's groups
		bool m_CullGroupsSubmitted = false;     // a render scene was submitted this frame
		bool m_CullGroupsValid = false;
		const RenderScene* m_CullGroupsScene = nullptr;
		uint64_t m_CullGroupsSceneGeneration = 0;
		uint32_t m_CullGroupsSceneFrame = 0;
		uint64_t m_CullGroupsSubmitEpoch = 0;
		uint32_t m_EarlyCullDrawCount = 0;

		// Shadow cull groups, rebuilt and kept with m_CullGroups. Static casters change set when a dynamic one
		// settles, so the groups are also rebuilt at m_NextStaticCasterFrame (a RenderScene frame index),
		// which every submit recomputes from the casters still moving or settling.
		std::unordered_map<MeshKey, ShadowCullGroup, MeshKeyHasher> m_ShadowCullGroups;
		uint32_t m_NextStaticCasterFrame = std::numeric_limits<uint32_t>::max();
		// By RenderPrimitiveID: 1 when the proxy is in a static shadow cull group. Moving one of these changes the
		// groups, so it rebuilds them; moving any other proxy keeps them.
		std::vector<uint8_t> m_ShadowCullGroupPrimitives;
		// By RenderPrimitiveID: whether the proxy's grouped draws were mirrored (MeshKey::Mirrored). A move
		// that changes it rebuilds the groups.
		enum class CullGroupMirroring : uint8_t { None, Unmirrored, Mirrored };
		std::vector<CullGroupMirroring> m_CullGroupPrimitiveMirroring;
		// Order-independent hash of the static casters: the static shadow caches re-render when it moves.
		uint64_t m_ShadowStaticCasterSetHash = 0;
		uint64_t m_LastShadowStaticCasterSetHash = 0;
		// This frame's shadow cull dispatch: its records and the frustum planes in m_SBSMeshCullDrawData.
		uint32_t m_ShadowCullDrawCount = 0;
		uint32_t m_DynamicShadowCullDrawCount = 0; // record prefix, retained to detect the last caster leaving
		bool m_ShadowCullDispatched = false; // statistics: the shadow cull ran this frame
		uint32_t m_ShadowCullRecordBase = 0;
		uint32_t m_ShadowCullFrustumBase = 0;
		// What the GPU shadow cull's LOD and tiny-caster tests read: the static caches re-render when it changes.
		struct ShadowCullCameraState
		{
			glm::vec3 CameraPosition{ 0.0f };
			float TinyCasterPixelsPerRadian = 0.0f;
			float LODDistanceScale = 0.0f;
			float MaxDrawDistance = 0.0f;
			bool LODEnabled = false;
			bool ShadowCullingEnabled = false;

			// Without the position: a cascade re-renders when the camera leaves its margin, and the spot
			// atlas when the camera has gone far enough to change LODs.
			bool operator==(const ShadowCullCameraState& other) const
			{
				return TinyCasterPixelsPerRadian == other.TinyCasterPixelsPerRadian && LODDistanceScale == other.LODDistanceScale
					&& MaxDrawDistance == other.MaxDrawDistance
					&& LODEnabled == other.LODEnabled && ShadowCullingEnabled == other.ShadowCullingEnabled;
			}
		};
		ShadowCullCameraState GetShadowCullCameraState() const;
		ShadowCullCameraState m_ShadowCullCameraState;
		bool m_ShadowCullCameraStateValid = false;
		glm::vec3 m_SpotShadowLODPosition{ 0.0f };
		glm::vec3 m_ShadowDrawDistancePosition{ 0.0f };
		bool m_ShadowCastersHaveDrawDistance = false; // some static group caster has its own
		std::vector<glm::vec4> m_ScratchShadowCullPlanes;
		std::vector<GPUSceneInstanceData>    m_TransientGPUSceneInstances;
		std::vector<GPUMaterialData>         m_TransientGPUMaterials;
		std::unordered_map<uint64_t, uint32_t> m_TransientGPUMaterialIndexByKey;
		std::vector<GPUTextureSlot> m_TransientGPUTextureSlots;
		std::unordered_map<GPUTextureSlot, GPUTextureIndex, GPUTextureSlotHasher> m_TransientGPUTextureIndexBySlot;
		GPUTextureIndex m_NextTransientGPUTextureIndex = 0;

		// Per-frame scratch buffers reused across frames (cleared, capacity retained)
		// so FlushDrawList does not reallocate them every frame.
		std::vector<uint32_t>                          m_ScratchObjectIndexData;
		std::vector<uint32_t>                          m_ScratchVisibleObjectIndexData;
		std::vector<MeshCullDrawData>                  m_ScratchMeshCullDrawData;
		std::vector<DrawIndexedIndirectCommand> m_ScratchIndirectDrawData;
		std::vector<GPUTextureSlot>                    m_ScratchTextureSlots;
		std::vector<GPUMaterialData>                   m_ScratchMaterialData;
		std::vector<GPUMaterialData>                   m_ScratchTransientMaterialData;

		// Render-thread-only scratch for RT_DrawStaticMesh push constants. RT_*
		// helpers execute serially inside render-command execution (only lambda
		// construction happens on the main thread), so no synchronization is needed.
		// Never touch this from the main thread.
		std::vector<uint8_t>                           m_RTPushConstantScratch;

		// Bindless texture resolve: slots waiting on streaming textures retry per
		// frame; everything else re-resolves only on table changes or the
		// periodic safety sweep (hot-reload coverage).
		std::vector<uint32_t> m_PendingTextureResolveSlots;
		std::vector<uint32_t> m_PendingTextureResolveScratch;
		uint32_t m_TextureResolveSweepCountdown = 0;
		uint32_t m_MissingTextureDescriptorCount = 0;

		// Dirty-range GPUScene uploads: each sync's dirty ranges replay once per
		// frame-in-flight buffer ("epochs"); full uploads run on scene switch /
		// instance-count growth (high-water tracked, which also covers buffer
		// resizes) and start above any realistic frames-in-flight count.
		struct GPUSceneRangeUploadEpoch
		{
			std::vector<GPUSceneDirtyRange> Ranges;
			uint32_t RemainingUploads = 0;
		};
		std::vector<GPUSceneRangeUploadEpoch> m_PendingGPUSceneRangeUploads;
		uint32_t    m_GPUSceneFullUploadsRemaining = 8;
		const void* m_LastGPUSceneKey = nullptr;
		uint32_t    m_LastGPUSceneInstanceCount = 0;
		uint32_t    m_GPUSceneMaxTotalInstancesSeen = 0;

		// Change tracking for the texture/material table scratches above: the copy
		// from the submitted scene is skipped when the same scene instance is
		// submitted with an unchanged version. Version sentinels start at max so
		// the first frame always copies.
		const void* m_ScratchTextureSceneKey = nullptr;
		uint64_t    m_ScratchTextureSceneVersion = std::numeric_limits<uint64_t>::max();
		uint32_t    m_ScratchPersistentTextureCount = 0;
		const void* m_ScratchMaterialSceneKey = nullptr;
		uint64_t    m_ScratchMaterialSceneVersion = std::numeric_limits<uint64_t>::max();

		// Shadow-specific transform tracking. Directional shadows are bucketed
		// per cascade; spot shadows keep one atlas-wide list because a caster can
		// affect any selected spot tile.
		struct ShadowTransformMapData
		{
			std::array<TransformMapData, ShadowCascadeCount> Cascades;
			TransformMapData Spot;
			StaticDrawCommand* ShadowCommand = nullptr; // as TransformMapData::PassCommands
		};
		std::unordered_map<MeshKey, ShadowTransformMapData, MeshKeyHasher> m_ShadowMeshTransformMap;
		ShadowTransformMapData& GetShadowTransformBucket(const MeshKey& key);
		// Whether a shadow bucket may draw in a target: a cull group's lists only a candidate count.
		static bool HasShadowCasterCandidates(const MeshKey& key, const TransformMapData& tmd);
		std::array<Frustum, ShadowCascadeCount> m_ShadowCascadeFrustums;
		std::array<Frustum, MaxShadowAtlasTiles> m_SpotShadowFrustums;
		uint32_t m_ShadowCascadeFrustumCount = 0;
		uint32_t m_SpotShadowFrustumCount = 0;

		struct FrameCullingStats
		{
			uint32_t SubmittedInstances = 0;
			uint32_t MainViewCulledInstances = 0;
			uint32_t ShadowCulledInstances = 0;
			uint32_t FullyCulledInstances = 0;
		} m_FrameCullingStats;

		// ── Viewport / frame state ────────────────────────────────────────────
		uint32_t m_OutputViewportWidth = 0;
		uint32_t m_OutputViewportHeight = 0;
		uint32_t m_ViewportWidth = 0;
		uint32_t m_ViewportHeight = 0;
		float    m_InvViewportWidth = 0.0f;
		float    m_InvViewportHeight = 0.0f;
		bool     m_NeedsResize = false;
		bool     m_Active = false;
		bool     m_ResourcesCreatedGPU = false;
		bool     m_ResourcesCreated = false;
		bool     m_HZBPrimed = false;
		glm::mat4 m_CurrentViewProjection = glm::mat4(1.0f); // unjittered
		glm::mat4 m_PreviousViewProjection = glm::mat4(1.0f); // unjittered
		glm::vec2 m_CurrentJitter = { 0.0f, 0.0f };  // clip-space sub-pixel offset this frame
		glm::vec2 m_PreviousJitter = { 0.0f, 0.0f };

		float m_LineWidth = 2.0f;
		float m_Opacity = 1.0f;
		float m_ScaleShadowCascadesToOrigin = 0.0f;
		float m_ShadowCascadeSplits[ShadowCascadeCount] = { 0.1f, 0.2f, 0.3f, 1.0f };
		bool  m_UseManualCascadeSplits = false;
		bool  m_ShadowCascadeCacheValid = false;
		bool  m_DirectionalShadowMapCacheValid = false;
		bool  m_DirectionalShadowMapNeedsRender = true;
		// One bit per cascade. Valid: its static caster depth exists for its current matrix.
		uint32_t m_StaticShadowValidCascades = 0;
		// Where that depth lives. With no dynamic casters the static casters render straight into the
		// shadow map and the cache layer goes stale; it is filled from the map the first frame dynamic
		// casters need it. MapStaticOnly: the map layer holds exactly the static depth.
		uint32_t m_StaticShadowCacheStaleCascades = 0;
		uint32_t m_ShadowMapStaticOnlyCascades = 0;
		// Compare restoring cached depth with drawing both sets in one pass during sustained motion.
		struct ShadowDrawTrial
		{
			uint32_t Frames = 0;
			float CachedMs = 0.0f;
			bool Combined = false;
		};
		ShadowDrawTrial m_ShadowDrawTrial;
		void UpdateShadowDrawTrial();
		uint32_t GetActiveShadowCascadeMask() const;
		bool AreStaticShadowCascadesValid() const;
		void InvalidateStaticShadowCascades(uint32_t cascadeMask = ~0u);
		bool  m_SpotShadowMapCacheValid = false;
		bool  m_SpotShadowMapNeedsRender = true;
		bool  m_StaticSpotShadowMapCacheValid = false;
		bool  m_StaticSpotShadowCacheImageStale = false;
		bool  m_SpotShadowMapHoldsStaticOnly = false;
		uint64_t m_LastStaticShadowCasterHash = 0;
		uint64_t m_LastDynamicShadowCasterHash = 0;
		uint64_t m_LastStaticSpotShadowCasterHash = 0;
		uint64_t m_LastDynamicSpotShadowCasterHash = 0;

		// Per-caster motion tracking (keyed by GPUScene row). A caster is static
		// once its transform is unchanged for StaticShadowCasterStableFrames
		// consecutive frames; transient instances are always dynamic.
		static constexpr uint32_t StaticShadowCasterStableFrames = 4;
		struct ShadowCasterMotionState
		{
			glm::vec4 TransformRows[3]{};
			uint32_t StableFrames = 0;
			uint32_t LastTouchedFrame = 0;
			bool Tracked = false;
		};
		// Indexed by GPUScene row (dense), so tracking a caster is an array access, not a hash lookup.
		std::vector<ShadowCasterMotionState> m_ShadowCasterMotion;
		uint32_t m_ShadowMotionFrameIndex = 0;
		uint64_t m_LastSpotShadowStateHash = 0;
		// The sphere each cascade's cached matrix covers.
		struct ShadowCascadeFit
		{
			glm::vec3 Center{ 0.0f };
			float Radius = 0.0f;
		};
		std::array<ShadowCascadeFit, ShadowCascadeCount> m_ShadowCascadeFits{};
		glm::vec3 m_CachedShadowLightDirection{ 0.0f, 1.0f, 0.0f }; // toward the light
		float m_CachedShadowFOV = 0.0f;
		float m_CachedShadowNear = 0.0f;
		float m_CachedShadowFar = 0.0f;
		float m_CachedMaxShadowDistance = 0.0f;
		float m_CachedShadowCascadeSplitLambda = 0.0f;
		float m_CachedShadowCascadeNearPlaneOffset = 0.0f;
		float m_CachedShadowCascadeFarPlaneOffset = 0.0f;
		float m_CachedScaleShadowCascadesToOrigin = 0.0f;
		float m_CachedShadowCascadeSplits[ShadowCascadeCount] = {};
		bool  m_CachedUseManualCascadeSplits = false;
		uint32_t m_CachedActiveShadowCascadeCount = 0;
		uint32_t m_CachedShadowMapResolution = 0;
		BloomSettings m_BloomSettings;
		DOFSettings m_DOFSettings;
		PostProcessSettings m_PostProcessSettings;
		SSROptionsUB m_SSROptions;

		SceneRendererOptions m_Options;
		std::vector<SceneRendererCloud> m_Clouds;
		CloudLayerSettings m_CloudLayer;
		Ref<CloudRenderer> m_CloudRenderer;
		const Ref<CloudRenderer> m_NoCloudRenderer;
		void UpdateClouds();
		bool CloudPassActive() const;
		void CloudsPass();
		void CloudShadowsPass();
		void CloudSkyMapPass();
		void BindTransparentCloudShadows(const CloudRenderer* clouds);
		Ref<StorageBufferSet> m_NoCloudBuffer;
		Ref<Image2D> m_NoCloudVolume;
		Ref<ComputePass> m_CloudShadowPass;
		Ref<ComputePass> m_CloudSkyPass;
		Ref<Image2D> m_CloudSkyImage;       // the clouds in every direction (CloudSkyMap.glslh)
		Ref<Image2D> m_CloudSkyDistance;    // the march shader's second output, unwritten for the sky map
		bool m_CloudSkyReady = false;       // usable this frame
		uint32_t m_CloudSkyAge = 0;         // frames since the map was created, for its refresh interval
		Ref<ComputePass> m_CloudDenoisePass;
		Ref<Image2D> m_CloudShadowImage;    // sunlight reaching each opaque surface through the clouds
		Ref<Image2D> m_CloudDenoisedImage;
		bool m_CloudsDrawn = false; // this frame, so height fog can end at the cloud

		static constexpr glm::uvec3 FogGrid{ 160, 88, 64 }; // FOG_GRID in VolumetricFog.glslh
		struct UBWater // mirrors WaterData in Water.glslh
		{
			glm::uvec4 Count{ 0u };
			glm::vec4 Settings{ 0.0f };
			GPUWaterBody Bodies[MaxWaterBodies];
			GPUWaterPatch Patches[MaxWaterPatches];
			glm::vec4 Ripples[MaxWaterRipples];
		};
		Ref<UniformBufferSet> m_UBSWater;
		uint32_t m_WaterCount = 0;
		bool m_WaterRayTraced = false;
		bool m_CameraUnderwater = false; // the air fog passes stay out of the water
		Ref<ComputePass> m_WaterRenderPass;
		Ref<Image2D> m_WaterResult, m_WaterSurfaceDepth, m_WaterSurfaceNormal;
		Ref<RenderPass> m_WaterDepthPass;
		Ref<Material> m_WaterDepthMaterial;
		Ref<Image2D> m_WaterDepthTarget;
		glm::uvec2 m_WaterDepthSize{ 0u };

		struct UBVolumetricFog // mirrors VolumetricFogData in VolumetricFog.glslh
		{
			glm::vec4 Medium, Albedo, Phase, Emissive, Grid, FarRange, Noise, Counts, Terrain, Map, Map2, SunMap, Aerial, Bolt, BoltColour;
		};
		Ref<UniformBufferSet> m_UBSVolumetricFog;
		Ref<Image2D> m_NoFogVolume; // bound to the forward shaders while the fog is off
		void BindForwardFog(Ref<RenderPass> pass);
		void BindForwardPasses();
		void BindFogClouds(Ref<ComputePass> pass);
		Ref<Image2D> m_FogMaterialA[2], m_FogShadow[2]; // this frame's and last frame's, by m_FogFrame & 1
		Ref<Image2D> m_FogMaterialB, m_FogScatter, m_FogIntegrated, m_FogResult;
		Ref<ComputePass> m_FogMaterialPass, m_FogScatterPass, m_FogIntegratePass, m_FogApplyPass;
		Ref<StorageBufferSet> m_SBSFogVolumes;
		static constexpr uint32_t FogSunMapSize = 256, FogTerrainSize = 512;
		static constexpr uint32_t FogSkyMapSize = 128;
		Ref<Image2D> m_FogSunMap, m_FogFar[2];
		Ref<Texture2D> m_FogTerrainTexture;
		uint64_t m_FogTerrainKey = 0;
		Ref<ComputePass> m_FogSunPass, m_FogFarPass, m_FogSkyPass;
		Ref<Image2D> m_FogSkyMap; // sky visibility over the terrain, redone when it changes
		bool m_FogSkyDirty = false;
		uint32_t m_FogFrame = 0;
		float m_FogTime = 0.0f;
		bool m_FogHistoryValid = false;
		bool m_FogUnavailable = false;
		Ref<ComputePass> m_CloudMarchPass;
		Ref<ComputePass> m_CloudCompositePass;
		// Rebuild over 4 frames (CloudReconstruct.glsl): this frame's rays, and last frame's image.
		Ref<ComputePass> m_CloudReconstructPass;
		Ref<Image2D> m_CloudRayImage, m_CloudRayDistanceImage, m_CloudHistoryImage;
		uint32_t m_CloudHistoryFrames = 0; // 0: there is no history yet
		Ref<Image2D> m_CloudColorImage;    // quarter resolution: radiance, transmittance
		Ref<Image2D> m_CloudDistanceImage; // quarter resolution: mean hit distance
		Ref<Image2D> m_CloudCompositeImage;
		Statistics           m_Statistics;
		std::vector<RenderCommandBuffer::TimerQueryReadback> m_GPUProfileReads;
		Ref<ClusterCounterReadback> m_ClusterCounterReadback = Ref<ClusterCounterReadback>::Create();
		bool m_ClusterOverflowWarned = false;
	};

} // namespace Lux

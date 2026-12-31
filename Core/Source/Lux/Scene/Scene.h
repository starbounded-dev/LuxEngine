// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Renderer/GrassTracks.h"
#include "Lux/Renderer/Wind.h"
#include "Entity.h"
#include "SceneAudioAcoustics.h"

#include "Lux/Asset/Asset.h"
#include "Lux/Audio/AudioListener.h"
#include "Lux/Audio/AudioZoneSystem.h"
#include "Lux/Audio/AudioGeometrySystem.h"
#include "Lux/Audio/AudioOcclusion.h"
#include "Lux/Audio/AudioSourcePlayback.h"
#include "Lux/Audio/PhysicsAudioSystem.h"
#include "Lux/Audio/MusicDirector.h"
#include "Lux/Audio/DialogueDirector.h"
#include "Lux/Physics/ContactPairTracker.h"
#include "Lux/Physics/SceneQueries.h"
#include "Lux/Core/Base.h"
#include "Lux/Core/Timestep.h"
#include "Lux/Core/UUID.h"
#include "Lux/Particles/ParticleSystem.h"
#include "Lux/Editor/EditorCamera.h"
#include "Lux/Renderer/Renderer2D.h"
#include "Lux/Renderer/PostProcessSettings.h"
#include "Lux/Renderer/Water/Water.h"
#include "Lux/Renderer/SceneEnvironment.h"

#include "Lux/Scripting/ScriptEntityStorage.hpp"
#include "Lux/Scripting/CSharpObject.h"

#include "entt/entt.hpp"

#include "Lux/UI/UIInput.h"

#include <glm/glm.hpp>
#include <functional>
#include <optional>
#include <unordered_set>

namespace Lux {

	class Terrain;

	class Entity;
	struct FiredAnimationEvent;
	struct SpriteRendererComponent;
	class Framebuffer;
	class Prefab;
	class PhysicsScene2D;
	class PhysicsScene;
	class RenderScene;
	class SceneRenderer;
	struct SceneRendererCamera;
	class AudioEventInstance;
	class Mesh;
	class StaticMesh;

	// Forward declare light structures (defined in SceneRenderer.h)
	struct LightEnvironment;
	struct DirectionalLight;
	struct PointLight;
	struct SpotLight;

	// Captured render state for one frame (defined in Renderer/FrameRenderPacket.h)
	struct FrameRenderPacket;
	class MeshSource;

	struct ScenePathTracingSettings
	{
		bool Enabled = false;
		uint32_t MaxBounces = 4;
		uint32_t TargetSamples = 256;
		bool RayReconstruction = false;
		float FireflyClamp = 64.0f;
		// PathTraceQuality tier (2 = High = the values above). Custom (5) when MaxBounces, TargetSamples and FireflyClamp are the scene's own.
		uint32_t Quality = 2;
		uint32_t ReconstructionMode = 0; // trace resolution: 0 native, 1 Quality, 2 Balanced, 3 Performance
		uint32_t ReconstructionSamples = 4; // light samples per traced pixel, 1 to 16

		bool operator==(const ScenePathTracingSettings&) const = default;
	};

	struct SceneRayTracedGISettings
	{
		bool Enabled = false;
		bool UseNRD = true; // falls back to the Lux denoiser when NRD.dll is not shipped (Dist, --no-nrd)
		bool RadianceCascades = false;

		bool operator==(const SceneRayTracedGISettings&) const = default;
	};

	// Ray tracing options of the Scene Renderer panel, saved with the scene. SceneRendererOptions inherits them.
	struct SceneRayTracingSettings
	{
		// Fast path tracing: each frame traces one pixel of every 4x4 block, samples follow their surfaces when the camera or the scene
		// moves, and a G-buffer guided filter hides the noise until a pixel has enough samples of its own. A still view converges to the
		// same image as with this off. Perspective cameras; debug, diff and the experimental modes trace every pixel.
		bool PathTracerFast = true;
		// The fast mode's first filter pass reads 12 pixels instead of 24: cheaper, a little more noise until a view settles.
		bool PathTracerFasterFilter = false;
		// ReSTIR DI: the path tracer takes its first-hit direct light from reservoir-resampled light samples (RayTracing: ReSTIRDI.glsl) instead of one fresh sample. Biased (1/M normalisation); off by default and for reference renders. Traces from pixel centres (no sub-pixel jitter).
		bool PathTracerReSTIRDI = false;
		// Pick the light for next-event estimation by its expected irradiance (RayTracing/PathTraceLights.h) instead of uniformly. Unbiased; fewer noisy pixels with many lights of different power.
		bool PathTracerPowerLightSampling = true;
		bool PathTracerSampleEmissiveMeshes = true;
		// Multiple importance sampling: weight next-event estimation against BSDF-sampled hits of the analytic area lights (power heuristic). Unbiased; far less noise on glossy surfaces under large lights.
		bool PathTracerMIS = true;
		// Adaptive sampling: once a pixel has 16 samples it stops tracing when the relative standard error of its mean luminance falls
		// below this (0 = off, every pixel gets every sample). Slightly biased by the stopping rule, so off by default and for reference renders.
		float PathTracerAdaptiveThreshold = 0.0f;
		// Ray sorting: bounce 1+ of every path runs with rays binned by direction (PathTraceWavefront.glsl) so neighbouring threads trace similar rays. Same image, only the work order changes; measured by the checks, off unless it is faster. No ReSTIR DI, adaptive sampling or heat map in this mode.
		bool PathTracerRaySort = false;
		bool PathTracerShaderExecutionReordering = false;
		// Clearcoat, sheen and anisotropy of the material rows in the path-traced BRDF (the formulas of PBR.glslh), so Diff views match the raster lobes.
		bool PathTracerLobes = true;
		// Transparent materials with transmission refract in the path tracer: smooth dielectric (Fresnel, Snell, total internal reflection) with Beer-Lambert absorption from the material's attenuation colour and distance. Shadow rays stay opaque.
		bool PathTracerGlass = true;
		// Subsurface materials (row Subsurface) random-walk part of their diffuse light through the closed mesh (mean free path 5 cm, albedo = subsurface colour, thickness 0..1 = how little goes through) instead of the raster lobe's wrap approximation.
		bool PathTracerSubsurface = true;
		// Global homogeneous fog in the path tracer (RayTracing: PathTraceCommon.glslh): extinction per metre (0 = off), scattering albedo, Henyey-Greenstein anisotropy g,
		// and an optional sphere (radius 0 = unbounded) around FogCenter. Raster direct lighting and ray-traced transport share its extinction.
		float PathTracerFogDensity = 0.0f;
		glm::vec3 PathTracerFogAlbedo{ 1.0f };
		float PathTracerFogAnisotropy = 0.0f;
		float PathTracerFogRadius = 0.0f;
		glm::vec3 PathTracerFogCenter{ 0.0f };
		uint32_t RTGIBounces = 1;
		// ReSTIR GI reuse for RTGI: pixels resample each other's indirect paths (previous frame, reprojected, plus neighbours) instead of using only their own path. Less noise per ray; biased (1/M normalisation, diffuse sample radiance), so opt-in.
		bool RTGIReuse = false;
		// Temporal blend: frames averaged into a pixel's estimate once the camera and scene hold still (the floor of the running-mean weight is 1 / this). 1 = no accumulation.
		uint32_t RTGIHistoryLength = 32;
		// Spatiotemporal denoiser for RTGI (SVGF-style, RayTracing/RTGI.cpp): reprojects the accumulated estimate instead of restarting it
		// when the camera moves, tracks the variance and filters with a variance-guided a-trous. RTGIHistoryLength is its maximum age.
		bool RTGIDenoiser = false;
		// Half-resolution tracing and temporal denoising with a depth/normal-guided full-resolution resolve.
		bool RTGIHalfResolution = false;
		// 2..6 cascades; each level reaches 4x further
		uint32_t RTGIRadianceCascadeLevels = 5;
		// pixels between level-0 probes, 2..32
		uint32_t RTGIRadianceCascadeSpacing = 8;
		// world-space length of the level-0 ray interval in metres; level i ends at range * 4^i
		float RTGIRadianceCascadeRange = 0.25f;
		// Ray-traced reflections (RayTracing/RTGI.cpp, RTReflections.glsl): smooth surfaces add the reflection of the ray-traced scene to the raster frame, from the raster depth and G-buffer. RT-only.
		bool EnableRTReflections = false;
		// surfaces rougher than this keep the raster reflection
		float RTReflectionRoughnessCutoff = 0.4f;
		uint32_t RTReflectionRays = 2;
		bool RTReflectionAdaptiveBudget = true;
		bool RTReflectionDenoiser = true;
		// A reflection ray that hits geometry replaces the raster environment reflection it would otherwise add to (no double count under a bright sky).
		bool RTReflectionReplaceEnvironment = true;
		// Ray-traced directional shadows (RayTracing/RTGI.cpp, RTShadows.glsl): deferred lighting reads a visibility mask traced from the raster depth/G-buffer instead of the cascade shadow maps. Soft by the light's angular radius. RT-only.
		bool EnableRTShadows = false;
		// the sun is about 0.27
		float RTShadowAngularRadiusDegrees = 0.5f;
		uint32_t RTShadowRays = 4;
		bool EnableRTTranslucentShadows = false;
		bool EnableRTCaustics = false;
		uint32_t RTCausticPhotons = 65536;
		bool EnableRTAreaLightShadows = false;
		uint32_t RTAreaShadowRays = 8;
		bool EnableRTContactShadows = false;
		float RTContactShadowDistance = 0.6f;
		bool EnableRTAmbientOcclusion = false;
		float RTAmbientOcclusionRadius = 1.0f;
		uint32_t RTAmbientOcclusionRays = 6;
		// Realtime GI: a probe volume updated by ray queries every frame (RayTracing/RealtimeGI.cpp), read as indirect diffuse.
		// RT-only and off by default. It stacks with lightmaps, so use one or the other.
		bool EnableRealtimeGI = false;
		uint32_t RealtimeGIRaysPerProbe = 64;
		// Probe auto placement: grid spacing in metres (0 = the fixed 16x8x16 grid over the scene bounds); the dimensions follow the scene size
		// (clamped to 2..64 per axis and 16384 probes) and probes found inside solid geometry are only refreshed now and then.
		float RealtimeGIProbeSpacing = 0.0f;
		bool RealtimeGIAdaptiveProbes = false;
		uint32_t RealtimeGIBounces = 2;

		bool operator==(const SceneRayTracingSettings&) const = default;

		// f(file key, member, min, max) for every field; bools ignore the range. A new field goes here too.
		template<typename F>
		static void ForEachField(F&& f)
		{
			f("PathTracerFast", &SceneRayTracingSettings::PathTracerFast, 0.0f, 1.0f);
			f("PathTracerFasterFilter", &SceneRayTracingSettings::PathTracerFasterFilter, 0.0f, 1.0f);
			f("PathTracerReSTIRDI", &SceneRayTracingSettings::PathTracerReSTIRDI, 0.0f, 1.0f);
			f("PathTracerPowerLightSampling", &SceneRayTracingSettings::PathTracerPowerLightSampling, 0.0f, 1.0f);
			f("PathTracerSampleEmissiveMeshes", &SceneRayTracingSettings::PathTracerSampleEmissiveMeshes, 0.0f, 1.0f);
			f("PathTracerMIS", &SceneRayTracingSettings::PathTracerMIS, 0.0f, 1.0f);
			f("PathTracerAdaptiveThreshold", &SceneRayTracingSettings::PathTracerAdaptiveThreshold, 0.0f, 0.5f);
			f("PathTracerRaySort", &SceneRayTracingSettings::PathTracerRaySort, 0.0f, 1.0f);
			f("PathTracerShaderExecutionReordering", &SceneRayTracingSettings::PathTracerShaderExecutionReordering, 0.0f, 1.0f);
			f("PathTracerLobes", &SceneRayTracingSettings::PathTracerLobes, 0.0f, 1.0f);
			f("PathTracerGlass", &SceneRayTracingSettings::PathTracerGlass, 0.0f, 1.0f);
			f("PathTracerSubsurface", &SceneRayTracingSettings::PathTracerSubsurface, 0.0f, 1.0f);
			f("PathTracerFogDensity", &SceneRayTracingSettings::PathTracerFogDensity, 0.0f, 10.0f);
			f("PathTracerFogAlbedo", &SceneRayTracingSettings::PathTracerFogAlbedo, 0.0f, 1.0f);
			f("PathTracerFogAnisotropy", &SceneRayTracingSettings::PathTracerFogAnisotropy, -0.95f, 0.95f);
			f("PathTracerFogRadius", &SceneRayTracingSettings::PathTracerFogRadius, 0.0f, 1000.0f);
			f("PathTracerFogCenter", &SceneRayTracingSettings::PathTracerFogCenter, -1000000000.0f, 1000000000.0f);
			f("RTGIBounces", &SceneRayTracingSettings::RTGIBounces, 1.0f, 4.0f);
			f("RTGIReuse", &SceneRayTracingSettings::RTGIReuse, 0.0f, 1.0f);
			f("RTGIHistoryLength", &SceneRayTracingSettings::RTGIHistoryLength, 1.0f, 256.0f);
			f("RTGIDenoiser", &SceneRayTracingSettings::RTGIDenoiser, 0.0f, 1.0f);
			f("RTGIHalfResolution", &SceneRayTracingSettings::RTGIHalfResolution, 0.0f, 1.0f);
			f("RTGIRadianceCascadeLevels", &SceneRayTracingSettings::RTGIRadianceCascadeLevels, 2.0f, 6.0f);
			f("RTGIRadianceCascadeSpacing", &SceneRayTracingSettings::RTGIRadianceCascadeSpacing, 2.0f, 32.0f);
			f("RTGIRadianceCascadeRange", &SceneRayTracingSettings::RTGIRadianceCascadeRange, 0.01f, 10.0f);
			f("EnableRTReflections", &SceneRayTracingSettings::EnableRTReflections, 0.0f, 1.0f);
			f("RTReflectionRoughnessCutoff", &SceneRayTracingSettings::RTReflectionRoughnessCutoff, 0.0f, 1.0f);
			f("RTReflectionRays", &SceneRayTracingSettings::RTReflectionRays, 1.0f, 16.0f);
			f("RTReflectionAdaptiveBudget", &SceneRayTracingSettings::RTReflectionAdaptiveBudget, 0.0f, 1.0f);
			f("RTReflectionDenoiser", &SceneRayTracingSettings::RTReflectionDenoiser, 0.0f, 1.0f);
			f("RTReflectionReplaceEnvironment", &SceneRayTracingSettings::RTReflectionReplaceEnvironment, 0.0f, 1.0f);
			f("EnableRTShadows", &SceneRayTracingSettings::EnableRTShadows, 0.0f, 1.0f);
			f("RTShadowAngularRadiusDegrees", &SceneRayTracingSettings::RTShadowAngularRadiusDegrees, 0.0f, 30.0f);
			f("RTShadowRays", &SceneRayTracingSettings::RTShadowRays, 1.0f, 64.0f);
			f("EnableRTTranslucentShadows", &SceneRayTracingSettings::EnableRTTranslucentShadows, 0.0f, 1.0f);
			f("EnableRTCaustics", &SceneRayTracingSettings::EnableRTCaustics, 0.0f, 1.0f);
			f("RTCausticPhotons", &SceneRayTracingSettings::RTCausticPhotons, 4096.0f, 262144.0f);
			f("EnableRTAreaLightShadows", &SceneRayTracingSettings::EnableRTAreaLightShadows, 0.0f, 1.0f);
			f("RTAreaShadowRays", &SceneRayTracingSettings::RTAreaShadowRays, 1.0f, 32.0f);
			f("EnableRTContactShadows", &SceneRayTracingSettings::EnableRTContactShadows, 0.0f, 1.0f);
			f("RTContactShadowDistance", &SceneRayTracingSettings::RTContactShadowDistance, 0.01f, 10.0f);
			f("EnableRTAmbientOcclusion", &SceneRayTracingSettings::EnableRTAmbientOcclusion, 0.0f, 1.0f);
			f("RTAmbientOcclusionRadius", &SceneRayTracingSettings::RTAmbientOcclusionRadius, 0.01f, 25.0f);
			f("RTAmbientOcclusionRays", &SceneRayTracingSettings::RTAmbientOcclusionRays, 1.0f, 16.0f);
			f("EnableRealtimeGI", &SceneRayTracingSettings::EnableRealtimeGI, 0.0f, 1.0f);
			f("RealtimeGIRaysPerProbe", &SceneRayTracingSettings::RealtimeGIRaysPerProbe, 8.0f, 128.0f);
			f("RealtimeGIProbeSpacing", &SceneRayTracingSettings::RealtimeGIProbeSpacing, 0.0f, 10.0f);
			f("RealtimeGIAdaptiveProbes", &SceneRayTracingSettings::RealtimeGIAdaptiveProbes, 0.0f, 1.0f);
			f("RealtimeGIBounces", &SceneRayTracingSettings::RealtimeGIBounces, 1.0f, 4.0f);
		}
	};

	class Scene : public Asset
	{
	public:
		Scene();
		~Scene();

		static Ref<Scene> Copy(Ref<Scene> other);

		static AssetType GetStaticType() { return AssetType::Scene; }
		virtual AssetType GetAssetType() const override { return GetStaticType(); }
		virtual AssetType GetType() const { return GetStaticType(); }

		const std::string& GetName() const { return m_Name; }

		// Scene-wide post-processing (exposure model, auto-exposure, grading, tonemap).
		// Authored once per scene and serialized with it; the spatial volume system that
		// used to blend these per-placement is gone. Bloom/DOF/exposure are additionally
		// overlaid from renderer state - see SceneRenderer::GetEffectivePostProcessSettings.
		PostProcessSettings& GetPostProcessSettings() { return m_PostProcessSettings; }
		const PostProcessSettings& GetPostProcessSettings() const { return m_PostProcessSettings; }
		void SetPostProcessSettings(const PostProcessSettings& settings) { m_PostProcessSettings = settings; }

		ScenePathTracingSettings& GetPathTracingSettings() { return m_PathTracingSettings; }
		const ScenePathTracingSettings& GetPathTracingSettings() const { return m_PathTracingSettings; }
		SceneRayTracedGISettings& GetRayTracedGISettings() { return m_RayTracedGISettings; }
		const SceneRayTracedGISettings& GetRayTracedGISettings() const { return m_RayTracedGISettings; }
		SceneRayTracingSettings& GetRayTracingSettings() { return m_RayTracingSettings; }
		const SceneRayTracingSettings& GetRayTracingSettings() const { return m_RayTracingSettings; }

		// The Sound Banks this scene loads before it starts playing and unloads when it stops.
		const std::vector<AssetHandle>& GetSoundBanks() const { return m_SoundBanks; }
		void SetSoundBanks(std::vector<AssetHandle> banks) { m_SoundBanks = std::move(banks); }
		void SetName(const std::string& name) { m_Name = name; }

		Entity CreateEntity(const std::string& name = std::string());
		Entity CreateChildEntity(Entity parent, const std::string& name = std::string());
		Entity CreateEntityWithID(UUID uuid, const std::string& name = std::string(), bool shouldSort = true);
		Entity CreateEntityWithUUID(UUID uuid, const std::string& name = std::string());
		void SubmitToDestroyEntity(Entity entity);
		void DestroyEntity(Entity entity, bool excludeChildren = false, bool first = true);
		void DestroyEntity(UUID entityID, bool excludeChildren = false, bool first = true);
		// Removes one entity without destroying its children or editing its parent's child list.
		// Only for restoring snapshots whose own Parent/Children data rewrites the hierarchy
		// (undo/redo); anywhere else it leaves dangling relationship handles.
		void DestroyEntityForRestore(Entity entity);

		// Puts on their entities the generated worlds that were still being built; `wait` blocks until all are.
		void FinishGeneratedWorlds(bool wait);
		void OnRuntimeStart();
		bool PlayFootstep(UUID entity, float speed, float weight = 75.0f, float probeDistance = 1.2f);
		void OnRuntimeStop();

		void OnSimulationStart();
		void OnSimulationStop();

		void OnUpdateRuntime(Timestep ts);
		void OnUpdateSimulation(Timestep ts);
		// The scene's own 2D renderer, for the editor while its scene renderer is not ready yet. Every other
		// 2D draw goes through the frame packet (SubmitRenderPacket).
		void RenderScene(EditorCamera& camera);
		void OnUpdateEditor(Timestep ts, EditorCamera& camera);
		void OnViewportResize(uint32_t width, uint32_t height);

		void SetTargetFramebuffer(Ref<Framebuffer> framebuffer);

		Entity DuplicateEntity(Entity entity);
		// DuplicateEntity for a running scene: the copy keeps the source's parent and gets its physics and scripts.
		Entity DuplicateRuntimeEntity(Entity entity);
		// The mouse in the game view's pixels, origin at the top left; (-1, -1) outside it.
		glm::vec2 GetViewMousePosition() const { return m_UIPointer.Present ? glm::vec2(m_UIPointer.Position.x, static_cast<float>(m_ViewportHeight) - m_UIPointer.Position.y) : glm::vec2(-1.0f); }
		Entity Instantiate(Ref<Prefab> prefab, const glm::vec3* translation = nullptr, const glm::vec3* rotation = nullptr, const glm::vec3* scale = nullptr);
		Entity InstantiateChild(Ref<Prefab> prefab, Entity parent, const glm::vec3* translation = nullptr, const glm::vec3* rotation = nullptr, const glm::vec3* scale = nullptr);
		Entity InstantiatePrefab(Ref<Prefab> prefab);

		// Makes destination's prefab-tracked components match source exactly: replaces/adds shared ones
		// and removes destination-only ones (component add/remove reconciliation). Cross-scene safe.
		// Backs prefab Revert-All (source = prefab entity) and Apply-All (source = scene instance).
		static void ReconcilePrefabComponents(Entity destination, Entity source);
		static UUID MapPrefabEntityReference(UUID target, Entity source, Entity destination);
		void RemapAudioListenerTargets(const std::unordered_map<UUID, UUID>& entityMap, bool clearExternal);
		const AudioListenerState* GetPrimaryAudioListener() const;
		DialogueDirector& GetDialogueDirector() { return m_Dialogue; }
		MusicDirector& GetMusicDirector() { return m_Music; }
		float GetAudioZoneWeight(UUID id) const { return m_AudioZones.GetWeight(id); }
		AudioZoneVolume GetAudioZoneVolume(Entity entity);
		// Wire lines of zone volumes and portal boxes, for debug drawing. Main thread.
		using AudioZoneLineVisitor = std::function<void(Entity entity, const glm::vec3& a, const glm::vec3& b, bool secondary)>;
		void ForEachAudioZoneLine(const std::function<bool(Entity)>& include, const AudioZoneLineVisitor& visit);
		// The low-frequency occlusion gain applied to a source's Occlusion parameter (1 = clear),
		// from Soundwave; 1 when the source is not being simulated.
		float GetAudioSourceOcclusion(UUID source) const;
		float GetAudioSourceReverbSend(UUID source) const;

		// After a prefab is edited, refresh this scene's instances of it: un-overridden instances
		// (identical to oldPrefab) adopt newPrefab's values; modified instances are left untouched.
		void PropagatePrefabEdits(AssetHandle prefabID, Ref<Scene> oldPrefab, Ref<Scene> newPrefab);

		// A line drawn by a script (C# Gizmos), main thread. It belongs to the update phase drawing it and
		// stays until that phase runs again: OnUpdate (and collision/trigger callbacks) redraw every
		// frame, OnFixedUpdate every physics step, so fixed-step lines hold still on frames without a
		// step. A duration > 0 keeps it that many seconds instead. Drawn in Play, not in Dist builds.
		void AddDebugLine(const glm::vec3& start, const glm::vec3& end, const glm::vec4& color, float duration, bool depthTest);

		// Prefab structure (backlog 3.10, Unity-style overrides). An instance follows its prefab's
		// hierarchy: children the prefab gained are added, children it lost are removed (instance-only
		// children under them move up), and re-parented children follow the prefab. What the user did to
		// the instance wins: an entity deleted or moved in the instance is recorded on the instance root
		// (RecordPrefabRemoval / RecordPrefabReparent, called by the editor before the edit) and left alone,
		// and children the user added are never touched. Returns true when the instance changed.
		// `baseline` is the prefab the instance last matched (the pre-edit prefab when saving one), used
		// to tell an untracked instance's own edits from the prefab's.
		bool SyncPrefabInstance(Entity instanceRoot, const Ref<Scene>& prefabScene, const Ref<Scene>& baseline = nullptr);
		// Every instance in this scene, against the prefab assets the AssetManager holds now (editor: on
		// scene open and before packing). Prefabs that are not assets here (the runtime) are skipped.
		void SyncAllPrefabInstances();
		// Instances placed before instances were linked carry PrefabID 0; links each to the prefab that
		// owns its EntityID. Returns how many entities it linked.
		uint32_t RelinkPrefabInstances(const std::vector<Ref<Prefab>>& prefabs);
		static void RecordPrefabRemoval(Entity entity);
		static void RecordPrefabReparent(Entity entity, Entity newParent);
		// The top of the prefab instance `entity` belongs to, or null.
		static Entity FindPrefabInstanceRoot(Entity entity);

		// This scene is a prefab variant sharing the base's entity UUIDs; after the base is edited,
		// each entity un-overridden vs oldBase adopts newBase's values (overridden entities kept).
		void AdoptPrefabBaseEdits(Ref<Scene> oldBase, Ref<Scene> newBase);

		Entity InstantiateMesh(Ref<Mesh> mesh);
		Entity InstantiateStaticMesh(Ref<StaticMesh> mesh);

		Entity FindEntityByName(std::string_view name);
		Entity GetEntityByUUID(UUID uuid) const;
		Entity GetEntityWithUUID(UUID uuid) const;
		Entity TryGetEntityWithUUID(UUID uuid) const;
		Entity TryGetEntityWithTag(const std::string& tag);
		glm::mat4 GetWorldSpaceTransformMatrix(Entity entity) const;

		// The scene's water bodies, the clock their waves run on, and the surface above or below a world xz position.
		WaterBodies GatherWater() const;
		float GetWaterTime() const;
		// The wind now: the first enabled WindComponent's settings over gusts that have drifted until this moment.
		const WindState& UpdateWind() const;
		std::optional<WaterSample> SampleWaterAt(const glm::vec2& xz) const { return SampleWater(GatherWater(), xz, GetWaterTime()); }
		// The entity a terrain chunk's render ID belongs to (GPU picking); 0 when it is not one.
		UUID FindTerrainChunkOwner(UUID renderID) const
		{
			const auto owner = m_TerrainChunkOwners.find((uint64_t)renderID);
			return owner != m_TerrainChunkOwners.end() ? owner->second : UUID(0);
		}
		TransformComponent GetWorldSpaceTransform(Entity entity) const;
		void ConvertToLocalSpace(Entity entity);
		void ConvertToWorldSpace(Entity entity);
		void ParentEntity(Entity entity, Entity parent);
		void UnparentEntity(Entity entity, bool convertToWorldSpace = true);
		std::vector<UUID> GetAllChildren(Entity entity) const;
		// True when the entity and every ancestor are Active (TagComponent::Active). Walks the parent
		// chain, so it is always current; the per-frame system loops use IsInactive() instead.
		bool IsEntityActiveInHierarchy(Entity entity) const;
		// Switches an entity (and so every descendant) on or off, as the inspector's checkbox does. The inactive set is
		// rebuilt at once, so systems that run later in the same frame already honour it. Main thread.
		void SetEntityActive(Entity entity, bool active);
		void CopyTo(Ref<Scene>& target);
		void SortEntities();

		Entity GetPrimaryCameraEntity();
		Entity GetMainCameraEntity() { return GetPrimaryCameraEntity(); }

		// The game clock C# `Time` reads (Play only). Scripts, physics and animation follow the scaled step;
		// audio and the accessibility overlay keep real time. Main thread.
		struct ScriptClock
		{
			float TimeScale = 1.0f;
			float Delta = 0.0f;          // scaled step of the last frame; 0 while paused
			float UnscaledDelta = 0.0f;
			double Elapsed = 0.0;        // scaled seconds, advanced only while the scene simulates
			double UnscaledElapsed = 0.0;
			uint64_t FrameCount = 0;
			bool InFixedStep = false;    // inside OnFixedUpdate, `Time.DeltaTime` is the fixed step
			float FixedDelta = 1.0f / 60.0f;
		};
		ScriptClock& GetClock() { return m_Clock; }
		const ScriptClock& GetClock() const { return m_Clock; }

		// ---- Scene loading from scripts (C# Scene.Load / LoadAdditive / Unload, Entity.Persistent) ----------------------
		// Replacing the running scene swaps the Scene object itself, so a script only asks: the layer that owns the
		// running scene (RuntimeLayer; EditorLayer in Play) takes the request at the start of the next frame, loads the
		// scene with LoadForPlay, calls HandOverTo and restarts. The last request of a frame wins.
		void RequestSceneLoad(AssetHandle scene) { m_RequestedScene = scene; }
		AssetHandle TakeSceneLoadRequest() { return std::exchange(m_RequestedScene, AssetHandle(0)); }
		// A fresh scene, ready to start: the player decodes it from the asset pack, the editor copies the asset so Play
		// never edits it. Null (logged) when it cannot be loaded.
		static Ref<Scene> LoadForPlay(AssetHandle handle);
		// Entities marked persistent survive a scene replacement, with their children, scripts and fields.
		void SetEntityPersistent(Entity entity, bool persistent);
		bool IsEntityPersistent(Entity entity) const;
		// Moves what outlives this scene into `next`, which has not started yet: the persistent entities (see above), the
		// game clock and the pause state. Call it before this->OnRuntimeStop(), which would destroy their scripts.
		void HandOverTo(Scene& next);
		// Merges a scene into this running one at the end of this frame's update (an instance of it can be loaded more than
		// once), and removes everything the scene added again. Entities start as a spawned prefab does.
		void RequestAdditiveScene(AssetHandle scene);
		void RequestUnloadAdditiveScene(AssetHandle scene);

		uint32_t GetViewportWidth() const { return m_ViewportWidth; }
		uint32_t GetViewportHeight() const { return m_ViewportHeight; }

		// Game UI input. The host sets the pointer each frame (screen pixels, origin bottom left, relative to the view the
		// UI is drawn in) and forwards typed characters; Update reads them and fills the events scripts read.
		void SetUIPointer(const UI::Pointer& pointer) { const float scroll = m_UIPointer.Scroll; m_UIPointer = pointer; m_UIPointer.Scroll += scroll; }
		void AddUITypedCharacter(char32_t character) { m_UITyped.push_back(character); }
		void AddUIScroll(float notches) { m_UIPointer.Scroll += notches; }
		// Off: the UI ignores the keyboard (navigation, editing, typed characters). The editor turns it off while the Game View is
		// not the focused panel, so typing in the inspector does not move a menu. A player never needs it.
		void SetUIKeyboardEnabled(bool enabled) { m_UIKeyboard = enabled; }
		const std::vector<UI::Event>& GetUIEvents() const { return m_UIEvents; }
		// An event a script made (UIWidgetComponent.Click): delivered with the next update's events.
		void QueueUIEvent(const UI::Event& event) { m_UIQueued.push_back(event); }
		UI::InteractionState& GetUIState() { return m_UIState; }

		bool IsRunning() const { return m_IsRunning; }
		bool IsPaused() const { return m_IsPaused; }
		// Whether this frame's update may overlap render submission: the project asks for it, rendering is
		// multi-threaded, and the scene is past its first update and not paused or stepping.
		bool CanUpdateOnSimulationThread() const;
		void SetPaused(bool paused) { m_IsPaused = paused; }
		void Step(int frames = 1);
		bool HasScripts() const;

		// ============================================================================
		// 3D Rendering Support
		// ============================================================================

		// Collect light data from DirectionalLightComponent, PointLightComponent and SpotLightComponent entities
		LightEnvironment CollectLightEnvironment() const;

		// Collect environment/skybox from the first SkyLightComponent entity.
		// Falls back to the renderer default environment when no explicit skylight is configured.
		Ref<Environment> CollectEnvironment(const LightEnvironment& lights, float& outIntensity, float& outLod, float& outRotation) const;
		Ref<Environment> GetDynamicSky(const glm::vec3& sunDirection, float turbidity, bool atmosphericSunlight = false) const;


		// Submit all StaticMeshComponent entities to the SceneRenderer
		// Optional predicate to determine if an entity is selected (for highlight rendering)
		void SubmitStaticMeshes(Ref<SceneRenderer> renderer,
			const std::function<bool(Entity)>& isSelected = nullptr) const;

		// Synchronize ECS renderable state into the persistent render-side scene used by editor-camera
		// views. The primary-camera path (BuildRenderPacketRuntime) syncs a mirror of its own: see
		// m_RuntimeRenderScene.
		Ref<::Lux::RenderScene> SyncRenderScene(const std::function<bool(Entity)>& isSelected = nullptr) const;

		// High-level 3D rendering method that orchestrates the full 3D pipeline:
		// - Sets up camera
		// - Collects and applies light environment
		// - Collects and applies skybox/IBL environment
		// - Submits all static meshes
		// Call this from EditorLayer to render 3D content
		void Render3D(const EditorCamera& camera, Ref<SceneRenderer> renderer,
			const std::function<bool(Entity)>& isSelected = nullptr);

		// Render 3D content using a runtime camera (for Play mode)
		void Render3DRuntime(Ref<SceneRenderer> renderer);

		// --- Frame render packet (decouples render submission from the live ECS) -----------------
		// Build* capture all renderer-relevant ECS state into a packet (read-only on the registry);
		// SubmitRenderPacket replays that packet to the SceneRenderer without touching the registry.
		// Build* read the ECS (non-const: EnTT owning groups reorder the registry); SubmitRenderPacket
		// only touches the packet + renderer and stays const.
		void BuildRenderPacketEditor(FrameRenderPacket& packet, const EditorCamera& camera,
			Ref<SceneRenderer> renderer, const std::function<bool(Entity)>& isSelected);
		bool BuildRenderPacketRuntime(FrameRenderPacket& packet, Ref<SceneRenderer> renderer);
		void SubmitRenderPacket(Ref<SceneRenderer> renderer, const FrameRenderPacket& packet) const;
		void CaptureDraw2D(FrameRenderPacket& packet);
		// Adds the entity holding the sky clouds, if the scene has none.
		void EnsureCloudLayer();
		// The enabled clouds; their shapes are generated once and kept while the parameters stay the same.
		void CaptureClouds(FrameRenderPacket& packet);
		// The 3D particle systems' particles (the packet's camera must be set), nearest system last.
		void CaptureParticles(FrameRenderPacket& packet);
		void UpdateUI(Timestep ts);
		// Advances every playing SpriteAnimatorComponent and shows the clip's frame on its sprite.
		void UpdateSpriteAnimators(Timestep ts);
		// Steps every particle system. In the editor (editorPreview) only the ones that ask for a preview step, and a system
		// that stops asking loses its particles.
		void UpdateParticles(Timestep ts, bool editorPreview);
		// The live particles of an entity's system; null until the first step.
		Particles::State* GetParticleState(Entity entity);
		// The same, made when it is not there yet (a script plays a system before the first step). Null without the component.
		Particles::State* GetOrCreateParticleState(Entity entity, bool emitting);
		// The entity whose system plays in the editor besides the ones with Preview In Editor on (the Particle Editor's selection); 0 for none.
		void SetParticlePreviewEntity(UUID entityID) { m_ParticlePreviewEntity = entityID; }
		// Where a sprite, circle or text entity sits in the 2D draw order (sorting layer, then order in layer);
		// higher draws later, on top. Other entities return 0. The editor uses it to pick the visible one.
		int64_t GetDrawOrder(Entity entity);
		// The unit quad a sprite is drawn on: its frame's size and pivot, and its flips.
		static glm::mat4 GetSpriteQuadTransform(const glm::mat4& world, const SpriteRendererComponent& sprite);
		void CaptureAudioZones(FrameRenderPacket& packet, const std::function<bool(Entity)>& isSelected);
		// Editor overlay: the bones of every selected skinned entity, parent to child, from the evaluated pose.
		void CaptureSkeletonLines(FrameRenderPacket& packet, const std::function<bool(Entity)>& isSelected);
		void CaptureColliderDebug(FrameRenderPacket& packet,
			Ref<SceneRenderer> renderer, const std::function<bool(Entity)>& isSelected);
		// Moves every entity attached to a bone (SkeletonComponent::State.Attachments) to that bone's world transform.
		// The running-scene updates call it; the golden capture calls it to check the follow-the-bone path.
		void ApplyBoneAttachments();
		// The editor's camera, so that a generated world grows its plants around it. None in the game.
		std::optional<glm::vec3> m_PlantViewPosition;
		void OnRenderEditor(Ref<SceneRenderer> renderer, const EditorCamera& camera, const std::function<bool(Entity)>& isSelected = nullptr);
		void OnRenderSimulation(Ref<SceneRenderer> renderer, const EditorCamera& camera, const std::function<bool(Entity)>& isSelected = nullptr);
		void OnRenderRuntime(Ref<SceneRenderer> renderer);
		// The same renders in two steps, for the simulation thread: the call reads the scene, the returned
		// function only reads what was captured. Empty when there is nothing to draw.
		std::function<void()> PrepareRenderRuntime(Ref<SceneRenderer> renderer);
		std::function<void()> PrepareRenderEditor(Ref<SceneRenderer> renderer, const EditorCamera& camera, const std::function<bool(Entity)>& isSelected = nullptr);
		std::unordered_set<AssetHandle> GetAssetList();

		// ============================================================================

		template<typename... Components>
		auto GetAllEntitiesWith()
		{
			return m_Registry.view<Components...>();
		}

		template<typename... Components>
		auto GetAllEntitiesWith() const
		{
			return m_Registry.view<const Components...>();
		}
	private:
		template<typename T>
		void OnComponentAdded(Entity entity, T& component);

		void OnPhysics2DStart();
		void OnPhysics2DStop();
		void OnPhysics3DStart();
		void OnPhysics3DStop();
		void OnAcousticsStart();
		void OnAcousticsStop();
		// Steps 3D physics at its fixed rate; with runScripts, C# OnFixedUpdate(fixedDt) runs before each step.
		void StepPhysics(Timestep ts, bool runScripts = false);
		void InvokeScriptFixedUpdate(float fixedTimestep);
		Ref<AudioEventInstance> GetOrCreateRuntimeEventInstance(Entity entity, const AudioSourceComponent& source, const glm::mat4& worldTransform, bool allowPlayOnAwake = true, float timestep = 0.0f);
		void ReleaseRuntimeAudio(Entity entity);
		void ReleaseAllRuntimeAudio();
		void SyncAudioListeners(float timestep);
		void UpdateAudioZones(float timestep, bool raytracedReverbValid);
		void SyncAudioGeometry();
		void UpdateAudioOcclusion(float timestep, const glm::vec3& listener);
		void UpdatePhysicsAudio(float timestep);
		AudioSurfaceSounds GetSurfaceSounds(Entity entity, AcousticMaterial& material) const;
		void CaptureAcousticMaterialDebug(FrameRenderPacket& packet) const;
		bool ResolveMeshColliderDebug(Entity entity, const MeshColliderComponent& collider, Ref<StaticMesh>& staticMesh, Ref<MeshSource>& meshSource, glm::mat4& transform) const;
	public:
		// One view of the 3D scene for a reflection probe capture: meshes, lights and sky only. It keeps
		// its own render-scene mirror, so the viewport's change tracking is left alone.
		void RenderProbeView(Ref<SceneRenderer> renderer, const SceneRendererCamera& camera);
	private:
		Ref<::Lux::RenderScene> m_ProbeRenderScene;
		struct CloudShapeCache
		{
			CloudShapeParams Params;
			std::shared_ptr<const std::vector<CloudEllipsoid>> Ellipsoids;
		};
		std::unordered_map<entt::entity, CloudShapeCache> m_CloudShapes;
		// Hands the render scene this frame's reflection probes and decals.
		void SyncProbesAndDecals(::Lux::RenderScene& renderScene) const;
		Ref<::Lux::RenderScene> SyncRenderSceneMirror(Ref<::Lux::RenderScene>& renderScene, const std::function<bool(Entity)>& isSelected) const;
		// One entity's prefab-tracked components, Active flag and script fields, with no parent or
		// PrefabComponent; `uuid` 0 makes a new one.
		Entity ClonePrefabEntity(Entity source, UUID uuid);
		// During Play: the script instance and OnCreate for one entity, as OnRuntimeStart does.
		void StartScriptInstance(Entity entity);
		// During Play or Simulate: physics bodies, character controllers and (Play) scripts for a hierarchy just
		// instantiated (the component hooks run before an entity's colliders exist, so physics waits).
		void StartSpawnedHierarchy(Entity root);
		bool m_SpawningPrefab = false;
		Entity CreatePrefabEntity(Entity entity, Entity parent, AssetHandle prefabID, const glm::vec3* translation = nullptr, const glm::vec3* rotation = nullptr, const glm::vec3* scale = nullptr);

		// Rebuilds m_InactiveEntities: every entity switched off by its own TagComponent::Active or by
		// an ancestor's. Called at each update and render-packet entry point; one pass over the tags,
		// and nothing more while every entity is active.
		void RefreshInactiveEntities() const;
		bool IsInactive(entt::entity entity) const { return !m_InactiveEntities.empty() && m_InactiveEntities.contains(entity); }

	private:
		entt::registry m_Registry;
		uint32_t m_ViewportWidth = 0, m_ViewportHeight = 0;

		UI::Pointer m_UIPointer;
		std::u32string m_UITyped;
		UI::InteractionState m_UIState;
		std::vector<UI::Event> m_UIEvents; // this frame's, replaced each update
		std::vector<UI::Event> m_UIQueued;
		bool m_UIKeyboard = true;
		float m_UIKeyHeld[8] = {};
		float m_UINavHeld[8] = { -1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f };

		PostProcessSettings m_PostProcessSettings;
		std::optional<glm::vec3> m_EditorViewPosition; // set while the editor camera is the view
		ScenePathTracingSettings m_PathTracingSettings;
		SceneRayTracedGISettings m_RayTracedGISettings;
		SceneRayTracingSettings m_RayTracingSettings;
		std::vector<AssetHandle> m_SoundBanks;

		bool m_IsRunning = false;
		bool m_IsPaused = false;
		int m_StepFrames = 0;
		ScriptClock m_Clock;

		// Floating, drag and current on dynamic rigid bodies, and the rings they leave; once per physics step.
		void ApplyWaterForces(const WaterBodies& water, float fixedTimestep);
		float m_WaterClock = 0.0f;
		mutable WindState m_Wind;
		mutable float m_WindClock = 0.0f;
		std::vector<glm::vec4> m_WaterRipples; // xz, start time, strength
		std::unordered_map<UUID, float> m_WaterRippleTimes;

		// Stamps what stands in the grass of `terrain` into its tracks (Renderer/GrassTracks.h).
		void StampGrass(const Terrain& terrain, const glm::mat4& transform) const;
		mutable Ref<GrassTracks> m_GrassTracks;
		mutable std::unordered_map<UUID, glm::vec2> m_GrassPushers; // where each was last, in the terrain's XZ

		bool AddScene(AssetHandle handle);
		void UnloadAddedScene(AssetHandle handle);
		AssetHandle m_RequestedScene = 0;
		bool m_HandedOver = false;   // HandOverTo ran: the game continues in another scene
		std::unordered_set<UUID> m_PersistentEntities;
		// The entities each additive load brought in, so Unload can take exactly those out.
		struct AdditiveScene
		{
			AssetHandle Scene = 0;
			std::vector<UUID> Entities;
		};
		std::vector<AdditiveScene> m_AdditiveScenes;

		Scope<PhysicsScene2D> m_PhysicsScene2D;
		Ref<PhysicsScene> m_PhysicsScene;

		Ref<Renderer2D> m_Renderer2D;
		mutable Ref<::Lux::RenderScene> m_RenderScene;
		// A mirror feeds exactly one SceneRenderer: its GPU rows upload as the delta between two
		// consecutive syncs, so a second renderer syncing the same mirror in the same frame would
		// miss every change the first sync already took. The editor renders the Scene View (editor
		// camera) and the Game View (primary camera) from one scene, hence the second mirror.
		mutable Ref<::Lux::RenderScene> m_RuntimeRenderScene;
		std::string m_Name = "Untitled";
		// The generated sky last shown, kept until its sun or haze changes. Environment::Sky holds what it was built from.
		mutable Ref<Environment> m_DynamicSkyEnvironment;

		std::unordered_map<UUID, entt::entity> m_EntityMap;
		std::vector<std::function<void()>> m_PostUpdateQueue;
		std::unordered_map<UUID, AudioSourcePlayback> m_RuntimeEventInstances;
		AudioListener::States m_RuntimeAudioListeners;
		AudioZoneSystem m_AudioZones;
		std::vector<AudioGeometryInput> m_AudioGeometryInputs;
		std::vector<AudioPortalInput> m_AudioPortalInputs;
		AudioOcclusion m_AudioOcclusion;
		SceneAudioAcoustics m_SceneAcoustics;
		std::unordered_map<UUID, float> m_AppliedAudioOcclusion; // Soundwave gains applied on main
		std::unordered_map<UUID, float> m_AppliedAudioReverbSend;
		std::vector<AudioOcclusion::Source> m_AudioOcclusionSources;
		std::vector<SceneQueryHit> m_AudioOcclusionHits;
		PhysicsAudioSystem m_PhysicsAudio;
		DialogueDirector m_Dialogue;
		MusicDirector m_Music;
		UUID m_MusicOwner = 0;
		Ref<AudioSurfaceTable> m_AudioSurfaceTable;
		std::vector<PhysicsContactEvent> m_PhysicsContactEvents;
		std::vector<PhysicsContactEvent> m_PhysicsContactEvents2D;
		// C# OnCollisionBegin/End (3D bodies and character controllers) and OnTriggerBegin/End.
		void DispatchCollisionEvents();
		void InvokeCollisionHook(UUID entity, UUID other, const char* method);
		// An animation event a playing clip fired: the entity's script (OnAnimationEvent) and its sound, if any.
		void DispatchAnimationEvent(Entity entity, const FiredAnimationEvent& event);
		std::vector<PhysicsContactEvent> m_CharacterContactEvents;
		ContactPairTracker m_ScriptContacts;

		struct ScriptDebugLine
		{
			glm::vec3 Start, End;
			glm::vec4 Color;
			bool OnTop = false;
			float Remaining = 0.0f;
		};
		std::vector<ScriptDebugLine> m_DebugLinesFrame, m_DebugLinesFixed, m_DebugLinesTimed;
		bool m_DrawingFixedStep = false;
		void CaptureScriptDebugLines(FrameRenderPacket& packet) const;
		ContactPairTracker m_ScriptTriggers;
		struct FootstepState
		{
			glm::vec3 Position{ 0.0f };
			float Distance = 0.0f;
			bool Initialized = false;
		};
		std::unordered_map<UUID, FootstepState> m_Footsteps;
		bool m_AudioZoneRaytracedValid = false;
		std::vector<AudioZoneInput> m_AudioZoneInputs;
		uint32_t m_AudioListenerWarnings = 0;

		// Per-entity C# script field values (serialized with the scene) and live instances.
		ScriptStorage m_ScriptStorage;
		std::unordered_map<UUID, CSharpObject> m_ScriptInstances;
		// Instances whose OnCreate has not run yet: the script or its entity was off at Play. OnCreate
		// runs on the first frame it is on, before its first OnUpdate.
		std::unordered_set<UUID> m_PendingScriptCreates;

		mutable std::unordered_set<entt::entity> m_InactiveEntities;
		// What SyncRenderSceneMirror last computed each static-mesh entity's world transform from, in sync order. An
		// entity whose local transform and parent's world matrix are bit-identical keeps its matrix instead of
		// rebuilding it; nothing is marked dirty by writers, so no change can be missed. Checked by value (entity ID
		// and inputs), so it stays correct when two render scenes sync this scene in turn.
		struct SyncTransformSnapshot
		{
			uint64_t EntityID = 0;
			glm::vec3 Translation{ 0.0f };
			glm::quat Rotation{ 1.0f, 0.0f, 0.0f, 0.0f };
			glm::vec3 Scale{ 1.0f };
			bool HasParent = false;
			glm::mat4 Parent{ 1.0f };
			glm::mat4 World{ 1.0f };
		};
		mutable std::vector<SyncTransformSnapshot> m_SyncTransformCache;
		mutable std::unordered_map<uint64_t, UUID> m_TerrainChunkOwners; // chunk render ID -> entity

		// Live particles per ParticleSystemComponent entity: runtime state, never serialized or copied.
		std::unordered_map<UUID, Particles::State> m_ParticleStates;
		// What particles bounce off this step: the 3D colliders first, then the 2D ones. Shared with the frame packet.
		std::shared_ptr<const std::vector<Particles::Collider>> m_ParticleColliders;
		uint32_t m_ParticleColliders3D = 0;
		bool IsParticleSystemNear(const ParticleSystemComponent& component, const glm::vec3& position) const;
		void GatherParticleColliders();
		UUID m_ParticlePreviewEntity = 0;
		// The camera of the last frame drawn (not of probe bakes), for draw distances.
		glm::vec3 m_ViewPosition{ 0.0f };
		bool m_HasViewPosition = false;

	public:
		ScriptStorage& GetScriptStorage() { return m_ScriptStorage; }
		const ScriptStorage& GetScriptStorage() const { return m_ScriptStorage; }

		// Defined out-of-line (PhysicsScene need not be complete in this header).
		Ref<PhysicsScene> GetPhysicsScene() const;
		// The Box2D world while the scene plays or simulates, otherwise null.
		PhysicsScene2D* GetPhysicsScene2D() const { return m_PhysicsScene2D.get(); }

		// The acoustic tag an entity's geometry uses: its AudioSurfaceComponent, else its mesh
		// collider's tag, else Default. The one rule for geometry, surface sounds and debug views.
		AcousticMaterial ResolveAcousticMaterial(Entity entity) const;
		int32_t GetRenderMaterialAcousticTag(Entity entity, const MeshColliderComponent& collider) const;
		// Last engine occlusion paths per source, for editor overlays. Main thread, read-only.
		const AudioOcclusion& GetAudioOcclusion() const { return m_AudioOcclusion; }
		const AudioAcoustics& GetAudioAcoustics() const { return m_SceneAcoustics.GetKernel(); }

		// The live voice playing for an entity, or null when it has none. Editor tooling only -
		// gameplay drives sources through the component, not by reaching in here.
		AudioSourcePlayback* GetAudioSourcePlayback(UUID entityID);
		size_t GetCulledAudioSourceCount() const;
		bool IsAudioSourceCulled(UUID entityID) const;
		Ref<AudioEventInstance> GetRuntimeEventInstance(UUID entityID) const;

	private:
		friend class Entity;
		friend class SceneAudioAcoustics;
		friend class SceneSerializer;
		friend class SceneHierarchyPanel;
	};

}

#include "EntityTemplates.h"

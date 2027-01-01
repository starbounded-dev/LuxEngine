// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Audio/DialogueTable.h"
#include "Lux/Audio/AudioAccessibilitySettings.h"
#include "Lux/Audio/AudioPerformanceSettings.h"
#include "Lux/Audio/AudioMixerSettings.h"
#include "Lux/Audio/AudioOcclusionSettings.h"

#include "Lux/Audio/AudioZoneSettings.h"

#include <filesystem>
#include <array>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "Lux/Asset/AssetManager/EditorAssetManager.h"
#include "Lux/Asset/AssetManager/RuntimeAssetManager.h"
#include "Lux/Core/Base.h"
#include "Lux/Core/InputActions.h"
#include "Lux/Audio/AudioBankManifest.h"
#include "Lux/Audio/AcousticMaterial.h"
#include "Lux/Core/Ref.h"
#include "Lux/Renderer/RendererTypes.h"
#include "Lux/Serialization/Obfuscation.h"

#include <glm/glm.hpp>

namespace Lux
{
	enum class PhysicsAPIType : uint8_t
	{
		Box2D = 0,
		Jolt = 1
	};

	// What a new project starts as. 2D opens the editor in the XY view with a 2D template; everything
	// else is shared, so a 2D project can still use any 3D feature.
	enum class ProjectType : uint8_t
	{
		Project3D = 0,
		Project2D = 1
	};

	enum class PhysicsCaptureMethod : uint8_t
	{
		LiveDebug = 0,
		CaptureToFile = 1
	};

	enum class RuntimeExportTarget : uint8_t
	{
		Debug = 0,
		Release = 1,
		Dist = 2
	};

	const char* RuntimeExportTargetToString(RuntimeExportTarget target);
	RuntimeExportTarget RuntimeExportTargetFromString(std::string_view value);

	struct ProjectAudioSettings
	{
		double FileStreamingDurationThreshold = 1.0;

		// Populated only from the binary runtime package, never from editor YAML.
		AudioBankManifest RuntimeBanks;
		// Runtime package only: each Sound's and Sound Bank's path relative to Assets, without its
		// extension and '/'-separated ("Audio/Sounds/Fart"), so scripts can name them by path.
		std::map<std::string, AssetHandle> AudioAssetPaths;
		AssetHandle SurfaceTable = 0;
		DialogueSettings Dialogue;
		AudioAccessibilityConfig Accessibility;
		AudioPerformanceSettings Performance;
		AudioDesktopProfile Windows, Linux;
		AcousticMaterialSettings AcousticMaterials;
		AudioZoneReverbMode ZoneReverbMode = AudioZoneReverbMode::Layered;
		AudioOcclusionSettings Occlusion;
		// The project's buses, effects, reverb return, snapshots and VCAs (View > Audio Mixer).
		AudioMixerSettings Mixer;
	};

	// Draw order for 2D renderers: layers are drawn back to front in list order. ID 0 is "Default"
	// and always exists; the ID, not the position, is what a component stores, so reordering or
	// renaming a layer keeps every sprite on it.
	struct ProjectSortingLayer
	{
		uint32_t ID = 0;
		std::string Name;

		bool operator==(const ProjectSortingLayer&) const = default;
	};

	struct ProjectPhysicsLayer
	{
		std::string Name;
		bool CollidesWithSelf = true;
		std::vector<std::string> CollidesWith;
	};

	struct ProjectPhysicsSettings
	{
		float FixedTimestep = 1.0f / 60.0f;
		glm::vec3 Gravity = { 0.0f, -9.81f, 0.0f };
		uint32_t PositionSolverIterations = 8;
		uint32_t VelocitySolverIterations = 2;
		uint32_t MaxBodies = 1000;
		bool CaptureOnPlay = true;
		PhysicsCaptureMethod CaptureMethod = PhysicsCaptureMethod::LiveDebug;
		std::vector<ProjectPhysicsLayer> Layers;
	};

	struct ProjectSceneRendererSettings
	{
		uint32_t QualityPreset = 1; // Lux::QualityPreset
		// One Lux::QualityPreset per Lux::QualityCategory. A label only: the values below are what
		// load. Custom (5), the default and what a project saved before the categories gets, means
		// the values are the project's own.
		static constexpr uint32_t QualityCategoryCount = 8;
		std::array<uint32_t, QualityCategoryCount> QualityCategories = { 5, 5, 5, 5, 5, 5, 5, 5 };
		uint32_t CloudMaxSteps = 64;
		uint32_t CloudOctaves = 4;
		uint32_t CloudLightVolumeSize = 20;
		uint32_t CloudPathTraceMaxScatters = 64;
		float CloudDrawDistance = 60000.0f;   // metres
		float CloudDetailDistance = 20000.0f; // metres
		bool CloudSkyReflections = true;
		bool CloudSkyLightShading = true;
		bool CloudReconstruction = false;
		bool EnableFrustumCulling = true;
		bool EnableOcclusionCulling = true;
		bool EnableGPUDrivenRendering = true;
		bool EnableMeshLODs = true;
		bool LODCrossFade = true;
		float MeshLODDistanceScale = 1.0f;
		float MaxDrawDistance = 0.0f; // 0 = unlimited
		bool SkinnedMeshLODs = false;
		bool CompactMeshIndices = false;      // 16-bit index buffers for meshes that fit
		bool EnableVariableRateShading = true;
		bool EnableMeshShaders = false;
		bool EnableAsyncCompute = true;
		bool EnableMergedDraws = false;       // one multi-draw across meshes (shared geometry pool)
		bool EnableGPUAnimatedCulling = false;
		bool EnableGPUPicking = false;        // editor: a click reads the object ID buffer
		bool EnableGPU2DParticles = false;    // 2D particle systems simulate and draw on the GPU
		bool EnableGTAO = true;
		bool GTAOBentNormals = false;
		int GTAODenoisePasses = 3;
		// XeGTAO sample counts. Serialized like every other resolved quality value,
		// because the tier in the project file is only a label on load.
		uint32_t GTAOSliceCount = 9;
		uint32_t GTAOStepsPerSlice = 3;
		bool GTAOVisibilityBitmask = false;
		float GTAOThickness = 0.5f;
		uint32_t GTAONoisePasses = 1;
		bool EnableSSR = true;
		bool EnableJumpFlood = true;
		uint32_t RenderScaleMode = 0; // SceneRendererOptions::RenderResolutionScaleMode
		// Used when RenderScaleMode is Custom: 0.5 to 2, above 1 is supersampling.
		float CustomRenderScale = 1.0f;
		// Sharpening after the upscale, when rendering below the output size: 0 to 1.
		float UpscaleSharpness = 0.5f;
		// Only used when RenderScaleMode is FixedResolution.
		uint32_t FixedRenderWidth = 1920;
		uint32_t FixedRenderHeight = 1080;
		float DynamicResolutionMinScale = 0.5f;
		float DynamicResolutionMaxScale = 1.0f;
		float DynamicResolutionTargetGPUTime = 16.67f;
		float TextureMipBias = 0.0f;
		bool EnableDistanceMipBias = false;
		float DistanceMipBiasStart = 50.0f;
		float DistanceMipBiasEnd = 250.0f;
		float DistanceMipBiasMax = 2.0f;
		float OcclusionDepthBias = 0.003f;
		float OcclusionBoundsScale = 1.15f;
		uint32_t GTAOResolutionScale = 2; // SceneRendererOptions::EffectResolutionScale
		uint32_t SSRQuality = 1; // SceneRendererOptions::SSRQualityPreset
		uint32_t SSRResolutionScale = 2; // SceneRendererOptions::EffectResolutionScale

		// Antialiasing. SMAA needs the vendored lookup tables (Core/vendor/smaa) to be
		// present; without them these load but the renderer reports SMAA unavailable.
		// Rasterize extra coverage samples while keeping deferred lighting at one sample.
		// Unsupported values and old projects use the single-sample path.
		static constexpr uint32_t SanitizeMSAASamples(uint32_t samples)
		{
			return samples == 2 || samples == 4 || samples == 8 ? samples : 1;
		}
		uint32_t MSAASamples = 1;
		bool EnableSMAA = false;
		float SMAAThreshold = 0.1f;
		float SMAALocalContrastAdaptationFactor = 2.0f;

		bool SoftShadows = true;
		bool EnableShadowCulling = true;
		float MaxShadowDistance = 200.0f;
		float ShadowFade = 25.0f;
		uint32_t ActiveShadowCascadeCount = 3;
		float ShadowCascadeSplitLambda = 0.82f;
		float ShadowCascadeNearPlaneOffset = 0.0f;
		float ShadowCascadeFarPlaneOffset = 50.0f;
		float ShadowCascadeTransitionFade = 1.0f;
		uint32_t ShadowFilterMode = 2; // SceneRendererOptions::ShadowFilterMode::Hybrid
		uint32_t DirectionalPCSSCascadeCount = 1;
		uint32_t ShadowBlockerSamples = 16; // PCSS taps, 1..SceneRenderer::ShadowKernelSize
		uint32_t ShadowFilterSamples = 24;
		float ShadowPCFRadiusTexels = 1.25f;
		float SpotShadowPCFRadiusTexels = 1.5f;
		uint32_t ShadowResolution = 1; // SceneRendererOptions::ShadowResolutionTier (Tier_2K)

		bool BloomEnabled = true;
		uint32_t BloomResolutionScale = 2; // SceneRendererOptions::EffectResolutionScale
		float BloomThreshold = 1.0f;
		float BloomKnee = 0.1f;
		float BloomUpsampleScale = 1.0f;
		float BloomIntensity = 1.0f;
		float BloomDirtIntensity = 1.0f;
		uint32_t BloomStreakCount = 6;
		float BloomStreakLength = 1.0f;
		float BloomStreakIntensity = 1.0f;
		float BloomStreakRotation = 11.5f;
		float BloomHaloIntensity = 1.0f;
		float BloomChromaticSpread = 0.08f;

		bool DOFEnabled = false;
		uint32_t DOFResolutionScale = 1; // SceneRendererOptions::EffectResolutionScale
		float DOFFocusDistance = 0.0f;
		float DOFBlurSize = 1.0f;

		bool SSRHalfRes = true;
		int SSRMaxSteps = 70;
		float SSRBrightness = 1.0f;
		float SSRDepthTolerance = 0.8f;

		bool operator==(const ProjectSceneRendererSettings&) const = default;
	};

	struct ProjectRuntimeExportSettings
	{
		std::string GameName;
		// Shown in the exported executable's file properties (Windows). Up to four dot-separated numbers.
		std::string Version = "1.0.0";
		uint32_t WindowWidth = 1920;
		uint32_t WindowHeight = 1080;
		bool Fullscreen = false;
		bool VSync = true;
		std::filesystem::path IconPath;
		AssetHandle IconHandle = 0;
		// Optional image shown while the game starts (Windows). An Assets-relative path.
		std::filesystem::path SplashPath;
		RuntimeExportTarget TargetConfig = RuntimeExportTarget::Release;
	};

	// Obfuscation of what the game ships (docs/OBFUSCATION_PLAN.md): not encryption, the key travels with the game.
	struct ProjectObfuscationSettings
	{
		// Scramble the asset pack, the exported shader pack and the runtime project file.
		bool Exports = false;
		// 64 hex digits, generated by the first obfuscated export and kept so every export of the project uses
		// the same key. Anyone holding the project folder can read it, which is inherent.
		std::string Key;

		std::optional<Obfuscation::Key> ParsedKey() const { return Obfuscation::Key::FromHex(Key); }
		// The key to scramble an export with; none unless Exports is on and a key exists.
		std::optional<Obfuscation::Key> ExportKey() const { return Exports ? ParsedKey() : std::nullopt; }
		bool operator==(const ProjectObfuscationSettings&) const = default;
	};

	struct ProjectConfig
	{
		std::string Name = "Untitled";
		ProjectType Type = ProjectType::Project3D;
		std::vector<ProjectSortingLayer> SortingLayers = { { 0, "Default" } };

		std::string StartScene;
		AssetHandle StartSceneHandle = 0;

		std::filesystem::path AssetDirectory = "Assets";
		std::filesystem::path AssetRegistryPath = "Assets/AssetRegistry.lzr";
		std::filesystem::path AudioCommandsRegistryPath = "AudioCommandsRegistry.lzr";
		std::filesystem::path MeshPath = "Meshes";
		std::filesystem::path MeshSourcePath = "Meshes/Source";
		std::filesystem::path AnimationPath = "Animation";
		std::filesystem::path ScriptModulePath = "Scripts/Binaries/App.dll";
		std::string DefaultNamespace = "Untitled";
		bool AutomaticallyReloadAssembly = true;
		bool EnableAutoSave = true; // recovery copies under Cache/Autosave
		// Run the game update on its own thread while the renderer draws the previous one (Scene::CanUpdateOnSimulationThread).
		bool EnableSimulationThread = false;
		int AutoSaveIntervalSeconds = 300;
		PhysicsAPIType CurrentPhysicsAPI = PhysicsAPIType::Jolt;

		std::string ProjectFileName;
		std::filesystem::path ProjectDirectory;

		std::vector<InputAction> InputActionList;

		ProjectAudioSettings Audio;
		ProjectPhysicsSettings Physics;
		ProjectSceneRendererSettings SceneRenderer;
		ProjectRuntimeExportSettings RuntimeExport;
		ProjectObfuscationSettings Obfuscation;

		// Exported games: unused meshes and textures are unloaded past this many MB and reloaded on demand. 0: off.
		uint32_t AssetStreamingBudgetMB = 0;
	};

	class Project : public RefCounted
	{
	public:
		const std::filesystem::path& GetProjectDirectory() const { return m_ProjectDirectory; }
		const std::filesystem::path& GetProjectFilePath() const { return m_ProjectFilePath; }

		std::filesystem::path GetAssetDirectory() const
		{
			return GetProjectDirectory() / m_Config.AssetDirectory;
		}

		std::filesystem::path GetAssetRegistryPath() const
		{
			if (m_Config.AssetRegistryPath.is_absolute())
				return m_Config.AssetRegistryPath;

			return GetProjectDirectory() / m_Config.AssetRegistryPath;
		}

		std::filesystem::path GetAssetFileSystemPath(const std::filesystem::path& path) const
		{
			return GetAssetDirectory() / path;
		}

		std::filesystem::path GetAssetAbsolutePath(const std::filesystem::path& path) const;

		std::filesystem::path GetAudioCommandsRegistryPath() const
		{
			return GetAssetDirectory() / m_Config.AudioCommandsRegistryPath;
		}

		// Native desktop builds select their host OS profile; runtime exports flatten its settings.
		const AudioDesktopProfile& GetAudioDesktopProfile() const
		{
#ifdef LUX_PLATFORM_WINDOWS
			return m_Config.Audio.Windows;
#else
			return m_Config.Audio.Linux;
#endif
		}
		const AudioPerformanceSettings& GetAudioPerformance() const
		{
			const auto& profile = GetAudioDesktopProfile();
			return profile.Enabled ? profile.Performance : m_Config.Audio.Performance;
		}

		std::filesystem::path GetMeshPath() const
		{
			return GetAssetDirectory() / m_Config.MeshPath;
		}

		std::filesystem::path GetMeshSourcePath() const
		{
			return GetAssetDirectory() / m_Config.MeshSourcePath;
		}

		std::filesystem::path GetAnimationPath() const
		{
			return GetAssetDirectory() / m_Config.AnimationPath;
		}

		std::filesystem::path GetScriptModuleFilePath() const
		{
			return GetAssetDirectory() / m_Config.ScriptModulePath;
		}

		std::filesystem::path GetScriptModulePath() const
		{
			return GetScriptModuleFilePath().parent_path();
		}

		std::filesystem::path GetScriptProjectPath() const
		{
			return GetAssetDirectory() / "Scripts" / (m_Config.Name + ".csproj");
		}

		std::filesystem::path GetCacheDirectory() const
		{
			return GetProjectDirectory() / "Cache";
		}

		static const std::filesystem::path& GetActiveProjectDirectory()
		{
			LUX_CORE_ASSERT(s_ActiveProject);
			return s_ActiveProject->GetProjectDirectory();
		}

		static std::filesystem::path GetActiveAssetDirectory()
		{
			LUX_CORE_ASSERT(s_ActiveProject);
			return s_ActiveProject->GetAssetDirectory();
		}

		static std::filesystem::path GetActiveAssetRegistryPath()
		{
			LUX_CORE_ASSERT(s_ActiveProject);
			return s_ActiveProject->GetAssetRegistryPath();
		}

		static const std::string& GetProjectName()
		{
			LUX_CORE_ASSERT(s_ActiveProject);
			return s_ActiveProject->GetConfig().Name;
		}

		static std::filesystem::path GetActiveAudioCommandsRegistryPath()
		{
			LUX_CORE_ASSERT(s_ActiveProject);
			return s_ActiveProject->GetAudioCommandsRegistryPath();
		}

		static std::filesystem::path GetActiveMeshPath()
		{
			LUX_CORE_ASSERT(s_ActiveProject);
			return s_ActiveProject->GetMeshPath();
		}

		static std::filesystem::path GetActiveMeshSourcePath()
		{
			LUX_CORE_ASSERT(s_ActiveProject);
			return s_ActiveProject->GetMeshSourcePath();
		}

		static std::filesystem::path GetActiveAnimationPath()
		{
			LUX_CORE_ASSERT(s_ActiveProject);
			return s_ActiveProject->GetAnimationPath();
		}

		static std::filesystem::path GetActiveScriptModuleFilePath()
		{
			LUX_CORE_ASSERT(s_ActiveProject);
			return s_ActiveProject->GetScriptModuleFilePath();
		}

		static std::filesystem::path GetActiveScriptProjectPath()
		{
			LUX_CORE_ASSERT(s_ActiveProject);
			return s_ActiveProject->GetScriptProjectPath();
		}

		static std::filesystem::path GetActiveCacheDirectory()
		{
			LUX_CORE_ASSERT(s_ActiveProject);
			return s_ActiveProject->GetCacheDirectory();
		}

		static std::filesystem::path GetActiveAssetFileSystemPath(const std::filesystem::path& path)
		{
			LUX_CORE_ASSERT(s_ActiveProject);
			return s_ActiveProject->GetAssetFileSystemPath(path);
		}

		ProjectConfig& GetConfig() { return m_Config; }
		const ProjectConfig& GetConfig() const { return m_Config; }

		// Position of a sorting layer in the draw order (0 = drawn first). An unknown ID, such as a
		// deleted layer, draws with "Default".
		uint32_t GetSortingLayerRank(uint32_t layerID) const
		{
			uint32_t defaultRank = 0;
			for (uint32_t rank = 0; rank < m_Config.SortingLayers.size(); rank++)
			{
				if (m_Config.SortingLayers[rank].ID == layerID)
					return rank;
				if (m_Config.SortingLayers[rank].ID == 0)
					defaultRank = rank;
			}
			return defaultRank;
		}

		static Ref<Project> GetActive() { return s_ActiveProject; }
		static Ref<AssetManagerBase> GetAssetManager() { return s_AssetManager; }
		static Ref<RuntimeAssetManager> GetRuntimeAssetManager() { return s_AssetManager.As<RuntimeAssetManager>(); }
		static Ref<EditorAssetManager> GetEditorAssetManager() { return s_AssetManager.As<EditorAssetManager>(); }

		static void SetActive(Ref<Project> project);
		static void SetActiveRuntime(Ref<Project> project, Ref<AssetPack> assetPack);
		void ReloadScriptEngine();

		static Ref<Project> New();
		static Ref<Project> Load(const std::filesystem::path& path);
		static Ref<Project> LoadRuntime(const std::filesystem::path& path, Ref<AssetPack> assetPack);
		static bool SaveActive(const std::filesystem::path& path);

	private:
		void OnSerialized();
		void OnDeserialized();

	private:
		ProjectConfig m_Config;
		std::filesystem::path m_ProjectDirectory;
		std::filesystem::path m_ProjectFilePath;

		inline static Ref<Project> s_ActiveProject;
		inline static Ref<AssetManagerBase> s_AssetManager;

		friend class ProjectSerializer;
		friend class ProjectSettingsWindow;
	};
}

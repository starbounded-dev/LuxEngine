// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "EditorLayer.h"
#include "Tools/ImportSettingsSelfTest.h"
#include "Tools/TextureLibrary.h" // HttpGet and the JSON reader
#include "Tools/TracyViewer.h"
#include "ProcessUsage.h"
#include "EditorChrome.h"
#include "Lux/Renderer/SceneProbes.h"
#include "Lux/ImGui/ImGuiScaling.h"
#include "Panels/PropertiesPanel.h"
#include "Panels/SceneViewPanel.h"
#include "RuntimeExportUtils.h"
#include "RuntimeExportBranding.h"
#include "ProjectTemplate.h"
#include "ScriptTemplate.h"

#include "Lux/Scene/SceneSerializer.h"
#include "Lux/Scene/SceneTemplates.h"
#include "Lux/Audio/AudioValidation.h"
#include "Lux/Editor/EditorDocs.h"
#include "Lux/Editor/EditorStack.h"
#include "Lux/Editor/SelectionManager.h"
#include "Lux/Core/Application.h"
#include "Lux/Core/Version.h"
#include "Lux/Scripting/ScriptEngine.h"
#include "Lux/Scripting/ScriptBuilder.h"
#include "UpdateNotice.h"
#include "Lux/Editor/FontAwesome.h"
#include "Lux/Renderer/Renderer.h"
#include "Lux/Renderer/SceneRenderer.h"
#include "Lux/Renderer/ShaderPack.h"
#include "Lux/Renderer/MaterialGraph/MaterialGraphRegistry.h"
#include "Lux/Serialization/AssetPack.h"
#include "Lux/Project/ProjectSerializer.h"
#include "Lux/Social/DiscordSocial.h"

#include "Lux/Utilities/FileSystem.h"

#include <charconv>
#include <cmath>
#include <cstring>
#include <format>
#include <fstream>

#include "Lux/Asset/AssetManager.h"
#include "Lux/Asset/AssetImporter.h"
#include "Lux/Core/Math/AABB.h"
#include "Lux/Core/Math/Ray.h"
#include "Lux/Renderer/Mesh.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <imgui/imgui.h>
#include "imgui/imgui_internal.h"
#include <GLFW/glfw3.h>
#include "ImGuizmo.h"
#include "Lux/Debug/Profiler.h"
#include "Lux/Editor/EditorResources.h"
#include "Lux/ImGui/ImGuiFonts.h"
#include "Lux/ImGui/ImGuiLayer.h"
#include "Lux/ImGui/ImGuiUtilities.h"
#include "Lux/ImGui/ImGuiCore.h"
#include "Lux/Utilities/CommandLineParser.h"
#include "Lux/Utilities/FileDialogs.h"
#include "Lux/Utilities/StringUtils.h"
#include "Lux/Math/Math.h"
#include "Panels/TextEditorPanel.h"
#include "Panels/ContentBrowserPanel.h"
#include "Panels/SceneRendererPanel.h"
#include "Panels/TextureLibraryPanel.h"
#include "Panels/RendererDebuggerPanel.h"
#include "Panels/AudioDebugPanel.h"
#include "Panels/CloudDebugPanel.h"
#include "Panels/EnvironmentPanel.h"
#include "Panels/GameViewPanel.h"
#include "Lux/Renderer/UI/Font.h"
#include "Lux/Renderer/DebugPalette.h"
#include "Lux/Renderer/RHI/RHIDevice.h"
#include "Lux/Physics/PhysicsScene.h"
#include "Panels/ProfilerPanel.h"
#include "Panels/HelpPanel.h"
#include "Panels/UndoHistoryPanel.h"
#include "Panels/NodeCanvas/NodeCanvasPanel.h"
#include "Panels/SoundEditor/SoundEditorPanel.h"
#include "Panels/AudioMixerPanel.h"
#include "Panels/SoundBankEditorPanel.h"
#include "Panels/SpriteSheetEditorPanel.h"
#include "Panels/StringTableEditorPanel.h"
#include "Lux/Localization/Localization.h"
#include "Panels/TilePalettePanel.h"
#include "Lux/Terrain/Terrain.h"
#include "Panels/ParticleEditorPanel.h"

#include "Lux/Scene/Prefab.h"
#include "Lux/Asset/PrefabSerializer.h"
#include "Panels/ApplicationSettingsPanel.h"
#include "SceneRecovery.h"
#include "Panels/AssetManagerPanel.h"
#include "Panels/ProjectSettingsWindow.h"
#include "Lux/Editor/SceneHierarchyPanel.h"
#include "Lux/Terrain/WorldMap.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <vector>

namespace Lux {

#define MAX_PROJECT_NAME_LENGTH 255
#define MAX_PROJECT_FILEPATH_LENGTH 512

	static char* s_ProjectNameBuffer = new char[MAX_PROJECT_NAME_LENGTH];
	static char* s_OpenProjectFilePathBuffer = new char[MAX_PROJECT_FILEPATH_LENGTH];
	static char* s_NewProjectFilePathBuffer = new char[MAX_PROJECT_FILEPATH_LENGTH];

#define SCENE_HIERARCHY_PANEL_ID "SceneHierarchyPanel"
#define ECS_DEBUG_PANEL_ID "ECSDebugPanel"
#define CONSOLE_PANEL_ID "EditorConsolePanel"
#define CONTENT_BROWSER_PANEL_ID "ContentBrowserPanel"
#define PROJECT_SETTINGS_PANEL_ID "ProjectSettingsPanel"
#define PHYSICS_DEBUG_PANEL_ID "PhysicsDebugPanel"
#define ASSET_MANAGER_PANEL_ID "AssetManagerPanel"
#define AUDIO_EVENTS_EDITOR_PANEL_ID "AudioEventsEditor"
#define APPLICATION_SETTINGS_PANEL_ID "ApplicationSettingsPanel"
#define SCRIPT_ENGINE_DEBUG_PANEL_ID "ScriptEngineDebugPanel"
#define SCENE_RENDERER_PANEL_ID "SceneRendererPanel"
#define RENDERER_DEBUGGER_PANEL_ID "RendererDebuggerPanel"
#define GAME_VIEW_PANEL_ID "GameViewPanel"
#define PHYSICS_CAPTURES_PANEL_ID "PhysicsCapturesPanel"
#define NODE_CANVAS_PANEL_ID "MaterialEditorPanel"
#define SECOND_NODE_CANVAS_PANEL_ID "NodeCanvasPanel2"
#define SOUND_EDITOR_PANEL_ID "SoundEditorPanel"
#define AUDIO_MIXER_PANEL_ID "AudioMixerPanel"
#define SOUND_BANK_EDITOR_PANEL_ID "SoundBankEditorPanel"
#define SPRITE_SHEET_EDITOR_PANEL_ID "SpriteSheetEditorPanel"
#define STRING_TABLE_EDITOR_PANEL_ID "StringTableEditorPanel"
#define TILE_PALETTE_PANEL_ID "TilePalettePanel"
#define PARTICLE_EDITOR_PANEL_ID "ParticleEditorPanel"
#define HELP_PANEL_ID "HelpPanel"

	namespace {
		constexpr int s_MaxRecentProjects = 10;
		constexpr float k_OrientationRadius = 34.0f;
		constexpr float k_OrientationPadding = 12.0f;
		constexpr float k_OrientationTipRadius = 9.0f;
		constexpr float k_ViewportReadoutWidthInFonts = 26.0f;

		std::string GetRecentProjectKey(size_t index)
		{
			return "RecentProjects." + std::to_string(index);
		}

		// The C# project a new game's scripts build with (Project::GetScriptProjectPath; built by
		// ScriptBuilder from Project Settings and the runtime export). It compiles Source/, writes the
		// module where ProjectConfig::ScriptModulePath points (Scripts/Binaries), keeps intermediates
		// in the project's Cache so generated .cs files stay out of the asset registry, and references
		// the ScriptCore and Coral assemblies this editor loads, so nothing else needs installing.
		bool WriteScriptProject(const std::filesystem::path& csprojPath, const std::string& name)
		{
			const std::filesystem::path editorDirectory = FileSystem::GetWorkingDirectory();
			const std::string scriptCore = std::filesystem::absolute(editorDirectory / "Resources" / "Scripts" / "ScriptCore.dll").string();
			const std::string coral = std::filesystem::absolute(editorDirectory / "DotNet" / "Coral.Managed.dll").string();
			const std::string project = std::format(R"(<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup>
    <TargetFramework>net10.0</TargetFramework>
    <OutputType>Library</OutputType>
    <AssemblyName>{0}</AssemblyName>
    <RootNamespace>{0}</RootNamespace>
    <Configurations>Debug;Release;Dist</Configurations>
    <AllowUnsafeBlocks>true</AllowUnsafeBlocks>
    <Nullable>disable</Nullable>
    <EnableDefaultCompileItems>false</EnableDefaultCompileItems>
    <EnableDynamicLoading>true</EnableDynamicLoading>
    <AppendTargetFrameworkToOutputPath>false</AppendTargetFrameworkToOutputPath>
    <OutputPath>Binaries\</OutputPath>
    <IntermediateOutputPath>..\..\Cache\ScriptBuild\$(Configuration)\</IntermediateOutputPath>
  </PropertyGroup>
  <PropertyGroup Condition="'$(Configuration)' != 'Debug'">
    <Optimize>true</Optimize>
  </PropertyGroup>
  <ItemGroup>
    <Compile Include="Source\**\*.cs" />
  </ItemGroup>
  <ItemGroup>
    <Reference Include="ScriptCore">
      <HintPath>{1}</HintPath>
      <Private>false</Private>
    </Reference>
    <Reference Include="Coral.Managed">
      <HintPath>{2}</HintPath>
      <Private>false</Private>
    </Reference>
  </ItemGroup>
</Project>
)", name, scriptCore, coral);

			std::ofstream stream(csprojPath, std::ios::binary | std::ios::trunc);
			stream << project;
			stream.close();
			if (!stream)
			{
				LUX_CORE_ERROR_TAG("Project", "Could not write the script project '{}'", csprojPath.string());
				return false;
			}
			return true;
		}

		std::filesystem::path NormalizeProjectPath(const std::filesystem::path& path)
		{
			if (path.empty())
				return {};

			std::error_code ec;
			std::filesystem::path absolutePath = path.is_absolute() ? path : std::filesystem::absolute(path, ec);
			if (ec)
				return path.lexically_normal();

			return absolutePath.lexically_normal();
		}

		std::vector<std::filesystem::path> LoadLegacyRecentProjects()
		{
			auto& settings = Application::Get().GetSettings();
			const int count = std::max(settings.GetInt("RecentProjects.Count", 0), 0);

			std::vector<std::filesystem::path> projects;
			projects.reserve((size_t)std::min(count, s_MaxRecentProjects));

			for (int i = 0; i < count && (int)projects.size() < s_MaxRecentProjects; i++)
			{
				std::string value = settings.Get(GetRecentProjectKey((size_t)i));
				if (value.empty())
					continue;

				std::filesystem::path normalizedPath = NormalizeProjectPath(value);
				if (normalizedPath.empty())
					continue;

				if (std::find(projects.begin(), projects.end(), normalizedPath) == projects.end())
					projects.emplace_back(std::move(normalizedPath));
			}

			return projects;
		}

		bool ShouldAutoOpenMostRecentProject()
		{
			auto& settings = Application::Get().GetSettings();
			return settings.GetInt("Editor.AutoOpenMostRecentProject", 1) != 0;
		}

		void SetAutoOpenMostRecentProject(bool enabled)
		{
			auto& settings = Application::Get().GetSettings();
			settings.SetInt("Editor.AutoOpenMostRecentProject", enabled ? 1 : 0);
			settings.Serialize();
		}

		ImTextureID GetImGuiTextureID(const Lux::Ref<Lux::Texture2D>& texture)
		{
			auto* imguiRenderer = Lux::Application::Get().GetImGuiLayer()->GetImGuiRenderer();
			return imguiRenderer->CreateFrameTexture(texture->GetImage());
		}

		ImTextureID GetImGuiTextureID(const Lux::Ref<Lux::Image2D>& image)
		{
			auto* imguiRenderer = Lux::Application::Get().GetImGuiLayer()->GetImGuiRenderer();
			return imguiRenderer->CreateFrameTexture(image);
		}

		using RuntimeExport::RuntimeProjectFile;
		using RuntimeExport::RuntimeAssetPackFile;
		using RuntimeExport::RuntimeShaderPackFile;
		using RuntimeExport::FileExists;
		using RuntimeExport::SanitizeBuildName;
		using RuntimeExport::CopyFileIfExists;
		using RuntimeExport::CopyDirectoryRecursive;
		using RuntimeExport::FindFirstExistingDirectory;
		using RuntimeExport::FindRepositoryRoot;
		using RuntimeExport::FindEditorDirectory;
		using RuntimeExport::GetRuntimeOutputDirectory;
		using RuntimeExport::GetRuntimeExecutablePath;
		using RuntimeExport::ResolveExportTarget;
		using RuntimeExport::LaunchExportedGame;
		using RuntimeExport::IsRuntimeExecutableOutdated;
		using RuntimeExport::ResolveScriptProjectFile;
		using RuntimeExport::IsScriptModuleOutdated;

		constexpr const char* s_RuntimeProjectFile = RuntimeProjectFile;
		constexpr const char* s_RuntimeAssetPackFile = RuntimeAssetPackFile;
		constexpr const char* s_RuntimeShaderPackFile = RuntimeShaderPackFile;
		constexpr RuntimeExportTarget s_RuntimeExportTargets[] = {
			RuntimeExportTarget::Debug,
			RuntimeExportTarget::Release,
			RuntimeExportTarget::Dist
		};

		constexpr const char* s_RuntimeExportPopupID = "##RuntimeExportProgress";
		// Export overlay layout, in unscaled pixels (multiplied by the font scale).
		constexpr float k_ExportOverlayWidth = 480.0f;
		constexpr float k_ExportOverlayRounding = 8.0f;
		constexpr ImVec2 k_ExportOverlayPadding = ImVec2(20.0f, 18.0f);
		constexpr float k_ExportOverlayMarkSize = 30.0f;
		constexpr float k_ExportOverlayMarkGap = 12.0f;
		// Indexed by EditorLayer::RuntimeExportStep; shown in the export overlay while that step runs.
		constexpr const char* s_RuntimeExportStepLabels[] = {
			"Checking the export and clearing its folder",
			"Building the asset pack",
			"Writing the runtime project",
			"Copying Lux-Runtime",
			"Copying resources",
			"Writing the shader pack",
			"Copying scripts",
			"Writing runtime settings",
		};

		bool StartupSceneUsesScripts(Ref<Project> project)
		{
			if (!project || !project->GetConfig().StartSceneHandle)
				return false;

			Ref<EditorAssetManager> editorAssetManager = Project::GetEditorAssetManager();
			if (!editorAssetManager)
				return false;

			const AssetMetadata metadata = editorAssetManager->GetMetadata(project->GetConfig().StartSceneHandle);
			if (!metadata.IsValid())
				return false;

			std::ifstream sceneFile(project->GetAssetDirectory() / metadata.FilePath);
			if (!sceneFile.is_open())
				return false;

			std::string line;
			while (std::getline(sceneFile, line))
			{
				if (line.find("ScriptComponent") != std::string::npos)
					return true;
			}

			return false;
		}

		std::filesystem::path ResolveRuntimeIconSource(const ProjectRuntimeExportSettings& settings)
		{
			if (settings.IconHandle)
			{
				if (Ref<EditorAssetManager> editorAssetManager = Project::GetEditorAssetManager())
				{
					const AssetMetadata metadata = editorAssetManager->GetMetadata(settings.IconHandle);
					if (metadata.IsValid())
						return editorAssetManager->GetFileSystemPath(metadata);
				}
			}

			if (!settings.IconPath.empty())
				return Project::GetActiveAssetDirectory() / settings.IconPath;

			return {};
		}

		std::string EscapeYamlQuotedString(std::string_view value)
		{
			std::string result;
			result.reserve(value.size());
			for (char c : value)
			{
				if (c == '\\' || c == '"')
					result.push_back('\\');
				result.push_back(c);
			}
			return result;
		}

		bool WriteRuntimeSettingsFile(const std::filesystem::path& filepath, const ProjectRuntimeExportSettings& settings, const std::filesystem::path& runtimeIconPath, const std::filesystem::path& runtimeSplashPath)
		{
			std::error_code ec;
			std::filesystem::create_directories(filepath.parent_path(), ec);
			if (ec)
			{
				LUX_CONSOLE_LOG_ERROR("Failed to create runtime settings directory '{}': {}", filepath.parent_path().string(), ec.message());
				return false;
			}

			std::ofstream out(filepath);
			if (!out.is_open())
			{
				LUX_CONSOLE_LOG_ERROR("Failed to write runtime settings file '{}'.", filepath.string());
				return false;
			}

			out << "Runtime:\n";
			out << "  GameName: \"" << EscapeYamlQuotedString(settings.GameName) << "\"\n";
			out << "  WindowWidth: " << settings.WindowWidth << "\n";
			out << "  WindowHeight: " << settings.WindowHeight << "\n";
			out << "  Fullscreen: " << (settings.Fullscreen ? "true" : "false") << "\n";
			out << "  VSync: " << (settings.VSync ? "true" : "false") << "\n";
			out << "  IconPath: \"" << EscapeYamlQuotedString(runtimeIconPath.generic_string()) << "\"\n";
			if (!runtimeSplashPath.empty())
				out << "  SplashPath: \"" << EscapeYamlQuotedString(runtimeSplashPath.generic_string()) << "\"\n";
			return true;
		}

		// The ray-traced shaders load on first use, so the pack would only hold those this session happened to
		// run. A Dist player cannot compile them: load them all, so ray tracing works in the export.
		bool LoadRayTracingShadersForExport(ShaderLibrary& library)
		{
			if (!RHIDevice::SupportsRayQuery())
			{
				LUX_CONSOLE_LOG_WARN("This GPU has no ray tracing, so its shaders cannot be packed: ray tracing will be off in a Dist export. Export from a PC with ray tracing to keep it.");
				return true;
			}
			std::vector<std::string> paths = { "Resources/Shaders/DeferredLighting_AreaRT.glsl" };
			std::error_code ec;
			for (const auto& entry : std::filesystem::directory_iterator("Resources/Shaders/PathTracing", ec))
				// SER is only a speed variant and can take many minutes to compile; players use the compute path.
				if (entry.path().extension() == ".glsl" && entry.path().stem() != "PathTraceSER")
					paths.push_back(entry.path().generic_string());
			for (const std::string& path : paths)
			{
				const std::string name = std::filesystem::path(path).stem().string();
				if (!library.GetShaders().contains(name))
					library.Load(path);
				if (!library.GetShaders().contains(name))
				{
					// A pack with only some of them would stop the player at the first missing one.
					LUX_CONSOLE_LOG_ERROR("Runtime export failed: ray tracing shader '{}' did not compile.", path);
					return false;
				}
			}
			return !ec;
		}

		bool WriteRuntimeShaderPack(const std::filesystem::path& shaderPackPath)
		{
			std::error_code ec;
			std::filesystem::create_directories(shaderPackPath.parent_path(), ec);
			if (ec)
			{
				LUX_CONSOLE_LOG_ERROR("Failed to create shader pack directory '{}': {}", shaderPackPath.parent_path().string(), ec.message());
				return false;
			}

			Ref<ShaderLibrary> shaderLibrary = Renderer::GetShaderLibrary();
			if (!shaderLibrary)
			{
				LUX_CONSOLE_LOG_ERROR("Runtime export failed: renderer shader library is not available.");
				return false;
			}

			if (!LoadRayTracingShadersForExport(*shaderLibrary))
				return false;

			// Stamped so the exported runtime can tell a stale pack (Renderer::Init evaluates the sidecar).
			const std::optional<Obfuscation::Key> packKey = Project::GetActive() ? Project::GetActive()->GetConfig().Obfuscation.ExportKey() : std::nullopt;
			if (!ShaderPack::WriteStampedPack(shaderLibrary, shaderPackPath, Renderer::CaptureShaderPackEnvironment(ShaderPackKind::Export), packKey ? &*packKey : nullptr)
				|| !FileExists(shaderPackPath))
			{
				LUX_CONSOLE_LOG_ERROR("Runtime export failed while writing shader pack '{}'.", shaderPackPath.string());
				return false;
			}

			LUX_CONSOLE_LOG_INFO("  ShaderPack.lsp: created");
			return true;
		}

		std::string GetSceneDisplayName(const std::filesystem::path& scenePath)
		{
			if (scenePath.empty())
				return "Untitled Scene";

			return scenePath.stem().string();
		}

		std::string GetProjectDisplayName()
		{
			Ref<Project> activeProject = Project::GetActive();
			if (!activeProject)
				return "No Project";

			const auto& name = activeProject->GetConfig().Name;
			return name.empty() ? "Untitled Project" : name;
		}

		Ref<Texture2D> LoadTextureFromPath(const std::filesystem::path& path, bool srgb = true)
		{
			TextureSpecification spec;
			spec.Format = srgb ? ImageFormat::SRGBA : ImageFormat::RGBA;
			spec.GenerateMips = !srgb;
			spec.DebugName = path.string();
			return Texture2D::Create(spec, path);
		}

		void ClearSceneRendererDebugOptions(SceneRendererOptions& options)
		{
			options.ShowGrid = false;
			options.ShowSelectedInWireframe = false;
			options.ShowPhysicsColliders = false;
			options.PhysicsColliderMode = SceneRendererOptions::PhysicsColliderView::SelectedEntity;
			options.ShowPhysicsCollidersOnTop = false;
			options.ShowShadowCascades = false;
			options.ShowCascadeFrustums = false;
			options.ShowLightComplexity = false;
			options.ShowMaterialComplexity = false;
		}
	}

	EditorLayer::EditorLayer(std::filesystem::path requestedProject)
		: Layer("EditorLayer"), m_SquareColor({ 0.2f, 0.3f, 0.8f, 1.0f }), m_RequestedProject(std::move(requestedProject))
	{
	}

	void EditorLayer::OnAttach()
	{
		LUX_PROFILE_FUNCTION("EditorLayer::OnAttach");
#ifndef LUX_DIST
		if (FileSystem::HasEnvironmentVariable("LUX_PLAY_SELFTEST"))
		{
			const std::string frames = FileSystem::GetEnvironmentVariable("LUX_PLAY_SELFTEST");
			std::from_chars(frames.data(), frames.data() + frames.size(), m_PlayTestFrames);
		}
		if (FileSystem::HasEnvironmentVariable("LUX_DIAGNOSTIC_PLOTS_SELFTEST"))
		{
			std::vector<std::string> failures;
			const bool passed = ProfilerPanel::RunDiagnosticSelfTests(failures);
			std::string report = passed ? "PASS\n" : "FAIL\n";
			for (const auto& failure : failures)
				report += failure + '\n';
			const std::string path =
				FileSystem::GetEnvironmentVariable("LUX_DIAGNOSTIC_PLOTS_SELFTEST") + ".status";
			if (!FileSystem::WriteFileAtomically(path, report))
				LUX_CORE_ERROR_TAG("Editor", "Cannot publish diagnostic-plot self-test report");
			Application::Get().QueueEvent([]()
										  { Application::Get().DispatchEvent<WindowCloseEvent, true>(); });
		}
		if (FileSystem::HasEnvironmentVariable("LUX_PANEL_CONTROLS_SELFTEST"))
		{
			const std::filesystem::path directory = FileSystem::GetEnvironmentVariable("LUX_PANEL_CONTROLS_SELFTEST");
			std::vector<std::string> failures;
			const bool passed = TextEditorPanel::RunPanelControlsSelfTests(directory, failures);
			std::string report = passed ? "PASS\n" : "FAIL\n";
			for (const auto& failure : failures)
				report += failure + '\n';
			if (!FileSystem::WriteFileAtomically(directory.string() + ".status", report))
				LUX_CORE_ERROR_TAG("Editor", "Cannot publish panel-control self-test report");
			Application::Get().QueueEvent([]() { Application::Get().DispatchEvent<WindowCloseEvent, true>(); });
		}
		if (FileSystem::HasEnvironmentVariable("LUX_WORKSPACES_SELFTEST"))
		{
			const std::filesystem::path directory = FileSystem::GetEnvironmentVariable("LUX_WORKSPACES_SELFTEST");
			std::vector<std::string> failures;
			const bool passed = EditorWorkspaceManager::RunSelfTests(directory, failures);
			std::string report = passed ? "PASS\n" : "FAIL\n";
			for (const auto& failure : failures)
				report += failure + '\n';
			if (!FileSystem::WriteFileAtomically(directory.string() + ".status", report))
				LUX_CORE_ERROR_TAG("Editor", "Cannot publish workspace self-test report");
			Application::Get().QueueEvent([]() { Application::Get().DispatchEvent<WindowCloseEvent, true>(); });
		}
#endif
		// Startup smoke check, in every config (Dist included): reaching OnAttach means Renderer::Init
		// accepted its shaders (a refused pack VERIFY-fails before this). The report is written 30 frames
		// later (OnUpdate), once an open project's material graphs had their update. run_dist_editor_start.py.
#ifndef LUX_DIST
		if (FileSystem::HasEnvironmentVariable("LUX_PANELS_SELFTEST"))
			m_PanelSmokeReport = FileSystem::GetEnvironmentVariable("LUX_PANELS_SELFTEST");
#endif
		if (FileSystem::HasEnvironmentVariable("LUX_STARTUP_SELFTEST"))
		{
			m_StartupTestReport = FileSystem::GetEnvironmentVariable("LUX_STARTUP_SELFTEST");
			m_StartupTestFrames = 30;
		}
		// Explicit developer probe, before the first startup ImGui/render frame. It
		// uses an isolated context and local settings; no user project is edited.
		if (FileSystem::HasEnvironmentVariable("LUX_AUDIO_SETTINGS_SELFTEST"))
		{
			std::vector<std::string> failures;
			const bool passed = ProjectSettingsWindow::RunAcousticSettingsSelfTests(failures);
			const auto path = FileSystem::GetEnvironmentVariable("LUX_AUDIO_SETTINGS_SELFTEST");
			std::ofstream report(path,std::ios::trunc);
			report << (passed ? "PASS" : "FAIL") << '\n';
			for (const auto& failure : failures)
				report << failure << '\n';
			report.flush();
			if (!passed || !report.good())
				LUX_CORE_ERROR_TAG("Editor", "Acoustic settings UI self-test failed; report '{}'", path);
			else
				LUX_CORE_INFO_TAG("Editor", "Acoustic settings UI self-test passed; report '{}'", path);
		}

		// Per-user, like App.lsettings. ImGui reads the ini lazily on its first frame, so this has to
		// come before the startup splash draws one; it keeps a pointer, hence the member string.
		m_ImGuiIniPath = (FileSystem::GetPersistentStoragePath() / "imgui.ini").string();
		ImGui::GetIO().IniFilename = m_ImGuiIniPath.c_str();
		m_Workspaces = CreateScope<EditorWorkspaceManager>(FileSystem::GetPersistentStoragePath());
		m_Workspaces->PrimeImGui();

		m_StartupSplash = CreateScope<StartupSplash>();
		StartupSplash::Report(0.4f, "Loading editor resources");
		EditorResources::Init();

		LoadEditorPreferences();
		LoadUserPreferences();

		// Apply the persisted async transfer-queue preference (default on). The
		// setting only takes effect where the GPU exposes a dedicated transfer
		// queue; otherwise uploads fall back to the graphics queue. See
		// Renderer::UseAsyncTransferQueue / ApplicationSettingsPanel Threading page.
		Renderer::SetAsyncTransferQueueEnabled(
			Application::Get().GetSettings().Get("Renderer.AsyncTransferQueue", "false") != "false");

		/////////// Configure Panels ///////////
		StartupSplash::Report(0.45f, "Setting up panels");
		m_PanelManager = CreateScope<PanelManager>();

		m_SceneHierarchyPanel = m_PanelManager->AddPanel<SceneHierarchyPanel>(PanelCategory::View, SCENE_HIERARCHY_PANEL_ID, "Scene Hierarchy", true);
		m_PanelManager->AddPanel<PropertiesPanel>(PanelCategory::View, "PropertiesPanel", "Properties", true, m_SceneHierarchyPanel);
		Ref<ContentBrowserPanel> contentBrowserPanel = m_PanelManager->AddPanel<ContentBrowserPanel>(PanelCategory::View, CONTENT_BROWSER_PANEL_ID, "Content Browser", true);
		Ref<TextEditorPanel> textEditorPanel = m_PanelManager->AddPanel<TextEditorPanel>(PanelCategory::View, "TextEditorPanel", "Beam", true);
		// Beam builds the C# scripts on its own thread; the editor loads the new assembly when the build succeeded.
		textEditorPanel->SetBuildSucceededCallback([this]() { ReloadScriptsWithFeedback(); });
		m_ConsolePanel = m_PanelManager->AddPanel<EditorConsolePanel>(PanelCategory::View, CONSOLE_PANEL_ID, "Log", true);
		// A click on a file and line in a console message (a compiler error, a C# stack trace) opens it in Beam.
		m_ConsolePanel->SetOpenSourceCallback([this, textEditorPanel](const SourceLocation& location) mutable
		{
			textEditorPanel->OpenFileAt(location.File, location.Line, location.Column);
			if (PanelData* panelData = m_PanelManager->GetPanelData(Hash::GenerateFNVHash("TextEditorPanel")))
				panelData->IsOpen = true;
		});
		m_GameViewPanel = m_PanelManager->AddPanel<GameViewPanel>(PanelCategory::View, GAME_VIEW_PANEL_ID, "Game View", true);

		m_SceneRendererPanel = m_PanelManager->AddPanel<SceneRendererPanel>(PanelCategory::View, SCENE_RENDERER_PANEL_ID, "Scene Renderer", false);
		auto textureLibrary = m_PanelManager->AddPanel<TextureLibraryPanel>(PanelCategory::View, "TextureLibraryPanel", "Texture Library", false);
		const auto revealLibraryMaterial = [this](AssetHandle handle) {
			if (auto browser = m_PanelManager->GetPanel<ContentBrowserPanel>(CONTENT_BROWSER_PANEL_ID))
				browser->RevealImportedAsset(handle);
		};
		textureLibrary->SetLibraryImportCallback(revealLibraryMaterial);
		contentBrowserPanel->SetTextureLibraryDropCallback([textureLibrary, revealLibraryMaterial]() mutable {
			if (const auto request = TextureLibrary::AcceptMaterialDrop())
				textureLibrary->StartDownload(*request, revealLibraryMaterial);
		});
		m_SceneHierarchyPanel->SetMaterialDropCallback([this](UUID id, std::optional<uint32_t> slot) {
			if (m_SceneState == SceneState::Edit && m_ActiveScene)
				AcceptTextureLibraryMaterial(m_ActiveScene->TryGetEntityWithUUID(id), slot);
		});
		m_RendererDebuggerPanel = m_PanelManager->AddPanel<RendererDebuggerPanel>(PanelCategory::View, RENDERER_DEBUGGER_PANEL_ID, "Renderer Debugger", false);
		m_ProfilerPanel = m_PanelManager->AddPanel<ProfilerPanel>(PanelCategory::View, "ProfilerPanel", "Profiler", false);
		m_CloudDebugPanel = m_PanelManager->AddPanel<CloudDebugPanel>(PanelCategory::View, "CloudDebugPanel", "Clouds", false);

		// The offline manual. Inspector help buttons (Core) reach it through EditorDocs.
		m_HelpPanel = m_PanelManager->AddPanel<HelpPanel>(PanelCategory::View, HELP_PANEL_ID, "Help", false);
		EditorDocs::SetOpenTopicHandler([this](std::string_view topic) { OpenHelpTopic(topic); });

		const auto firstCanvas = m_PanelManager->AddPanel<NodeCanvasPanel>(PanelCategory::View, NODE_CANVAS_PANEL_ID, "Node Canvas", false);
		const auto secondCanvas = m_PanelManager->AddPanel<NodeCanvasPanel>(PanelCategory::View, SECOND_NODE_CANVAS_PANEL_ID,
			"Node Canvas 2", false, NodeCanvasPanel::SecondaryName);
		auto openGraph = [this, firstCanvas, secondCanvas](AssetHandle handle)
		{
			const uint32_t firstID = Hash::GenerateFNVHash(NODE_CANVAS_PANEL_ID);
			const uint32_t secondID = Hash::GenerateFNVHash(SECOND_NODE_CANVAS_PANEL_ID);
			const bool useSecond = secondCanvas->HasDocument(handle) ||
				(!firstCanvas->HasDocument(handle) && m_PanelManager->GetPanelData(secondID)->IsOpen &&
				 (!m_PanelManager->GetPanelData(firstID)->IsOpen || secondCanvas->GetLastFocus() > firstCanvas->GetLastFocus()));
			auto canvas = useSecond ? secondCanvas : firstCanvas;
			if (canvas->OpenAsset(handle))
				m_PanelManager->SetOpen(useSecond ? secondID : firstID, true);
		};
		m_SceneHierarchyPanel->SetOpenMaterialCallback(openGraph);

		Ref<SoundEditorPanel> soundEditorPanel = m_PanelManager->AddPanel<SoundEditorPanel>(PanelCategory::View, SOUND_EDITOR_PANEL_ID, "Sound Editor", false);
		m_SceneHierarchyPanel->SetUndoCallback([this](const std::string& label, std::function<void()> undo, std::function<void()> redo)
		{
			PushUndoCommand(label, std::move(undo), std::move(redo));
		});
		soundEditorPanel->SetUndoCallback([this](const std::string& label, std::function<void()> undo, std::function<void()> redo)
		{
			PushUndoCommand(label, std::move(undo), std::move(redo));
		});
		soundEditorPanel->SetOpenGraphCallback(openGraph);
		auto openSoundEditor = [this, soundEditorPanel](AssetHandle soundHandle) mutable
		{
			soundEditorPanel->OpenSound(soundHandle);
			if (PanelData* panelData = m_PanelManager->GetPanelData(Hash::GenerateFNVHash(SOUND_EDITOR_PANEL_ID)))
				panelData->IsOpen = true;
		};
		m_SceneHierarchyPanel->SetOpenSoundCallback(openSoundEditor);
		m_SceneHierarchyPanel->SetOpenPrefabCallback([this](AssetHandle prefabHandle) { EnterPrefabEditMode(prefabHandle); });
		m_SceneHierarchyPanel->SetBakeProbesCallback(
			[this](const std::vector<UUID>& probes)
			{
				if (m_SceneState == SceneState::Edit)
					m_ProbeBaker.Bake(m_ActiveScene, probes);
			},
			[this]() { return m_ProbeBaker.IsBaking(); });

		Ref<SoundBankEditorPanel> soundBankEditorPanel = m_PanelManager->AddPanel<SoundBankEditorPanel>(PanelCategory::View, SOUND_BANK_EDITOR_PANEL_ID, "Sound Bank Editor", false);
		soundBankEditorPanel->SetUndoCallback([this](const std::string& label, std::function<void()> undo, std::function<void()> redo)
		{
			PushUndoCommand(label, std::move(undo), std::move(redo));
		});
		auto openSoundBankEditor = [this, soundBankEditorPanel](AssetHandle bankHandle) mutable
		{
			soundBankEditorPanel->OpenBank(bankHandle);
			if (PanelData* panelData = m_PanelManager->GetPanelData(Hash::GenerateFNVHash(SOUND_BANK_EDITOR_PANEL_ID)))
				panelData->IsOpen = true;
		};

		Ref<SpriteSheetEditorPanel> spriteSheetEditorPanel = m_PanelManager->AddPanel<SpriteSheetEditorPanel>(PanelCategory::View, SPRITE_SHEET_EDITOR_PANEL_ID, "Sprite Sheet Editor", false);
		auto openSpriteSheetEditor = [this, spriteSheetEditorPanel](AssetHandle sheetHandle) mutable
		{
			spriteSheetEditorPanel->OpenSheet(sheetHandle);
			if (PanelData* panelData = m_PanelManager->GetPanelData(Hash::GenerateFNVHash(SPRITE_SHEET_EDITOR_PANEL_ID)))
				panelData->IsOpen = true;
		};

		Ref<StringTableEditorPanel> stringTableEditorPanel = m_PanelManager->AddPanel<StringTableEditorPanel>(PanelCategory::View, STRING_TABLE_EDITOR_PANEL_ID, "String Table Editor", false);
		auto openStringTableEditor = [this, stringTableEditorPanel](AssetHandle tableHandle) mutable
		{
			stringTableEditorPanel->OpenTable(tableHandle);
			if (PanelData* panelData = m_PanelManager->GetPanelData(Hash::GenerateFNVHash(STRING_TABLE_EDITOR_PANEL_ID)))
				panelData->IsOpen = true;
		};

		m_TilePalettePanel = m_PanelManager->AddPanel<TilePalettePanel>(PanelCategory::View, TILE_PALETTE_PANEL_ID, "Tile Palette", false);
		m_SceneHierarchyPanel->SetOpenTilePaletteCallback([this]()
		{
			m_PanelManager->SetOpen(Hash::GenerateFNVHash(TILE_PALETTE_PANEL_ID), true);
			SetTool(EditorTool::Tiles);
		});

		m_SceneHierarchyPanel->SetOpenTerrainToolCallback([this](bool paint) { SetTool(paint ? EditorTool::PaintTerrain : EditorTool::Sculpt); });

		m_ParticleEditorPanel = m_PanelManager->AddPanel<ParticleEditorPanel>(PanelCategory::View, PARTICLE_EDITOR_PANEL_ID, "Particle Editor", false);
		m_ParticleEditorPanel->SetGraphCallbacks([contentBrowserPanel]() mutable { return contentBrowserPanel->CreateParticleGraph(); }, openGraph);
		m_SceneHierarchyPanel->SetOpenParticleEditorCallback([this]()
		{
			if (PanelData* panelData = m_PanelManager->GetPanelData(Hash::GenerateFNVHash(PARTICLE_EDITOR_PANEL_ID)))
				panelData->IsOpen = true;
		});

		Ref<AudioMixerPanel> audioMixerPanel = m_PanelManager->AddPanel<AudioMixerPanel>(PanelCategory::View, AUDIO_MIXER_PANEL_ID, "Audio Mixer", false);
		audioMixerPanel->SetUndoCallback([this](const std::string& label, std::function<void()> undo, std::function<void()> redo)
		{
			PushUndoCommand(label, std::move(undo), std::move(redo));
		});

		// Reads AudioEngine / the scene's Soundwave state directly and takes its scene from
		// PanelManager::SetSceneContext; the handle is kept only so OnOverlayRender can read the
		// panel's 3D visualisation settings.
		m_AudioDebugPanel = m_PanelManager->AddPanel<AudioDebugPanel>(PanelCategory::View, "AudioDebugPanel", "Audio Debugger", false);

		{
			UndoHistoryPanel::Bindings historyBindings;
			historyBindings.UndoLabels = [this]() {
				const std::vector<UndoCommand>& stack = ActiveUndoStack();
				std::vector<std::string> labels;
				labels.reserve(stack.size());
				for (const UndoCommand& command : stack)
					labels.push_back(command.Label);
				return labels;
			};
			historyBindings.RedoLabels = [this]() {
				const std::vector<UndoCommand>& stack = ActiveRedoStack();
				std::vector<std::string> labels;
				labels.reserve(stack.size());
				for (auto it = stack.rbegin(); it != stack.rend(); ++it)
					labels.push_back(it->Label);
				return labels;
			};
			historyBindings.Undo = [this](int steps) { for (int i = 0; i < steps; i++) UndoSceneEdit(); };
			historyBindings.Redo = [this](int steps) { for (int i = 0; i < steps; i++) RedoSceneEdit(); };
			historyBindings.IsAvailable = [this]() { return true; };   // works in Edit and Play/Simulate
			m_PanelManager->AddPanel<UndoHistoryPanel>(PanelCategory::View, "UndoHistoryPanel", "History", false, historyBindings);
		}
		if (m_SceneRendererPanel)
		{
			m_SceneRendererPanel->SetDebugViewCallbacks(
				[this]() { ResetRendererDebugViews(); },
				[this]() { SyncEditorDebugViewsFromRenderer(); });
		}

		ApplicationSettingsPanel::EditorPreferencesBindings editorPreferencesBindings{};
		editorPreferencesBindings.VSync = &m_VSync;
		editorPreferencesBindings.TargetFrameRate = &m_TargetFrameRate;
		editorPreferencesBindings.SwapChainBufferCount = &m_SwapChainBufferCount;
		editorPreferencesBindings.PreferImmediatePresentMode = &m_PreferImmediatePresentMode;
		editorPreferencesBindings.UseGizmoSnap = &m_UseGizmoSnap;
		editorPreferencesBindings.TranslationSnapValue = &m_TranslationSnapValue;
		editorPreferencesBindings.RotationSnapValue = &m_RotationSnapValue;
		editorPreferencesBindings.ScaleSnapValue = &m_ScaleSnapValue;
		editorPreferencesBindings.ShowBoundingBoxes = &m_ShowBoundingBoxes;
		editorPreferencesBindings.ShowEntityIcons = &m_ShowEntityIcons;
		editorPreferencesBindings.ShowViewportPerformanceHUD = &m_ShowViewportPerformanceHUD;
		editorPreferencesBindings.ShowPhysicsColliders = &m_ShowPhysicsColliders;
		editorPreferencesBindings.Grid = &m_GridSettings;
		editorPreferencesBindings.GamepadNavigation = &m_GamepadNavigation;
		editorPreferencesBindings.GamepadNavigationDevice = &m_GamepadNavigationDevice;

		editorPreferencesBindings.GlassOverlays = &m_GlassOverlays;
		editorPreferencesBindings.OnLayoutModeChanged = [this](bool simple)
			{
				SetEditorLayoutMode(simple);
			};
		editorPreferencesBindings.OnPreferencesChanged = [this]()
			{
				ApplyEditorPreferences();
				SaveEditorPreferences();
			};

		m_PanelManager->AddPanel<ApplicationSettingsPanel>(PanelCategory::View, APPLICATION_SETTINGS_PANEL_ID, "Application Settings", false, contentBrowserPanel, editorPreferencesBindings, m_UserPreferences);
		m_PanelManager->AddPanel<AssetManagerPanel>(PanelCategory::View, ASSET_MANAGER_PANEL_ID, "Asset Manager", false);
		m_PanelManager->AddPanel<ProjectSettingsWindow>(PanelCategory::View, PROJECT_SETTINGS_PANEL_ID, "Project Settings", false, m_RuntimeBuildJob)
			->SetQualityTierCallback([this](uint32_t tier)
			{
				Ref<Project> project = Project::GetActive();
				if (!project || !m_SceneRenderer)
					return;
				m_SceneRenderer->SetQualityPreset(static_cast<QualityPreset>(tier));
				m_SceneRenderer->WriteProjectSettings(project->GetConfig().SceneRenderer);
			});

		// Light Settings panel
		m_PanelManager->AddPanel<LightSettingsPanel>(PanelCategory::View, "LightSettingsPanel", "Light Settings", false);

		// Command palette (Ctrl+Shift+P) — populated after every panel exists so panel toggles resolve.
		m_CommandPalette = CreateScope<CommandPalette>();
		RegisterCommands();

		m_ToolHost = CreateScope<EditorToolHost>();
		m_ToolHost->SetUndoHook([this](const std::string& label, const std::vector<UUID>& entities, bool sceneWide)
		{
			// Committed at once, so each tool request is its own undo step.
			EditorStack& stack = EditorStack::Get();
			if (sceneWide)
				stack.MarkSceneEdited();
			else
				stack.MarkEntitiesEdited(entities);
			stack.ConsumeSceneEdit();
			stack.ConsumeLabel();
			m_PendingUndoLabel = label;
			CommitSceneSnapshot();
			stack.ClearEditScope();
		});

		{
			SplashScreen::Callbacks splashCallbacks;
			splashCallbacks.IsProjectOpen = []() { return Project::GetActive() != nullptr; };
			splashCallbacks.GetRecentProjects = [this]() { return GetRecentProjects(); };
			splashCallbacks.OpenProject = [this](const std::filesystem::path& path) { OpenProject(path); };
			splashCallbacks.BrowseForProject = [this]() { return OpenProject(); };
			splashCallbacks.OpenManual = [this]()
			{
				// The Help panel sits behind the splash, which cannot close without a project.
				if (Project::GetActive())
				{
					m_SplashScreen->Close();
					OpenHelpTopic(HelpPanel::HomeTopic);
				}
				else if (const auto open = ImGui::GetPlatformIO().Platform_OpenInShellFn)
					open(ImGui::GetCurrentContext(), "https://github.com/starbounded-dev/LuxEngine/blob/dev/Editor/Resources/Docs/index.md");
			};
			splashCallbacks.CreateProject = [this](const std::string& name, const std::filesystem::path& location, const std::string& scriptClass, bool twoD) { return CreateProject(name, location, scriptClass, twoD); };
			splashCallbacks.RemoveRecentProject = [this](const std::filesystem::path& path) { RemoveRecentProject(path); };
			splashCallbacks.GetShowOnStartup = [this]() { return m_UserPreferences && m_UserPreferences->ShowSplashScreen; };
			splashCallbacks.SetShowOnStartup = [this](bool show)
			{
				if (!m_UserPreferences)
					return;
				m_UserPreferences->ShowSplashScreen = show;
				SaveUserPreferences();
			};
			splashCallbacks.GetReopenLastProject = []() { return ShouldAutoOpenMostRecentProject(); };
			splashCallbacks.SetReopenLastProject = [](bool reopen) { SetAutoOpenMostRecentProject(reopen); };
			m_SplashScreen = CreateScope<SplashScreen>(std::move(splashCallbacks));
		}

		StartupSplash::Report(0.5f, "Starting the scene renderer");
		m_IconPlay = LoadTextureFromPath("Resources/Editor/Viewport/Play.png");
		m_IconPause = LoadTextureFromPath("Resources/Editor/Viewport/Pause.png");
		m_IconSimulate = LoadTextureFromPath("Resources/Editor/Viewport/Simulate.png");
		m_IconStep = LoadTextureFromPath("Resources/Editor/Viewport/Step.png");
		m_IconStop = LoadTextureFromPath("Resources/Editor/Viewport/Stop.png");

		m_Renderer2D = Ref<Renderer2D>::Create();
		m_Renderer2D->SetLineWidth(4.0f);

		FramebufferSpecification fbSpec;
		// Attachment 0: RGBA colour output shown in viewport
		// Attachment 1: Depth
		fbSpec.Attachments = { ImageFormat::RGBA32F, ImageFormat::Depth };
		fbSpec.Width = 1280;
		fbSpec.Height = 720;
		fbSpec.ClearColorOnLoad = true;
		fbSpec.DebugName = "EditorFramebuffer";
		m_EditorScene = Ref<Scene>::Create();
		m_EditorScene->EnsureCloudLayer();
		m_ActiveScene = m_EditorScene;

		SceneRendererSpecification sceneRendererSpec;
		sceneRendererSpec.ViewportWidth = 1280;
		sceneRendererSpec.ViewportHeight = 720;

		m_EditorViewport = Ref<Viewport>::Create("Scene View");
		m_EditorViewport->Init(m_ActiveScene, fbSpec, sceneRendererSpec);
		m_EditorViewport->SetToolbar([this] { UI_SceneToolbar(); });
		m_GameViewPanel->SetToolbar([this] { UI_GameToolbar(); });
		m_EnvironmentPanel = m_PanelManager->AddPanel<EnvironmentPanel>(PanelCategory::View, "EnvironmentPanel", "Environment", false, [this]
		{
			const EditorCamera& camera = m_EditorViewport->GetCamera();
			const glm::vec3 forward = camera.GetForwardDirection();
			return EnvironmentTools::View{ camera.GetFocalPoint(), std::atan2(-forward.x, -forward.z) };
		});
		m_EnvironmentPanel->SetSceneContext(m_EditorScene);
		m_PanelManager->AddPanel<SceneViewPanel>(PanelCategory::View, "SceneViewPanel", "Scene View", true, m_EditorViewport, [this](bool& open) { UI_DrawSceneView(open); });
		RegisterCommands();
		m_Framebuffer = m_EditorViewport->GetFramebuffer();
		m_SceneRenderer = m_EditorViewport->GetSceneRenderer();
		m_SceneRenderer->GetOptions().ShowGrid = Application::Get().GetSettings().GetInt("Editor.ShowGrid", 1) != 0;

		// Now safe to call - m_Renderer2D and the viewport framebuffer are valid.
		m_Renderer2D->SetTargetFramebuffer(m_Framebuffer);

		if (m_SceneRendererPanel)
			m_SceneRendererPanel->SetContext(m_SceneRenderer);
		if (m_RendererDebuggerPanel)
			m_RendererDebuggerPanel->SetContext(m_SceneRenderer);
		if (m_ProfilerPanel)
			m_ProfilerPanel->SetContext(m_SceneRenderer);
		if (m_CloudDebugPanel)
			m_CloudDebugPanel->SetContext(m_SceneRenderer);

		m_PanelManager->SetSceneContext(m_EditorScene);
		m_PanelManager->OnProjectChanged(Project::GetActive());
		ApplyEditorPreferences();
		m_Workspaces->Initialize(*m_PanelManager, m_SimpleLayout);
		Application::Get().GetImGuiLayer()->SetBeforeFrameCallback([this]() { m_Workspaces->BeforeFrame(); });

		if (contentBrowserPanel)
		{
			// Route content-browser asset delete/move/rename onto the editor undo stack.
			contentBrowserPanel->SetUndoPush([this](const std::string& label, std::function<void()> undo, std::function<void()> redo)
			{
				PushUndoCommand(label, std::move(undo), std::move(redo));
			});

			contentBrowserPanel->SetAssetsMovedCallback([this](const std::vector<AssetUsage::Move>& moves)
			{
				// Saving after a rename of the open scene must not recreate the old file.
				const std::filesystem::path assets = Project::GetActiveAssetDirectory();
				for (const auto& [from, to] : moves)
				{
					// m_PreFocusScenePath is the scene parked while a prefab is edited.
					for (std::filesystem::path* path : { &m_EditorScenePath, &m_PreFocusScenePath })
					{
						if (path->lexically_normal() == std::filesystem::path(from).lexically_normal())
							*path = to;
						else if (path->lexically_normal() == (assets / from).lexically_normal())
							*path = assets / to;
					}
				}
			});

			contentBrowserPanel->SetOpenSceneText([this]()
			{
				std::string text = m_EditorScene ? SceneSerializer(m_EditorScene).SerializeToString() : std::string();
				if (m_PreFocusScene)
					text += SceneSerializer(m_PreFocusScene).SerializeToString();
				return text;
			});

			contentBrowserPanel->RegisterItemActivateCallbackForType(AssetType::Scene, [this](const AssetMetadata& metadata)
			{
				OpenScene(metadata.Handle);
			});

			NodeCanvasPanel::RegisterAssetActivation(*contentBrowserPanel, openGraph);

			contentBrowserPanel->RegisterItemActivateCallbackForType(AssetType::Sound, [openSoundEditor](const AssetMetadata& metadata) mutable
			{
				openSoundEditor(metadata.Handle);
			});

			contentBrowserPanel->RegisterItemActivateCallbackForType(AssetType::SoundBank, [openSoundBankEditor](const AssetMetadata& metadata) mutable
			{
				openSoundBankEditor(metadata.Handle);
			});

			contentBrowserPanel->RegisterItemActivateCallbackForType(AssetType::SpriteSheet, [openSpriteSheetEditor](const AssetMetadata& metadata) mutable
			{
				openSpriteSheetEditor(metadata.Handle);
			});

			contentBrowserPanel->RegisterItemActivateCallbackForType(AssetType::StringTable, [openStringTableEditor](const AssetMetadata& metadata) mutable
			{
				openStringTableEditor(metadata.Handle);
			});

			contentBrowserPanel->RegisterItemActivateCallbackForType(AssetType::Prefab, [this](const AssetMetadata& metadata)
			{
				EnterPrefabEditMode(metadata.Handle);
			});

			if (textEditorPanel)
			{
				contentBrowserPanel->RegisterItemActivateCallbackForType(AssetType::ScriptFile, [this, textEditorPanel](const AssetMetadata& metadata) mutable
				{
					textEditorPanel->OpenFile(Project::GetActive()->GetEditorAssetManager()->GetFileSystemPath(metadata));
					if (PanelData* panelData = m_PanelManager->GetPanelData(Hash::GenerateFNVHash("TextEditorPanel")))
						panelData->IsOpen = true;
				});
			}

		}

		if (m_SceneRenderer)
			m_SceneRenderer->GetOptions().ShowPhysicsColliders = m_ShowPhysicsColliders;

		if (std::filesystem::path startupProject = m_RequestedProject.empty() ? GetStartupProjectPath() : m_RequestedProject; !startupProject.empty())
			OpenProject(startupProject);

#ifndef LUX_DIST
		if (FileSystem::HasEnvironmentVariable("LUX_AUDIO_PANELS_SELFTEST"))
		{
			const std::filesystem::path directory =
				FileSystem::GetEnvironmentVariable("LUX_AUDIO_PANELS_SELFTEST");
			std::vector<std::string> failures;
			bool passed = Project::GetActive() && Project::GetActive()->GetProjectDirectory() == directory;
			if (passed)
			{
				passed = SoundBankEditorPanel::RunSelfTests(failures);
				passed &= SoundEditorPanel::RunPersistenceSelfTests(failures);
				passed &= SoundEditorPanel::RunEditorSelfTests(failures);
				passed &= AudioMixerPanel::RunSelfTests(failures);
				passed &= AudioDebugPanel::RunSelfTests(failures);
			}
			else
				failures.push_back("Audio panel tests require the active disposable runner project");
			std::string report = passed ? "PASS\n" : "FAIL\n";
			for (const auto& failure : failures)
				report += failure + '\n';
			std::filesystem::path status = directory;
			status += ".status";
			if (!FileSystem::WriteFileAtomically(status, report))
				LUX_CORE_ERROR_TAG("Editor", "Cannot publish audio-panel self-test report");
			Application::Get().QueueEvent([]()
										  { Application::Get().DispatchEvent<WindowCloseEvent, true>(); });
		}
		if (FileSystem::HasEnvironmentVariable("LUX_AUTOSAVE_SELFTEST"))
		{
			const std::filesystem::path directory = FileSystem::GetEnvironmentVariable("LUX_AUTOSAVE_SELFTEST");
			std::vector<std::string> failures;
			std::string timings;
			if (Project::GetActive() && Project::GetActive()->GetProjectDirectory() == directory)
				RunAutosaveSelfTests(directory, failures, timings);
			else
				failures.push_back("Autosave tests require the active disposable runner project");
			std::string report = failures.empty() ? "PASS\n" : "FAIL\n";
			for (const auto& failure : failures)
				report += failure + '\n';
			report += timings;
			std::filesystem::path status = directory;
			status += ".status";
			if (!FileSystem::WriteFileAtomically(status, report))
				LUX_CORE_ERROR_TAG("Editor", "Cannot publish autosave self-test report");
			Application::Get().QueueEvent([]() { Application::Get().DispatchEvent<WindowCloseEvent, true>(); });
		}
		if (FileSystem::HasEnvironmentVariable("LUX_SETTINGS_PANELS_SELFTEST"))
		{
			const std::filesystem::path directory =
				FileSystem::GetEnvironmentVariable("LUX_SETTINGS_PANELS_SELFTEST");
			std::vector<std::string> failures;
			bool passed = Project::GetActive() && Project::GetActive()->GetProjectDirectory() == directory;
			if (passed)
			{
				passed = ApplicationSettingsPanel::RunSelfTests(failures);
				passed &= HelpPanel::RunSelfTests(failures);
				passed &= ProjectSettingsWindow::RunPanelSelfTests(failures);
				passed &= SceneRendererPanel::RunPanelSelfTests(m_SceneRenderer, failures);
				passed &= GameViewPanel::RunPanelSelfTests(failures);
				passed &= RunViewportOverlaySelfTests(failures);
				passed &= RunTitlebarSelfTests(failures);
			}
			else
				failures.push_back("Settings panels require the active disposable runner project");
			std::string report = passed ? "PASS\n" : "FAIL\n";
			for (const auto& failure : failures)
				report += failure + '\n';
			std::filesystem::path status = directory;
			status += ".status";
			if (!FileSystem::WriteFileAtomically(status, report))
				LUX_CORE_ERROR_TAG("Editor", "Cannot publish settings-panel self-test report");
			Application::Get().QueueEvent([]()
										  { Application::Get().DispatchEvent<WindowCloseEvent, true>(); });
		}
		if (FileSystem::HasEnvironmentVariable("LUX_DIAGNOSTIC_CONTROLS_SELFTEST"))
		{
			const std::filesystem::path directory =
				FileSystem::GetEnvironmentVariable("LUX_DIAGNOSTIC_CONTROLS_SELFTEST");
			std::vector<std::string> failures;
			bool passed = Project::GetActive() && Project::GetActive()->GetProjectDirectory() == directory;
			if (passed)
			{
				passed = m_ConsolePanel->RunSelfTests(failures);
				passed &= AssetManagerPanel::RunSelfTests(failures);
				passed &= UndoHistoryPanel::RunSelfTests(failures);
			}
			else
				failures.push_back("Diagnostic controls require the active disposable runner project");
			std::string report = passed ? "PASS\n" : "FAIL\n";
			for (const auto& failure : failures)
				report += failure + '\n';
			std::filesystem::path status = directory;
			status += ".status";
			if (!FileSystem::WriteFileAtomically(status, report))
				LUX_CORE_ERROR_TAG("Editor", "Cannot publish diagnostic-control self-test report");
			Application::Get().QueueEvent([]()
										  { Application::Get().DispatchEvent<WindowCloseEvent, true>(); });
		}
		if (FileSystem::HasEnvironmentVariable("LUX_HIERARCHY_PANELS_SELFTEST"))
		{
			const std::filesystem::path directory =
				FileSystem::GetEnvironmentVariable("LUX_HIERARCHY_PANELS_SELFTEST");
			std::vector<std::string> failures;
			// Phase 5 check 7.4: a tool request lands as one undo step, which one Undo takes back.
			auto toolEditUndoesInOneStep = [this, &failures]()
			{
				auto count = [this]() { return m_EditorScene->GetAllEntitiesWith<IDComponent>().size(); };
				const size_t entities = count(), steps = m_UndoStack.size();
				m_ToolHost->SetScene(m_EditorScene, true);
				EditorToolHost::Ticket ticket = m_ToolHost->Submit("entity.create", R"({"name":"ToolUndoProbe"})");
				m_ToolHost->ProcessQueue();
				if (ticket.Result.get().Outcome != ToolOutcome::Completed || count() != entities + 1 || m_UndoStack.size() != steps + 1)
					failures.push_back("Tool host: entity.create did not add one entity as one undo step");
				else
				{
					UndoSceneEdit();
					if (count() != entities)
						failures.push_back("Tool host: one Undo did not remove the tool's entity");
				}
				return failures.empty();
			};
			const bool passed = Project::GetActive() &&
								Project::GetActive()->GetProjectDirectory() == directory &&
								toolEditUndoesInOneStep() &&
								SceneHierarchyPanel::RunSelfTests(directory, failures);
			std::string report = passed ? "PASS\n" : "FAIL\n";
			for (const auto& failure : failures)
				report += failure + '\n';
			std::filesystem::path status = directory;
			status += ".status";
			if (!FileSystem::WriteFileAtomically(status, report))
				LUX_CORE_ERROR_TAG("Editor", "Cannot publish hierarchy-panel self-test report");
			Application::Get().QueueEvent([]()
										  { Application::Get().DispatchEvent<WindowCloseEvent, true>(); });
		}
		if (FileSystem::HasEnvironmentVariable("LUX_BROWSER_PANELS_SELFTEST"))
		{
			const std::filesystem::path directory =
				FileSystem::GetEnvironmentVariable("LUX_BROWSER_PANELS_SELFTEST");
			std::vector<std::string> failures;
			const bool passed = ContentBrowserPanel::RunSelfTests(directory, failures);
			std::string report = passed ? "PASS\n" : "FAIL\n";
			for (const auto& failure : failures)
				report += failure + '\n';
			std::filesystem::path status = directory;
			status += ".status";
			if (!FileSystem::WriteFileAtomically(status, report))
				LUX_CORE_ERROR_TAG("Editor", "Cannot publish browser-panel self-test report");
			Application::Get().QueueEvent([]()
										  { Application::Get().DispatchEvent<WindowCloseEvent, true>(); });
		}
		if (FileSystem::HasEnvironmentVariable("LUX_BEAM_SELFTEST"))
		{
			const std::filesystem::path directory = FileSystem::GetEnvironmentVariable("LUX_BEAM_SELFTEST");
			std::vector<std::string> failures;
			const bool passed = TextEditorPanel::RunBeamSelfTests(directory, failures);
			std::string report = passed ? "PASS\n" : "FAIL\n";
			for (const auto& failure : failures)
				report += failure + '\n';
			std::filesystem::path status = directory;
			status += ".status";
			if (!FileSystem::WriteFileAtomically(status, report))
				LUX_CORE_ERROR_TAG("Editor", "Cannot publish Beam self-test report");
			Application::Get().QueueEvent([]()
										  { Application::Get().DispatchEvent<WindowCloseEvent, true>(); });
		}
		if (FileSystem::HasEnvironmentVariable("LUX_PARTICLE_SELFTEST"))
		{
			const std::filesystem::path directory = FileSystem::GetEnvironmentVariable("LUX_PARTICLE_SELFTEST");
			std::vector<std::string> failures;
			const bool passed = ParticleEditorPanel::RunSelfTests(failures);
			std::string report = passed ? "PASS\n" : "FAIL\n";
			for (const auto& failure : failures)
				report += failure + '\n';
			std::filesystem::path status = directory;
			status += ".status";
			if (!FileSystem::WriteFileAtomically(status, report))
				LUX_CORE_ERROR_TAG("Editor", "Cannot publish the particle self-test report");
			Application::Get().QueueEvent([]()
											{ Application::Get().DispatchEvent<WindowCloseEvent, true>(); });
		}
		if (FileSystem::HasEnvironmentVariable("LUX_WORKSPACE_DOCUMENTS_SELFTEST"))
		{
			const std::filesystem::path directory =
				FileSystem::GetEnvironmentVariable("LUX_WORKSPACE_DOCUMENTS_SELFTEST");
			std::vector<std::string> failures;
			const bool passed = TextEditorPanel::RunWorkspaceSelfTests(directory, failures);
			std::string report = passed ? "PASS\n" : "FAIL\n";
			for (const auto& failure : failures)
				report += failure + '\n';
			std::filesystem::path status = directory;
			status += ".status";
			if (!FileSystem::WriteFileAtomically(status, report))
				LUX_CORE_ERROR_TAG("Editor", "Cannot publish workspace-document self-test report");
			Application::Get().QueueEvent([]()
										  { Application::Get().DispatchEvent<WindowCloseEvent, true>(); });
		}
		if (FileSystem::HasEnvironmentVariable("LUX_IMPORT_SETTINGS_SELFTEST"))
		{
			const std::filesystem::path directory = FileSystem::GetEnvironmentVariable("LUX_IMPORT_SETTINGS_SELFTEST");
			std::vector<std::string> failures;
			const bool passed = RunImportSettingsSelfTest(directory, failures);
			std::string report = passed ? "PASS\n" : "FAIL\n";
			for (const auto& failure : failures)
				report += failure + '\n';
			if (!FileSystem::WriteFileAtomically(directory.string() + ".status", report))
				LUX_CORE_ERROR_TAG("Editor", "Cannot publish import-settings self-test report");
			Application::Get().QueueEvent([]() { Application::Get().DispatchEvent<WindowCloseEvent, true>(); });
		}
		if (FileSystem::HasEnvironmentVariable("LUX_MATERIAL_PANELS_SELFTEST"))
		{
			const std::filesystem::path directory =
				FileSystem::GetEnvironmentVariable("LUX_MATERIAL_PANELS_SELFTEST");
			std::vector<std::string> failures;
			const bool passed = NodeCanvasPanel::RunSelfTests(directory, failures);
			std::string report = passed ? "PASS\n" : "FAIL\n";
			for (const auto& failure : failures)
				report += failure + '\n';
			std::filesystem::path status = directory;
			status += ".status";
			if (!FileSystem::WriteFileAtomically(status, report))
				LUX_CORE_ERROR_TAG("Editor", "Cannot publish material-panel self-test report");
			Application::Get().QueueEvent([]()
										  { Application::Get().DispatchEvent<WindowCloseEvent, true>(); });
		}
#endif

		// Like Blender: the splash shows over whatever loaded at startup. With no project it shows
		// regardless of the preference.
		// An isolated user directory means a test run: no network.
		if (m_UserPreferences && m_UserPreferences->CheckForUpdates && !FileSystem::HasEnvironmentVariable("LUX_USER_DATA_DIR"))
			CheckForNewRelease();
		if (m_SplashScreen && m_UserPreferences && m_UserPreferences->ShowSplashScreen)
			m_SplashScreen->Open();

		// Baseline the undo history against whatever scene ended up loaded (startup scene, or the
		// empty default) so the first edit has a valid state to undo back to.
		ResetUndoHistory();
		m_EntityBookmarks.clear();   // bookmarks are per-scene UUIDs

		GoldenCapture::Hooks goldenHooks;
		goldenHooks.StartPlay = [this]() { OnScenePlay(); return m_SceneState == SceneState::Play; };
		goldenHooks.StopPlay = [this]() { OnSceneStop(); };
		goldenHooks.BakeProbes = [this]()
		{
			std::vector<UUID> probes;
			for (auto entity : m_ActiveScene->GetAllEntitiesWith<ReflectionProbeComponent>())
				probes.push_back(Entity{ entity, m_ActiveScene.Raw() }.GetUUID());
			m_ProbeBaker.Bake(m_ActiveScene, probes);
		};
		goldenHooks.IsBakingProbes = [this]() { return m_ProbeBaker.IsBaking(); };
		goldenHooks.SaveScene = [this]() { SaveScene(); };
		goldenHooks.GenerateWorld = [this](uint32_t seed)
		{
			Entity ground = m_ActiveScene->TryGetEntityWithTag("Ground");
			Entity camera = m_ActiveScene->GetPrimaryCameraEntity();
			if (!ground || !ground.HasComponent<TerrainComponent>() || !camera)
				return false;
			ground.GetComponent<TerrainComponent>().World.Sea = FileSystem::GetEnvironmentVariable("LUX_GOLDEN_WORLD_VIEW") == "sea";
			ground.GetComponent<TerrainComponent>().World.RealLand = FileSystem::GetEnvironmentVariable("LUX_GOLDEN_REALLAND") == "1";
			ground.GetComponent<TerrainComponent>().World.HeightMap = FileSystem::GetEnvironmentVariable("LUX_GOLDEN_HEIGHTMAP");
			const WorldMap map = SceneHierarchyPanel::GenerateWorld(ground, seed);
			if (!map.Roads.empty() && map.Roads.front().Points.size() > 8)
			{
				const std::vector<glm::vec3>& road = map.Roads.front().Points;
				const size_t i = road.size() * 35 / 100;
				const glm::vec3 along = road[i + 4] - road[i];
				auto& transform = camera.GetComponent<TransformComponent>();
				transform.Translation = road[i] + glm::vec3(-0.5f * map.Size, 6.0f, -0.5f * map.Size);
				transform.SetRotationEuler({ -0.06f, std::atan2(-along.x, -along.z), 0.0f });
			}
			// LUX_GOLDEN_WORLD_VIEW picks another standing point for comparing pictures: forest, lake, cave, river, high, aerial, cliff, summit, landmark or edge.
			const std::string view = FileSystem::GetEnvironmentVariable("LUX_GOLDEN_WORLD_VIEW");
			const Ref<Terrain> terrain = AssetManager::GetAsset<Terrain>(ground.GetComponent<TerrainComponent>().Terrain);
			auto look = [&](glm::vec3 from, const glm::vec3& at)
			{
				float height = 0.0f;
				terrain->GetHeight(from.x, from.z, height);
				from.y = std::max(from.y, height + 1.7f);
				const glm::vec3 way = glm::normalize(at - from);
				auto& transform = camera.GetComponent<TransformComponent>();
				transform.Translation = from;
				transform.SetRotationEuler({ std::asin(way.y), std::atan2(-way.x, -way.z), 0.0f });
			};
			const glm::vec3 corner(0.5f * map.Size, 0.0f, 0.5f * map.Size);
			if (view == "forest" && !map.Roads.empty() && map.Roads.front().Points.size() > 8)
			{
				const std::vector<glm::vec3>& road = map.Roads.front().Points;
				const size_t i = road.size() * 35 / 100;
				const glm::vec3 along = glm::normalize(road[i + 4] - road[i]), aside(-along.z, 0.0f, along.x);
				const glm::vec3 from = road[i] - corner + aside * 28.0f;
				look({ from.x, -1.0e4f, from.z }, glm::vec3(from.x, road[i].y - 1.0f, from.z) + (aside + along) * 10.0f);
			}
			else if (view == "river" && !map.Rivers.empty())
			{
				const std::vector<glm::vec3>& river = map.Rivers.front().Points;
				const size_t i = river.size() / 2;
				// From over the water, so no bank or tree is in the way on a bend.
				const glm::vec3 from = glm::mix(river[i - 1], river[i], 0.5f) - corner;
				look(from + glm::vec3(0.0f, 4.0f, 0.0f), river[i + 1] - corner);
			}
			else if (view == "cliff")
			{
				// The steepest face well inside the map, from 90 m out in front of it.
				const float spacing = map.Size / float(map.Resolution - 1);
				const size_t n = map.Resolution, margin = n / 6;
				float best = 0.0f;
				glm::vec3 face(0.0f), out(0.0f, 0.0f, 1.0f);
				for (size_t z = margin; z < n - margin; z += 3)
				{
					for (size_t x = margin; x < n - margin; x += 3)
					{
						const size_t i = z * n + x;
						const glm::vec2 fall(map.Heights[i - 4] - map.Heights[i + 4], map.Heights[i - 4 * n] - map.Heights[i + 4 * n]);
						if (map.Heights[i] > 600.0f && map.Heights[i] < 1700.0f && glm::length(fall) > best)
						{
							best = glm::length(fall);
							face = glm::vec3(x * spacing, map.Heights[i], z * spacing) - corner;
							out = glm::normalize(glm::vec3(fall.x, 0.0f, fall.y));
						}
					}
				}
				look(face + out * 90.0f, face);
			}
			else if (view == "summit" || view == "edge")
			{
				// summit: the highest peak from 2.5 km off. edge: from 60 m up at the map's border, looking out past it.
				const size_t top = std::max_element(map.Heights.begin(), map.Heights.end()) - map.Heights.begin();
				const float spacing = map.Size / float(map.Resolution - 1);
				const glm::vec3 peak = glm::vec3((top % map.Resolution) * spacing, map.Heights[top], (top / map.Resolution) * spacing) - corner;
				if (view == "summit")
				{
					const glm::vec3 away = glm::normalize(glm::vec3(-peak.x, 0.0f, -peak.z) + glm::vec3(1.0f, 0.0f, 0.0f));
					look(peak + away * 2500.0f - glm::vec3(0.0f, 300.0f, 0.0f), peak - glm::vec3(0.0f, 500.0f, 0.0f));
				}
				else
				{
					float height = 0.0f;
					terrain->GetHeight(0.0f, 0.5f * map.Size - 120.0f, height);
					look({ 0.0f, height + 60.0f, 0.5f * map.Size - 120.0f }, { 600.0f, height, 0.5f * map.Size + 900.0f });
				}
			}
			else if (view == "landmark" && !map.Landmarks.empty())
			{
				const glm::vec3 top = map.Landmarks.front() - corner;
				look(top + glm::vec3(170.0f, -30.0f, 90.0f), top - glm::vec3(0.0f, 40.0f, 0.0f));
			}
			else if (view == "sea" && !map.Lakes.empty())
			{
				// From over the water, looking back at the shore.
				const WorldLake& sea = map.Lakes.front();
				const glm::vec3 middle((sea.MinX + sea.MaxX) * 0.5f - corner.x, sea.Level, (sea.MinZ + sea.MaxZ) * 0.5f - corner.z);
				const glm::vec3 inland = glm::normalize(glm::vec3(-middle.x, 0.0f, -middle.z));
				look(middle - inland * 250.0f + glm::vec3(0.0f, 120.0f, 0.0f), middle + inland * 900.0f);
			}
			else if (view == "fall" && !map.Falls.empty())
			{
				const WorldFall& fall = map.Falls.front();
				const glm::vec3 foot = fall.Bottom - corner, way = glm::normalize(glm::vec3(fall.Bottom.x - fall.Top.x, 0.0f, fall.Bottom.z - fall.Top.z));
				look(foot + way * 26.0f + glm::vec3(0.0f, 6.0f, 0.0f), fall.Top - corner);
			}
			else if (view == "bridge" && !map.Roads.empty())
			{
				// The first road point standing well over the ground, seen from off to one side.
				for (const WorldRoad& road : map.Roads)
				{
					for (size_t i = 0; i + 4 < road.Points.size(); i++)
					{
						const glm::vec3 p = road.Points[i] - corner;
						float ground = 0.0f;
						if (road.Width < 3.0f || !terrain->GetHeight(p.x, p.z, ground) || p.y - ground < 2.5f)
							continue;
						const glm::vec3 along = glm::normalize(road.Points[i + 4] - road.Points[i]), aside(-along.z, 0.0f, along.x);
						look(p + aside * 45.0f - along * 25.0f + glm::vec3(0.0f, 9.0f, 0.0f), p + along * 15.0f);
						return true;
					}
				}
			}
			else if (view == "arch" && !map.Landmarks.empty())
			{
				const glm::vec3 at = map.Landmarks.front() - corner + glm::vec3(48.0f, 0.0f, 14.0f);
				float ground = 0.0f;
				terrain->GetHeight(at.x, at.z, ground);
				const float turn = float(seed % 7);
				look({ at.x - std::sin(turn) * 55.0f, ground + 8.0f, at.z + std::cos(turn) * 55.0f }, { at.x, ground + 7.0f, at.z });
			}
			else if (view == "tunnel" || view == "intunnel")
			{
				// The first tunnel: from outside its mouth, or from inside it.
				for (const WorldRoad& road : map.Roads)
				{
					if (road.Tunnels.empty() || road.Tunnels.front().first < 30)
						continue;
					const size_t first = road.Tunnels.front().first;
					const size_t eye = view == "tunnel" ? first - 12 : first + 10;
					const glm::vec3 from = road.Points[eye] - corner, way = glm::normalize(road.Points[eye + 8] - road.Points[eye]);
					auto& transform = camera.GetComponent<TransformComponent>();
					transform.Translation = from + glm::vec3(0.0f, view == "tunnel" ? 4.0f : 2.0f, 0.0f);
					transform.SetRotationEuler({ 0.0f, std::atan2(-way.x, -way.z), 0.0f });
					return true;
				}
			}
			else if (view == "lake" && !map.Lakes.empty())
			{
				const WorldLake& lake = map.Lakes.front();
				const glm::vec3 centre((lake.MinX + lake.MaxX) * 0.5f - corner.x, lake.Level, (lake.MinZ + lake.MaxZ) * 0.5f - corner.z);
				// The first dry spot walking out from the middle.
				glm::vec3 shore = centre;
				for (float out = 0.0f; out < 3000.0f; out += 10.0f)
				{
					float height = 0.0f;
					shore = centre + glm::vec3(out, 0.0f, 0.0f);
					if (terrain->GetHeight(shore.x, shore.z, height) && height > lake.Level + 1.0f)
						break;
				}
				look({ shore.x - 22.0f, lake.Level + 3.5f, shore.z }, { shore.x + 8.0f, lake.Level, shore.z + 60.0f });
			}
			else if ((view == "high" || view == "aerial") && !map.Roads.empty() && map.Roads.front().Points.size() > 8)
			{
				const std::vector<glm::vec3>& road = map.Roads.front().Points;
				const size_t i = road.size() * 35 / 100;
				const glm::vec3 along = glm::normalize(road[i + 4] - road[i]), at = road[i] - corner;
				const float back = view == "high" ? 160.0f : 800.0f, up = view == "high" ? 90.0f : 500.0f;
				look(at - along * back + glm::vec3(0.0f, up, 0.0f), at + along * back * 0.3f);
			}
			else if (view == "chamber" && !map.Caves.empty() && map.Caves.front().Points.size() >= 24)
			{
				const std::vector<glm::vec3>& cave = map.Caves.front().Points;
				const size_t at = cave.size() * 2 / 3;
				auto& transform = camera.GetComponent<TransformComponent>();
				const glm::vec3 from = cave[at - 7] - corner + glm::vec3(0.0f, 2.5f, 0.0f), way = glm::normalize(cave[at] - cave[at - 7]);
				transform.Translation = from;
				transform.SetRotationEuler({ 0.0f, std::atan2(-way.x, -way.z), 0.0f });
			}
			else if ((view == "cave" || view == "cavenear") && !map.Caves.empty() && map.Caves.front().Points.size() > 1)
			{
				const std::vector<glm::vec3>& cave = map.Caves.front().Points;
				const glm::vec3 mouth = cave[0] - corner, in = glm::normalize(cave[1] - cave[0]);
				look(mouth - in * (view == "cave" ? 22.0f : 12.0f) + glm::vec3(0.0f, view == "cave" ? 3.0f : 0.0f, 0.0f), mouth + glm::vec3(0.0f, 2.5f, 0.0f));
			}
			return true;
		};
		goldenHooks.OpenProject = [this](const std::filesystem::path& path) { OpenProject(path); };
		goldenHooks.OpenScene = [this](const std::filesystem::path& path)
		{
			const AssetHandle handle = Project::GetEditorAssetManager()->GetAssetHandleFromFilePath(path);
			if (!handle)
				return false;

			const Ref<Scene> previousScene = m_EditorScene;
			OpenScene(handle);
			return m_EditorScene != previousScene;
		};
		goldenHooks.CpuPick = [this](glm::vec2 uv) { return CastPick(uv); };
		goldenHooks.StartRuntimeExport = [this](const std::filesystem::path& folder, std::string& error)
		{
			// LUX_GOLDEN_EXPORT_RUN drives "Export and Run" for tests.
			ExportRuntimeNow(folder, FileSystem::HasEnvironmentVariable("LUX_GOLDEN_EXPORT_RUN"));
			error = m_RuntimeExportError;
			return m_PendingRuntimeExport.has_value();
		};
		goldenHooks.PollRuntimeExport = [this](std::filesystem::path& root, std::filesystem::path& executable, std::string& error)
		{
			if (m_PendingRuntimeExport)
				return false;
			root = m_LastRuntimeExportRoot;
			executable = m_LastRuntimeExportExecutable;
			error = m_RuntimeExportError;
			if (root.empty() && error.empty())
				error = "Runtime export stopped before producing a package";
			return true;
		};
		m_GoldenCapture = GoldenCapture::CreateFromEnvironment(std::move(goldenHooks));
		ContentBrowserPanel::SetThumbnailWorkPaused(m_GoldenCapture != nullptr);

		// The splash stays up through the first frames (UI_StartupSplashHandOff), so the main window
		// appears with the editor already drawn in it.
		StartupSplash::Report(0.9f, "Drawing the first frame");
		m_StartupSplash->Finish();
	}

	void EditorLayer::OnDetach()
	{
		LUX_PROFILE_FUNCTION("EditorLayer::OnDetach");
		m_GoldenCapture.reset();
		SaveEditorPreferences();
		Application::Get().GetImGuiLayer()->SetBeforeFrameCallback({});
		if (m_Workspaces)
			m_Workspaces->Shutdown();
		if (m_PanelManager)
			m_PanelManager->Serialize();

		// The build subprocess cannot be interrupted, and its worker writes into m_RuntimeBuildJob.
		m_PendingRuntimeExport.reset();
		m_RuntimeBuildJob.Wait();

		// io.IniFilename points into m_ImGuiIniPath, which dies with this layer, but ImGui saves its
		// settings again when the ImGui overlay destroys the context afterwards. Save now, while the
		// path is valid, and stop ImGui from reading the freed string later.
		if (ImGui::GetCurrentContext() && !m_ImGuiIniPath.empty() && !m_Workspaces)
		{
			ImGui::SaveIniSettingsToDisk(m_ImGuiIniPath.c_str());
			ImGui::GetIO().IniFilename = nullptr;
		}

		// Release the active project + asset manager now, while the Vulkan device is still alive.
		// Project::s_AssetManager is a static Ref that would otherwise be destroyed at program exit —
		// long after the device — and freeing its cached scenes' GPU resources (IndexBuffers, etc.)
		// against a dead device segfaults on shutdown. SetActive(nullptr) runs its Shutdown() and drops
		// the reference here instead.
		Project::SetActive(nullptr);

		m_ActiveScene.reset();
		m_EditorScene.reset();
		m_Framebuffer.reset();
		m_CheckerboardTexture.reset();
		m_IconPlay.reset();
		m_IconStop.reset();
		m_IconSimulate.reset();
		m_IconPause.reset();
		m_IconStep.reset();
		m_SquareVA.reset();
		m_FlatColorShader.reset();
		if (m_EditorViewport)
			m_EditorViewport->Shutdown();
		m_EditorViewport.reset();
		m_SceneRenderer.reset();
		m_RendererDebuggerPanel.reset();
		m_ProfilerPanel.reset();
		m_CloudDebugPanel.reset();
		EditorDocs::SetOpenTopicHandler(nullptr);
		m_HelpPanel.reset();
		m_AudioDebugPanel.reset();
		m_SceneRendererPanel.reset();
		m_SceneHierarchyPanel.reset();
		EditorResources::Shutdown();
	}

	void EditorLayer::OnUpdate(Timestep ts)
	{
		LUX_PROFILE_FUNCTION("EditorLayer::OnUpdate");

		if (m_RecoveryAccepted)
			ApplyRecovery();

		// Before the early-out below: presence should still reflect "no project open".
		UpdateDiscordPresence();
		if (Project::GetActive())
		{
			if (auto assetManager = Project::GetEditorAssetManager())
				assetManager->PollSourceFiles(); // re-import what changed on disk
		}
		ApplyGPUPick();
		if (auto textureLibrary = m_PanelManager->GetPanel<TextureLibraryPanel>("TextureLibraryPanel"))
			textureLibrary->Update();

		if (!m_StartupSplash && m_StartupTestFrames > 0 && --m_StartupTestFrames == 0)
		{
			if (!FileSystem::WriteFileAtomically(m_StartupTestReport, std::string("PASS\n")))
				LUX_CORE_ERROR_TAG("Editor", "Cannot publish the startup self-test report");
			Application::Get().QueueEvent([]() { Application::Get().DispatchEvent<WindowCloseEvent, true>(); });
		}

		// May open the capture's project and scene, so it runs before the no-project early-out.
		if (m_GoldenCapture)
			m_GoldenCapture->BeginFrame();

		// With no project open the start screen replaces the viewport, so there is nothing to render.
		if (!m_ActiveScene || !m_EditorViewport || !Project::GetActive())
			return;

		// The scripts in the scene judge the run and log PLAYTEST PASS/FAIL; this only plays it.
		// Before anything reads m_ActiveScene, which Play and Stop replace.
		if (m_PlayTestFrames > 0)
		{
			if (!m_PlayTestStarted)
			{
				m_PlayTestStarted = true;
				OnScenePlay();
				LUX_CORE_INFO_TAG("Editor", "[PlayTest] {} for {} frames", m_SceneState == SceneState::Play ? "playing" : "could not enter Play", m_PlayTestFrames);
			}
			if (m_SceneState != SceneState::Play || --m_PlayTestFrames == 0)
			{
				m_PlayTestFrames = 0;
				if (m_SceneRenderer && m_SceneRenderer->GetOptions().MSAASamples > 1)
				{
					// The Play fixture can request coverage. Verify scheduled passes, not just the saved option.
					const auto active = [&](const char* name)
					{
						const auto* pass = m_SceneRenderer->FindPassProfile(name);
						return pass && pass->GPUActive;
					};
					std::vector<std::string> failures;
					const bool graphValid = RenderGraph::RunValidationSelfTests(&failures);
					for (const auto& failure : failures)
						LUX_CORE_ERROR_TAG("Editor", "[PlayTest] {}", failure);
					const uint32_t samples = m_SceneRenderer->GetVisibilitySamples();
					const bool draws = active("VisibilityDepth") && active("VisibilityResolve") && active("VisibilityCopy");
					if (graphValid && samples > 1 && draws)
						LUX_CORE_INFO_TAG("Editor", "[PlayTest] Visibility MSAA {}x active", samples);
				}
				if (m_SceneState == SceneState::Play)
					OnSceneStop();
				LUX_CORE_INFO_TAG("Editor", "[PlayTest] done");
				Application::Get().QueueEvent([]() { Application::Get().DispatchEvent<WindowCloseEvent, true>(); });
				return;
			}
		}

		// Compiles changed material graphs into the surface shaders; cheap when nothing changed.
		MaterialGraphRegistry::Update();

		if (m_GoldenCapture)
			m_GoldenCapture->ConfigureViewport(*m_EditorViewport);
		m_EditorViewport->SyncSceneViewport(m_ActiveScene);
		m_Framebuffer = m_EditorViewport->GetFramebuffer();
		m_SceneRenderer = m_EditorViewport->GetSceneRenderer();

		// Scene cameras take their aspect from the Game View, which shows them, and from the Scene
		// View while the Game View is closed. Before the scene update, so scripts see it this frame.
		const bool renderGameView = m_GameViewPanel && m_GameViewPanel->PrepareFrame();
		glm::uvec2 cameraViewportSize = m_GameViewPanel ? m_GameViewPanel->GetCameraViewportSize() : glm::uvec2(0);
		const bool capturePrimaryCamera = m_GoldenCapture && m_GoldenCapture->UsesPrimaryCamera();
		if (capturePrimaryCamera || cameraViewportSize.x == 0 || cameraViewportSize.y == 0)
			cameraViewportSize = m_EditorViewport->GetRenderSize();
		m_ActiveScene->OnViewportResize(cameraViewportSize.x, cameraViewportSize.y);

		// A drag the camera already holds keeps it active until the buttons are released. Capturing
		// turns ImGui's mouse off, which clears the Scene View's hover on the next frame, so with
		// another panel focused (an entity picked in the Hierarchy) a hover-only gate dropped the
		// capture every other frame and the camera could not fly or orbit.
		EditorCamera& viewportCamera = m_EditorViewport->GetCamera();
		const bool cameraWasCaptured = viewportCamera.IsMouseCaptured();
		viewportCamera.SetActive(m_EditorViewport->IsVisible() && (m_EditorViewport->IsFocused() || m_EditorViewport->IsHovered() || cameraWasCaptured));
		viewportCamera.SetPanelHeight(m_EditorViewport->GetSize().y);

		if (m_SceneRenderer)
		{
			m_SceneRenderer->GetOptions().ShowPhysicsColliders = m_ShowPhysicsColliders;
			m_SceneRenderer->GetOptions().ShowSelectedInWireframe = m_EditorViewport->IsSelectedWireframeMode();
		}

		// After the editor's own per-frame options, so the capture's fixed settings win.
		if (m_GoldenCapture && m_SceneRenderer)
			m_GoldenCapture->ConfigureFrame(*m_ActiveScene, viewportCamera, *m_SceneRenderer);

		m_Renderer2D->ResetStats();

		// Create selection predicate for 3D rendering (highlights selected entity)
		Entity selectedEntity = {};
		if (m_SceneHierarchyPanel)
			selectedEntity = m_SceneHierarchyPanel->GetSelectedEntity();
		auto isEntitySelected = [selectedEntity](Entity entity) -> bool {
			return selectedEntity && entity == selectedEntity;
			};
		auto renderSceneView = [&]()
		{
			if (capturePrimaryCamera)
				m_ActiveScene->OnRenderRuntime(m_SceneRenderer);
			else
				m_ActiveScene->OnRenderEditor(m_SceneRenderer, viewportCamera, isEntitySelected);
		};

		bool gameViewRendered = false;
		switch (m_SceneState)
		{
		case SceneState::Edit:
		{
			viewportCamera.OnUpdate(ts);
			// Systems that ask for it play in the editor (the Particle System's Preview In Editor), and the one the Particle Editor shows.
			if (m_ParticleEditorPanel)
			{
				m_ParticleEditorPanel->SetTarget(m_SceneHierarchyPanel ? m_SceneHierarchyPanel->GetSelectedEntity() : Entity{});
				m_ActiveScene->SetParticlePreviewEntity(m_ParticleEditorPanel->GetPreviewEntity());
			}
			m_ActiveScene->UpdateParticles(m_GoldenCapture ? m_GoldenCapture->ParticleTimestep(ts) : ts, true);
			m_ProbeBaker.Update(m_ActiveScene);

			// When SceneRenderer is ready, let it own the full visible frame and
			// composite the 2D pass on top of the 3D result. Falling back to the
			// old Renderer2D-only path keeps the editor usable during init.
			if (m_SceneRenderer && m_SceneRenderer->IsReady())
				renderSceneView();
			else
				m_ActiveScene->OnUpdateEditor(ts, viewportCamera);
			break;
		}
		case SceneState::Simulate:
		{
			m_ProbeBaker.Cancel();
			viewportCamera.OnUpdate(ts);

			// Update simulation first so the rendered frame matches the latest
			// physics state, then render the composed 3D + 2D scene.
			m_ActiveScene->OnUpdateSimulation(ts);
			if (m_SceneRenderer && m_SceneRenderer->IsReady())
				m_ActiveScene->OnRenderSimulation(m_SceneRenderer, viewportCamera, isEntitySelected);
			else
				m_ActiveScene->RenderScene(viewportCamera); // 2D only, until the scene renderer is ready
			break;
		}
		case SceneState::Play:
		{
			m_ProbeBaker.Cancel();
			viewportCamera.OnUpdate(ts);

			// Runtime has to update before rendering so sprites, circles and text appear in their
			// current positions. The Scene View keeps the editor camera; the Game View below
			// renders the primary camera.
			if (!capturePrimaryCamera && m_SceneRenderer && m_SceneRenderer->IsReady() && m_ActiveScene->CanUpdateOnSimulationThread())
			{
				// Both views draw the previous update while this one runs.
				const std::function<void()> sceneView = m_ActiveScene->PrepareRenderEditor(m_SceneRenderer, viewportCamera, isEntitySelected);
				const std::function<void()> gameView = renderGameView ? m_GameViewPanel->PrepareRender() : std::function<void()>{};
				m_SimulationThread.Fork([scene = m_ActiveScene, ts]() mutable { scene->OnUpdateRuntime(ts); }, [&sceneView, &gameView]()
					{
						if (sceneView)
							sceneView();
						if (gameView)
							gameView();
					});
				gameViewRendered = true;
				break;
			}

			m_ActiveScene->OnUpdateRuntime(ts);
			if (m_SceneRenderer && m_SceneRenderer->IsReady())
				renderSceneView();
			break;
		}
		}

		// Right-click does not focus an ImGui window, so a drag started over an unfocused Scene View
		// focuses it here, as a left-click would; otherwise the Hierarchy's own shortcuts stay live.
		if (!cameraWasCaptured && viewportCamera.IsMouseCaptured() && !m_EditorViewport->IsFocused())
			m_FocusSceneViewRequested = true;

		if (renderGameView && !gameViewRendered)
			m_GameViewPanel->Render();

		if (!m_GoldenCapture || !m_GoldenCapture->SuppressOverlays())
		{
			LUX_PROFILE_SCOPE("EditorLayer::OnOverlayRender");
			OnOverlayRender();
		}
		if (m_SceneRenderer)
			m_SceneRenderer->ResolveToOutput();
		{
			LUX_PROFILE_SCOPE("SceneRenderer::WaitForThreads");
			SceneRenderer::WaitForThreads();
		}

		if (m_GoldenCapture)
			m_GoldenCapture->EndFrame(m_SceneRenderer, m_ActiveScene);
	}

	void EditorLayer::OnImGuiRender()
	{
		LUX_PROFILE_FUNCTION("EditorLayer::OnImGuiRender");
		m_Workspaces->SetEnabled(Project::GetActive() != nullptr);

		// Must be called once per frame before any other ImGuizmo function.
		// Without this, IsOver() / IsUsing() return stale state and Manipulate()
		// produces garbage transforms.
		ImGuizmo::BeginFrame();

		UpdateGamepadNavigation();
		// Before any window: a finished build may resume an export, which stops Play and saves.
		UpdateRuntimeBuild();

		// A script asked to load another scene (C# Scene.Load). Here and not in OnUpdate: this runs while the render thread
		// is idle, and swapping the scene frees the old one's GPU resources (the Play button works in the same phase).
		if (m_SceneState == SceneState::Play && m_ActiveScene)
		{
			if (const AssetHandle requested = m_ActiveScene->TakeSceneLoadRequest())
				SwitchPlayScene(requested);
		}

		static bool dockspaceOpen = true;
		static bool opt_fullscreen_persistent = true;
		bool opt_fullscreen = opt_fullscreen_persistent;
		static ImGuiDockNodeFlags dockspace_flags = ImGuiDockNodeFlags_None;

		GLFWwindow* nativeWindow = Application::Get().GetWindow().GetNativeWindow();
		const bool isWindowMaximized = nativeWindow && glfwGetWindowAttrib(nativeWindow, GLFW_MAXIMIZED);

		ImGuiWindowFlags window_flags = ImGuiWindowFlags_NoDocking;
		if (opt_fullscreen)
		{
			ImGuiViewport* viewport = ImGui::GetMainViewport();
			ImGui::SetNextWindowPos(viewport->Pos);
			ImGui::SetNextWindowSize(viewport->Size);
			ImGui::SetNextWindowViewport(viewport->ID);
			ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
			ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, isWindowMaximized ? 0.0f : 3.0f);
			window_flags |= ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse |
				ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove;
			window_flags |= ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus;
		}

		if (dockspace_flags & ImGuiDockNodeFlags_PassthruCentralNode)
			window_flags |= ImGuiWindowFlags_NoBackground;

		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
		const bool dockspaceVisible = ImGui::Begin("Lux Editor", &dockspaceOpen, window_flags);
		ImGui::PopStyleVar();

		if (opt_fullscreen)
			ImGui::PopStyleVar(2);

		if (dockspaceVisible)
		{
			ImGuiIO& io = ImGui::GetIO();
			m_TitlebarHeight = k_TitlebarHeight * ImGui::GetStyle()._MainScale;

			UI_DrawTitlebar();
			if (!isWindowMaximized)
			{
				ImGuiEx::ScopedColour borderColour(ImGuiCol_Border, Colors::Theme::borderSubtle);
				ImGuiEx::RenderWindowOuterBorders(ImGui::GetCurrentWindow());
			}

			ImGui::SetCursorPosY(m_TitlebarHeight);
			ImGui::Dummy(ImVec2(0.0f, 0.0f));

			// No project open: an empty workspace with the splash over it (it cannot be dismissed until a
			// project opens). The dockspace is kept alive without being drawn, so the saved layout is
			// still there when a project opens, and no panel runs against a missing project.
			if (!Project::GetActive() && m_SplashScreen)
			{
				if (io.ConfigFlags & ImGuiConfigFlags_DockingEnable)
					ImGui::DockSpace(ImGui::GetID("MyDockSpace"), ImVec2(0.0f, 0.0f), ImGuiDockNodeFlags_KeepAliveOnly);

				m_SplashScreen->OnImGuiRender(m_TitlebarHeight);
				UI_AboutPopup();
#if LUX_ENABLE_PROFILING
				UI_TracyPopup();
#endif
				UI_ProjectDialogs();
				ImGui::End(); // Lux Editor
				UI_StartupSplashHandOff();
				return;
			}

			m_Workspaces->SetEnabled(Project::GetActive() != nullptr);
			m_Workspaces->DrawPopups();
			DrawNewRelease();
#ifndef LUX_DIST
			DrivePanelSmoke();
#endif
			if (io.ConfigFlags & ImGuiConfigFlags_DockingEnable)
			{
				const ImGuiID dockspace = ImGui::GetID("MyDockSpace");
				const float statusHeight = EditorChrome::StatusBarHeight * ImGui::GetStyle()._MainScale;
				const float railWidth = ImFloor(EditorChrome::RailWidth * ImGui::GetStyle()._MainScale);
				const ImVec2 origin = ImGui::GetCursorScreenPos();
				const ImVec2 available = ImGui::GetContentRegionAvail();
				const float height = available.y - statusHeight;
				if (available.x > railWidth && height > 0.0f)
					UI_PanelRail(origin, {railWidth, height});
				ImGui::SetCursorScreenPos({origin.x + railWidth, origin.y});
				m_Workspaces->DrawDockSpace(dockspace, {available.x - railWidth, height});
				UI_StatusBar(statusHeight);
			}

			if (m_FocusSceneViewRequested)
				m_PanelManager->SetOpen(Hash::GenerateFNVHash("SceneViewPanel"), true);
			Application::Get().GetImGuiLayer()->AllowInputEvents(false);
			UpdateCloudPanel();
			m_PanelManager->OnImGuiRender();

			// After the panels have drawn (and possibly signalled an edit), decide whether to record
			// an undo snapshot. Runs here so it sees this frame's edits and the final active-item state.
			PollSceneEditForUndo();
			UpdateAutosave();

			// Tool requests run against the scene the user sees, and only between the user's own
			// edits, so a tool edit never merges into (or splits) a user's undo step.
			if (m_ToolHost)
			{
				m_ToolHost->SetScene(m_ActiveScene, m_SceneState == SceneState::Edit);
				if (!m_UndoCommitPending && !EditorStack::Get().HasPendingSceneEdit() && !ImGui::IsAnyItemActive())
					m_ToolHost->ProcessQueue();
			}
			UI_UndoToast();
			UI_ScriptToast();
			UI_PrefabEditBanner();

			RenderRuntimeExportWindow();
			UI_RuntimeExportProgress();
			if (auto browser = m_PanelManager->GetPanel<ContentBrowserPanel>(CONTENT_BROWSER_PANEL_ID))
				browser->DrawImportProgress();

			if (m_ShowImGuiMetrics)
				ImGui::ShowMetricsWindow(&m_ShowImGuiMetrics);
			if (m_ShowImGuiStyleEditor)
				ImGui::ShowStyleEditor();
			UI_AboutPopup();
#if LUX_ENABLE_PROFILING
			UI_TracyPopup();
#endif
			UI_ProjectDialogs();

			// Command palette overlay — drawn late, brings itself to front via SetNextWindowFocus.
			// Its shortcut is handled in OnEvent, before any panel can take the key.
			if (m_CommandPalette)
				m_CommandPalette->OnImGuiRender();

			if (m_SplashScreen)
				m_SplashScreen->OnImGuiRender(m_TitlebarHeight);
		}

		ImGui::End(); // Lux Editor
		UI_StartupSplashHandOff();
	}

	void EditorLayer::UI_DrawSceneView(bool& open)
	{
		// Scene View panel
		if (m_FocusSceneViewRequested)
		{
			ImGui::SetNextWindowFocus();
			m_FocusSceneViewRequested = false;
		}
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2{ 0, 0 });
		if (m_GoldenCapture)
			m_GoldenCapture->PrepareScenePanel();
		const bool viewportReady = m_EditorViewport && m_EditorViewport->BeginImGui(&open);
		if (m_EditorViewport)
		{
			Application::Get().GetImGuiLayer()->AllowInputEvents(m_EditorViewport->IsFocused() || m_EditorViewport->IsHovered());

			if (viewportReady)
			{
				const glm::vec2& viewportSize = m_EditorViewport->GetSize();
				const glm::vec2* viewportBounds = m_EditorViewport->GetBounds();

				Ref<Image2D> viewportImage = m_EditorViewport->GetDisplayImage();
				bool renderedViewportImage = false;
				if (viewportImage)
				{
					// Draw into the letterboxed rect rather than filling the panel, so a render
					// whose aspect differs from the panel (a fixed 1920x1080 target on a 4K or
					// ultrawide viewport) keeps its framing instead of being stretched. The
					// panel background shows through as the bars.
					const glm::vec2* imageBounds = m_EditorViewport->GetImageBounds();
					const glm::vec2 imageSize = m_EditorViewport->GetImageSize();
					const ImVec2 cursor = ImGui::GetCursorPos();
					ImGui::SetCursorPos(ImVec2{
						cursor.x + (imageBounds[0].x - viewportBounds[0].x),
						cursor.y + (imageBounds[0].y - viewportBounds[0].y) });

					ImTextureID texID = GetImGuiTextureID(viewportImage);
					ImGui::Image(texID, ImVec2{ imageSize.x, imageSize.y }, ImVec2{ 0, 0 }, ImVec2{ 1, 1 });
					renderedViewportImage = true;
				}

				if (renderedViewportImage && ImGui::BeginDragDropTarget())
				{
					if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM"))
					{
						AssetHandle handle = *(AssetHandle*)payload->Data;
						const AssetType assetType = AssetManager::GetAssetType(handle);
						if (assetType == AssetType::Scene)
						{
							OpenScene(handle);
						}
						else if ((assetType == AssetType::Texture || assetType == AssetType::SpriteSheet) && m_SceneState == SceneState::Edit && m_ActiveScene)
						{
							CreateDroppedSprite(handle, assetType);
						}
						else if ((assetType == AssetType::MeshSource || assetType == AssetType::StaticMesh) && m_ActiveScene)
						{
							std::string entityName = "Static Mesh";
							if (Ref<EditorAssetManager> editorAssetManager = Project::GetEditorAssetManager())
							{
								const AssetMetadata metadata = editorAssetManager->GetMetadata(handle);
								if (metadata.IsValid() && !metadata.FilePath.empty())
									entityName = metadata.FilePath.stem().string();
							}

							Entity entity = m_ActiveScene->CreateEntity(entityName);
							auto& staticMesh = entity.AddComponent<StaticMeshComponent>();
							staticMesh.StaticMesh = handle;

							if (m_SceneHierarchyPanel)
								m_SceneHierarchyPanel->SetSelectedEntity(entity);
						}
					}
					const ImGuiPayload* drag = ImGui::GetDragDropPayload();
					if (m_SceneState == SceneState::Edit && drag && drag->IsDataType(TextureLibrary::PayloadType))
						AcceptTextureLibraryMaterial(CastMousePick(), std::nullopt);
					ImGui::EndDragDropTarget();
				}

				const bool paintingTiles = UpdateTilePainting();
				const bool sculptingTerrain = UpdateTerrainSculpting(ImGui::GetIO().DeltaTime) | UpdateEnvironmentPainting();
				if (m_ActiveScene)
				{
					const Entity selected = m_SceneHierarchyPanel && m_SceneState == SceneState::Edit && !paintingTiles
						? m_SceneHierarchyPanel->GetSelectedEntity() : Entity{};
					m_Collider2DTool.OnViewport(selected, m_EditorViewport->GetCamera(), m_EditorViewport->GetImageBounds(), m_EditorViewport->IsHovered());
				}

				UI_ToolShelf();
				UI_ViewportPerformanceHUD();
				UI_AcousticMaterialLegend();
				UI_RoomAcousticsReadout();

				// Gizmos
				Entity selectedEntity = {};
				if (m_SceneHierarchyPanel)
					selectedEntity = m_SceneHierarchyPanel->GetSelectedEntity();
				// Folders have no user-editable transform, so they get no gizmo.
				if (selectedEntity && m_GizmoType != -1 && !paintingTiles && !sculptingTerrain && !m_Collider2DTool.IsEditing() && !selectedEntity.HasComponent<FolderComponent>())
				{
					const bool view2D = m_EditorViewport->GetCamera().Is2DMode();
					ImGuizmo::SetOrthographic(view2D);
					ImGuizmo::SetDrawlist();
					// The image rect, not the panel rect - the gizmo has to line up with the
					// rendered image, which is inset by the letterbox bars when the render
					// aspect differs from the panel's.
					const glm::vec2* gizmoBounds = m_EditorViewport->GetImageBounds();
					const glm::vec2 gizmoSize = m_EditorViewport->GetImageSize();
					ImGuizmo::SetRect(gizmoBounds[0].x, gizmoBounds[0].y, gizmoSize.x, gizmoSize.y);

					glm::mat4 cameraView, cameraProjection;
					GetViewportCameraMatrices(cameraView, cameraProjection);

					glm::mat4 transform = m_ActiveScene->GetWorldSpaceTransformMatrix(selectedEntity);

					const bool controlSnap = Input::IsKeyDown(Key::LeftControl) || Input::IsKeyDown(Key::RightControl);
					bool snap = m_UseGizmoSnap || controlSnap;
					float snapValue = m_GizmoType == ImGuizmo::OPERATION::ROTATE ? m_RotationSnapValue
						: m_GizmoType == ImGuizmo::OPERATION::SCALE ? m_ScaleSnapValue : m_TranslationSnapValue;
					// The 2D view moves and scales in the plane and rotates about Z only.
					int gizmoOperation = m_GizmoType;
					if (view2D)
					{
						gizmoOperation = m_GizmoType == ImGuizmo::OPERATION::ROTATE ? ImGuizmo::ROTATE_Z
							: m_GizmoType == ImGuizmo::OPERATION::SCALE ? (ImGuizmo::SCALE_X | ImGuizmo::SCALE_Y)
							: (ImGuizmo::TRANSLATE_X | ImGuizmo::TRANSLATE_Y);
						if (m_PixelSnap2D && m_GizmoType == ImGuizmo::OPERATION::TRANSLATE)
						{
							snap = true;
							snapValue = 1.0f / m_PixelsPerUnit2D;
						}
					}
					float snapValues[3] = { snapValue, snapValue, snapValue };

					// Selected entities under another selected one already move with it.
					std::vector<Entity> gizmoTargets = m_SceneHierarchyPanel->GetSelectedEntities();
					std::erase_if(gizmoTargets, [&gizmoTargets](Entity candidate)
						{
							return candidate.HasComponent<FolderComponent>()
								|| std::ranges::any_of(gizmoTargets, [candidate](Entity other) { return other.IsAncestorOf(candidate); });
						});

					const glm::mat4 transformBefore = transform;

					ImGuizmo::Manipulate(
						glm::value_ptr(cameraView),
						glm::value_ptr(cameraProjection),
						(ImGuizmo::OPERATION)gizmoOperation,
						ImGuizmo::LOCAL,
						glm::value_ptr(transform),
						nullptr,
						snap ? snapValues : nullptr);

					if (ImGuizmo::IsUsing())
					{
						// The primary entity's world-space change, applied to the whole selection.
						const float beforeDeterminant = glm::determinant(transformBefore);
						const bool hasDelta = beforeDeterminant != 0.0f && std::isfinite(beforeDeterminant);
						const glm::mat4 delta = hasDelta ? transform * glm::inverse(transformBefore) : glm::mat4(1.0f);
						for (Entity target : gizmoTargets)
						{
							if (!hasDelta && target != selectedEntity)
								continue;

							glm::mat4 local = target == selectedEntity ? transform : delta * m_ActiveScene->GetWorldSpaceTransformMatrix(target);
							glm::vec3 translation, scale;
							glm::quat rotationQuat;
							bool parentInvertible = true;
							if (Entity parent = target.GetParent())
							{
								const glm::mat4 parentTransform = m_ActiveScene->GetWorldSpaceTransformMatrix(parent);
								const float determinant = glm::determinant(parentTransform);
								parentInvertible = determinant != 0.0f && std::isfinite(determinant);
								if (parentInvertible)
									local = glm::inverse(parentTransform) * local;
							}
							if (parentInvertible && Math::DecomposeTransform(local, translation, rotationQuat, scale))
							{
								auto& targetTransform = target.GetComponent<TransformComponent>();
								targetTransform.Translation = translation;
								targetTransform.SetRotationEuler(glm::eulerAngles(rotationQuat));
								targetTransform.Scale = scale;
							}
							else if (!m_GizmoWasUsing)
							{
								LUX_CORE_ERROR_TAG("Editor", "Cannot edit entity {}: gizmo or parent transform is singular", target.Name());
							}
						}
					}

					// Record one undo step when a gizmo drag finishes (the transform is mutated above
					// but not through a property widget, so it doesn't raise the ImGuiEx signal).
					const bool gizmoUsing = ImGuizmo::IsUsing();
					if (m_GizmoWasUsing && !gizmoUsing)
					{
						const char* gizmoLabel = m_GizmoType == ImGuizmo::OPERATION::ROTATE ? "Rotate"
							: m_GizmoType == ImGuizmo::OPERATION::SCALE ? "Scale" : "Move";
						std::vector<UUID> edited;
						for (Entity target : gizmoTargets)
							edited.push_back(target.GetUUID());
						EditorStack::Get().MarkEntitiesEdited(edited, gizmoLabel);
					}
					m_GizmoWasUsing = gizmoUsing;
				}
			}

			m_EditorViewport->EndImGui();
		}
		ImGui::PopStyleVar();

		// Only while the viewport is the visible tab, so it never sits over Beam.
		if (m_EditorViewport->IsVisible())
		{
			UI_ViewportOrientationGizmo();
		}
	}

	void EditorLayer::UI_StartupSplashHandOff()
	{
		// After every editor window, so the splash is drawn over them where it shares their viewport.
		if (m_StartupSplash && !m_StartupSplash->DrawUntilPresented())
			m_StartupSplash.reset();   // shows the main window, the editor already presented into it
	}

	void EditorLayer::UI_AboutPopup()
	{
		DrawAboutCard(m_ShowAboutPopup, [this] { OpenHelpTopic(HelpPanel::HomeTopic); });
	}

#if LUX_ENABLE_PROFILING
	void EditorLayer::OpenTracy()
	{
		if (m_TracyInstall.valid())
			return; // the dialog already says it is downloading

		m_TracyMessage.clear();
		if (const auto executable = TracyViewer::Find(); !executable.empty())
		{
			m_TracyMessage = TracyViewer::Launch(executable);
			m_ShowTracyPopup = !m_TracyMessage.empty();
			if (m_ShowTracyPopup)
				LUX_CONSOLE_LOG_ERROR("Open Tracy: {}", m_TracyMessage);
		}
		else
		{
			LUX_CONSOLE_LOG_WARN("Open Tracy: Tracy {} is not installed.", TracyViewer::Version());
			m_ShowTracyPopup = true;
		}
	}

	void EditorLayer::UI_TracyPopup()
	{
		if (m_TracyInstall.valid() && m_TracyInstall.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
		{
			m_TracyMessage = m_TracyInstall.get();
			if (m_TracyMessage.empty())
				OpenTracy();
			else
			{
				LUX_CONSOLE_LOG_ERROR("Open Tracy: {}", m_TracyMessage);
				m_ShowTracyPopup = true; // also when the download was hidden
			}
		}

		constexpr const char* title = "Open Tracy";
		if (m_ShowTracyPopup && !ImGui::IsPopupOpen(title))
			ImGui::OpenPopup(title);
		ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
		if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
			return;

		const std::string version = TracyViewer::Version();
		const bool offer = !m_TracyInstall.valid() && m_TracyMessage.empty() && TracyViewer::CanInstall();
		ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
		if (m_TracyInstall.valid())
			ImGui::Text("Downloading Tracy %s...", version.c_str());
		else if (!m_TracyMessage.empty())
			ImGui::TextWrapped("%s", m_TracyMessage.c_str());
		else if (offer)
		{
			ImGui::Text("Tracy %s is not installed. Download it from github.com/wolfpld/tracy (about 12 MB)?", version.c_str());
			const std::string folder = TracyViewer::InstallDirectory().string();
			ImGui::TextDisabled("It goes to %s", folder.c_str());
		}
		else
			ImGui::Text("Tracy %s was not found. It has no download for this system; build it with: python scripts/DevTools.py", version.c_str());
		ImGui::PopTextWrapPos();
		ImGui::Spacing();

		if (offer)
		{
			if (ImGui::Button("Download and open"))
			{
				LUX_CONSOLE_LOG_INFO("Open Tracy: downloading Tracy {}...", version);
				m_TracyInstall = std::async(std::launch::async, &TracyViewer::Install);
			}
			ImGui::SameLine();
		}
		// A download goes on when hidden, and Tracy opens once it is done.
		const bool close = ImGui::Button(offer ? "Cancel" : m_TracyInstall.valid() ? "Hide" : "Close")
			|| (!m_TracyInstall.valid() && m_TracyMessage.empty() && !TracyViewer::Find().empty());
		if (close)
		{
			m_ShowTracyPopup = false;
			ImGui::CloseCurrentPopup();
		}
		ImGui::EndPopup();
	}
#endif

	void EditorLayer::UI_ProjectDialogs()
	{
		ImGuiViewport* mainViewport = ImGui::GetMainViewport();
		UI_RecoveryDialog();

		// The upgrade offer.
		if (m_PendingProjectUpgrade && !ImGui::IsPopupOpen("Upgrade Project"))
			ImGui::OpenPopup("Upgrade Project");
		ImGui::SetNextWindowPos(mainViewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
		if (ImGui::BeginPopupModal("Upgrade Project", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
		{
			bool upgrade = false, cancel = false;
			if (!m_PendingProjectUpgrade)
				cancel = true;
			else
			{
				const PendingProjectUpgrade& pending = *m_PendingProjectUpgrade;
				const std::string maker = pending.Report.EngineVersion.empty() ? std::string("an earlier Lux") : std::format("Lux {}", pending.Report.EngineVersion);
				ImGui::PushTextWrapPos(ImGui::GetFontSize() * 34.0f);
				ImGui::TextWrapped("%s was last saved by %s. This Lux can bring %zu of its files up to the current format.", pending.Path.filename().string().c_str(), maker.c_str(), pending.Report.Files.size());
				ImGui::Spacing();
				ImGui::TextWrapped("Before anything changes, the original files are copied to the project's .luxbackup folder. Once upgraded, an older Lux may not open the project.");
				ImGui::PopTextWrapPos();
				ImGui::Spacing();
				upgrade = ImGui::Button("Upgrade and Open##project_upgrade");
				ImGui::SameLine();
				cancel = ImGui::Button("Cancel##project_upgrade_cancel");
			}
			if (upgrade || cancel)
				ImGui::CloseCurrentPopup();
			ImGui::EndPopup();

			if (cancel)
				m_PendingProjectUpgrade.reset();
			if (upgrade)
			{
				const PendingProjectUpgrade pending = *m_PendingProjectUpgrade;
				m_PendingProjectUpgrade.reset();
				const ProjectUpgrade::Result result = ProjectUpgrade::Upgrade(pending.Path, pending.Report);
				if (result.Ok)
				{
					LUX_CORE_WARN_TAG("Project", "The originals of the upgraded files are in '{}'", result.Backup.string());
					OpenProject(pending.Path);
				}
				else
				{
					LUX_CORE_ERROR_TAG("Project", "{}", result.Error);
					m_ProjectNotice = result.Error;
				}
			}
		}

		// A project that cannot be opened.
		if (!m_ProjectNotice.empty() && !ImGui::IsPopupOpen("Project Not Opened"))
			ImGui::OpenPopup("Project Not Opened");
		ImGui::SetNextWindowPos(mainViewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
		if (ImGui::BeginPopupModal("Project Not Opened", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
		{
			ImGui::PushTextWrapPos(ImGui::GetFontSize() * 34.0f);
			ImGui::TextWrapped("%s", m_ProjectNotice.c_str());
			ImGui::PopTextWrapPos();
			ImGui::Spacing();
			const bool close = ImGui::Button("Close##project_notice") || m_ProjectNotice.empty();
			if (close)
				ImGui::CloseCurrentPopup();
			ImGui::EndPopup();
			if (close)
				m_ProjectNotice.clear();
		}
	}

	void EditorLayer::SetEditorLayoutMode(bool simple)
	{
		m_SimpleLayout = simple;
		m_Workspaces->RequestDefault(simple);
	}

	void EditorLayer::RegisterCommands()
	{
		m_CommandPalette->Clear();

		auto add = [this](const char* name, const char* category, const std::string& shortcut,
			std::function<void()> action, std::function<bool()> enabled = nullptr)
		{
			m_CommandPalette->Register({ name, category, shortcut, std::move(action), std::move(enabled) });
		};

		// File
		add("New Scene", "File", EditorShortcuts::Label(EditorShortcuts::Action::NewScene), [this] { NewScene(); });
		add("Save Scene", "File", EditorShortcuts::Label(EditorShortcuts::Action::SaveScene), [this] { SaveScene(); });
		add("Save Scene As…", "File", EditorShortcuts::Label(EditorShortcuts::Action::SaveSceneAs), [this] { SaveSceneAs(); });
		add("Open Project…", "File", EditorShortcuts::Label(EditorShortcuts::Action::OpenProject), [this] { OpenProject(); });
		add("Save Project", "File", "", [this] { SaveProject(); });
		add("Export Runtime…", "File", "", [this] { ExportRuntime(); });
		add("Exit", "File", "", []
		{
			Application::Get().QueueEvent([] { Application::Get().DispatchEvent<WindowCloseEvent, true>(); });
		});

		// Edit
		add("Undo", "Edit", EditorShortcuts::Label(EditorShortcuts::Action::Undo), [this] { UndoSceneEdit(); }, [this] { return !ActiveUndoStack().empty(); });
		add("Redo", "Edit", EditorShortcuts::Label(EditorShortcuts::Action::Redo), [this] { RedoSceneEdit(); }, [this] { return !ActiveRedoStack().empty(); });
		add("Reload C# Assembly", "Edit", EditorShortcuts::Label(EditorShortcuts::Action::ReloadScripts), [this]
		{
			ReloadScriptsWithFeedback();
		});
		add("Reload All Shaders", "Edit", EditorShortcuts::Label(EditorShortcuts::Action::ReloadShaders), [] { Renderer::ReloadShaders(true); });

		// Scene transport
		add("Play", "Scene", "", [this] { OnScenePlay(); }, [this] { return m_SceneState == SceneState::Edit; });
		add("Simulate Physics", "Scene", "", [this] { OnSceneSimulate(); }, [this] { return m_SceneState == SceneState::Edit; });
		add("Stop", "Scene", "", [this] { OnSceneStop(); }, [this] { return m_SceneState != SceneState::Edit; });
		add("Pause / Resume", "Scene", EditorShortcuts::Label(EditorShortcuts::Action::PauseGame), [this] { OnScenePause(); }, [this] { return m_SceneState != SceneState::Edit; });
		add("Step One Frame", "Scene", EditorShortcuts::Label(EditorShortcuts::Action::StepFrame), [this] { OnSceneStepFrame(); }, [this] { return m_SceneState != SceneState::Edit && m_ActiveScene->IsPaused(); });

		// View
		add("Reset Window Layout", "View", "", [this] { m_Workspaces->RequestReset(); });
		add("Bookmark Selected Entity", "View", EditorShortcuts::Label(EditorShortcuts::Action::BookmarkEntity), [this] { ToggleEntityBookmark(); },
			[this] { return SelectionManager::GetSelectionCount(SelectionContext::Scene) > 0; });
		add("Create Prefab from Selection", "Edit", "", [this] { CreatePrefabFromSelection(); },
			[this] { return SelectionManager::GetSelectionCount(SelectionContext::Scene) > 0; });

		using Action = EditorShortcuts::Action;
		for (const auto& [tool, action] : { std::pair{ EditorTool::Select, Action::GizmoNone }, { EditorTool::Move, Action::GizmoTranslate },
			{ EditorTool::Rotate, Action::GizmoRotate }, { EditorTool::Scale, Action::GizmoScale }, { EditorTool::Sculpt, Action::ToolSculpt },
			{ EditorTool::PaintTerrain, Action::ToolPaintTerrain }, { EditorTool::Grass, Action::ToolGrass }, { EditorTool::River, Action::ToolRiver },
			{ EditorTool::Mist, Action::ToolMist }, { EditorTool::Tiles, Action::ToolTiles }, { EditorTool::Collider2D, Action::ToolCollider2D } })
			add(EditorShortcuts::Name(action), "Scene", EditorShortcuts::Label(action), [this, tool = tool] { SetTool(tool); });

		// A toggle-open command for every registered panel, resolved by ID at run time.
		for (auto& [id, panelData] : m_PanelManager->GetPanels(PanelCategory::View))
		{
			const uint32_t panelID = id;
			add(panelData.Name, "Panel", "", [this, panelID]
			{
				if (PanelData* data = m_PanelManager->GetPanelData(panelID))
					data->IsOpen = true;
			});
		}

		// Tools
		add("ImGui Metrics", "Tools", "", [this] { m_ShowImGuiMetrics = true; });
		add("ImGui Style Editor", "Tools", "", [this] { m_ShowImGuiStyleEditor = true; });
		add("Manual", "Help", EditorShortcuts::Label(EditorShortcuts::Action::Manual), [this] { OpenHelpTopic(HelpPanel::HomeTopic); });
		add("Getting Started: Your First Game", "Help", "", [this] { OpenHelpTopic("getting-started/first-game"); });
		add("Open User Data Folder", "Help", "", [] { FileSystem::OpenDirectoryInExplorer(FileSystem::GetPersistentStoragePath()); });
		add("About " LUX_EDITOR_NAME, "Help", "", [this] { m_ShowAboutPopup = true; });
#if LUX_ENABLE_PROFILING
		add("Open Tracy", "Tools", "", [this] { OpenTracy(); });
#endif
	}

	void EditorLayer::SetCameraBookmark(int slot)
	{
		if (slot < 1 || slot > 9 || !m_EditorViewport)
			return;

		const EditorCamera& camera = m_EditorViewport->GetCamera();
		CameraBookmark& bookmark = m_CameraBookmarks[slot];
		bookmark.FocalPoint = camera.GetFocalPoint();
		bookmark.Distance = camera.GetDistance();
		bookmark.Pitch = camera.GetPitch();
		bookmark.Yaw = camera.GetYaw();
		bookmark.Set = true;
	}

	void EditorLayer::JumpToCameraBookmark(int slot)
	{
		if (slot < 1 || slot > 9 || !m_EditorViewport)
			return;

		const CameraBookmark& bookmark = m_CameraBookmarks[slot];
		if (!bookmark.Set)
			return;

		m_EditorViewport->GetCamera().SetOrbitState(bookmark.FocalPoint, bookmark.Distance, bookmark.Pitch, bookmark.Yaw);
	}

	void EditorLayer::CreatePrefabFromSelection()
	{
		const auto& selections = SelectionManager::GetSelections(SelectionContext::Scene);
		if (selections.empty() || !m_EditorScene)
			return;

		Entity entity = m_EditorScene->TryGetEntityWithUUID(selections.front());
		if (!entity)
			return;

		Ref<Prefab> prefab = Ref<Prefab>::Create();
		std::unordered_map<UUID, UUID> sourceToPrefab;
		prefab->Create(entity, true, &sourceToPrefab);

		auto assetManager = Project::GetEditorAssetManager();
		const std::string extension = assetManager->GetDefaultExtensionForAssetType(AssetType::Prefab);
		const std::filesystem::path targetPath = FileSystem::GetUniqueFileName(
			Project::GetActiveAssetDirectory() / (entity.GetName() + extension));
		const std::filesystem::path relativePath = std::filesystem::relative(targetPath, Project::GetActiveAssetDirectory());

		// Write the prefab's hierarchy (a scene) to disk, then register it as an asset — PrefabSerializer
		// handles both directions from here on. A fresh prefab has no base (0).
		PrefabSerializer::WritePrefabFile(targetPath, prefab->GetScene(), 0);

		const AssetHandle handle = assetManager->ImportAsset(relativePath);
		if (handle)
		{
			// Link the source hierarchy to the new prefab so it becomes a live instance (each source
			// entity points at its clone inside the prefab).
			for (const auto& [sourceUUID, prefabUUID] : sourceToPrefab)
			{
				Entity linked = m_EditorScene->TryGetEntityWithUUID(sourceUUID);
				if (!linked)
					continue;

				auto& prefabComponent = linked.AddOrReplaceComponent<PrefabComponent>();
				prefabComponent.PrefabID = handle;
				prefabComponent.EntityID = prefabUUID;
				prefabComponent.Tracked = sourceUUID == entity.GetUUID(); // the root keeps the instance's records
			}
			EditorStack::Get().MarkSceneEdited("Create Prefab");
			LUX_CONSOLE_LOG_INFO("Created prefab '{}'", relativePath.generic_string());
		}
		else
		{
			LUX_CONSOLE_LOG_ERROR("Failed to register prefab '{}'", relativePath.generic_string());
		}
	}

	void EditorLayer::ToggleEntityBookmark()
	{
		const auto& selections = SelectionManager::GetSelections(SelectionContext::Scene);
		for (UUID id : selections)
		{
			auto it = std::find(m_EntityBookmarks.begin(), m_EntityBookmarks.end(), id);
			if (it != m_EntityBookmarks.end())
				m_EntityBookmarks.erase(it);
			else
				m_EntityBookmarks.push_back(id);
		}
	}

	void EditorLayer::JumpToEntityBookmark(UUID entityID)
	{
		if (!m_EditorScene)
			return;

		Entity entity = m_EditorScene->TryGetEntityWithUUID(entityID);
		if (!entity)
			return;

		SelectionManager::DeselectAll(SelectionContext::Scene);
		SelectionManager::Select(SelectionContext::Scene, entityID);

		if (m_EditorViewport)
			m_EditorViewport->GetCamera().Focus(m_EditorScene->GetWorldSpaceTransform(entity).Translation);
	}

	void EditorLayer::UI_DrawMenubar()
	{
		const ImVec2 menuBarMin = ImGui::GetCursorPos();
		const ImRect menuBarRect = { menuBarMin, { ImGui::GetContentRegionAvail().x + ImGui::GetCursorScreenPos().x, menuBarMin.y + ImGui::GetFrameHeightWithSpacing() } };

		ImGui::BeginGroup();

		ImGuiEx::ScopedColourStack menuColors(
			ImGuiCol_Header, ImGui::ColorConvertU32ToFloat4(Colors::Theme::backgroundHover),
			ImGuiCol_HeaderHovered, ImGui::ColorConvertU32ToFloat4(Colors::Theme::backgroundHover),
			ImGuiCol_HeaderActive, ImGui::ColorConvertU32ToFloat4(Colors::Theme::backgroundHover),
			ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(Colors::Theme::text));

		if (ImGuiEx::BeginMenuBar(menuBarRect))
		{
			if (ImGui::BeginMenu("File"))
			{
				if (ImGui::MenuItem("New Project..."))
					NewProject();
				if (ImGui::MenuItem("Open Project...", EditorShortcuts::Label(EditorShortcuts::Action::OpenProject).c_str()))
					OpenProject();
				if (ImGui::MenuItem("Save Project", nullptr, false, Project::GetActive() != nullptr))
					SaveProject();
				if (ImGui::MenuItem("Close Project", nullptr, false, Project::GetActive() != nullptr))
					CloseProject();
				if (ImGui::MenuItem("Export Runtime...", nullptr, false, Project::GetActive() != nullptr))
					ExportRuntime();

				if (ImGui::BeginMenu("Recent Projects"))
				{
					const std::vector<RecentProject> recentProjects = GetRecentProjects();
					if (recentProjects.empty())
					{
						ImGui::MenuItem("No recent projects", nullptr, false, false);
					}
					else
					{
						for (const auto& recentProject : recentProjects)
						{
							const std::filesystem::path projectPath = NormalizeProjectPath(recentProject.FilePath);
							const std::string fullPath = projectPath.generic_string();
							const std::string displayName = recentProject.Name.empty() ? (projectPath.stem().string().empty() ? fullPath : projectPath.stem().string()) : recentProject.Name;
							std::error_code ec;
							const bool exists = !projectPath.empty() && std::filesystem::exists(projectPath, ec) && !ec;

							ImGui::PushID(fullPath.c_str());
							if (ImGui::MenuItem(displayName.c_str(), nullptr, false, exists))
								OpenProject(projectPath);

							if (ImGui::IsItemHovered())
							{
								ImGui::BeginTooltip();
								ImGui::TextUnformatted(fullPath.c_str());
								if (!exists)
									ImGui::TextDisabled("Project file not found");
								ImGui::EndTooltip();
							}
							ImGui::PopID();
						}
					}

					ImGui::EndMenu();
				}

				ImGui::Separator();
				if (ImGui::MenuItem("Save Scene", EditorShortcuts::Label(EditorShortcuts::Action::SaveScene).c_str(), false, Project::GetActive() != nullptr))
					SaveScene();
				if (ImGui::MenuItem("Save Scene As...", EditorShortcuts::Label(EditorShortcuts::Action::SaveSceneAs).c_str(), false, Project::GetActive() != nullptr))
					SaveSceneAs();

				ImGui::Separator();
				if (ImGui::MenuItem("Exit"))
					Application::Get().QueueEvent([]()
					{
						Application::Get().DispatchEvent<WindowCloseEvent, true>();
					});

				ImGui::EndMenu();
			}

			if (ImGui::BeginMenu("Edit"))
			{
				const std::vector<UndoCommand>& undoStack = ActiveUndoStack();   // edit or play, per mode
				const std::vector<UndoCommand>& redoStack = ActiveRedoStack();
				const std::string undoLabel = undoStack.empty() ? "Undo" : "Undo " + undoStack.back().Label;
				const std::string redoLabel = redoStack.empty() ? "Redo" : "Redo " + redoStack.back().Label;
				if (ImGui::MenuItem(undoLabel.c_str(), EditorShortcuts::Label(EditorShortcuts::Action::Undo).c_str(), false, !undoStack.empty()))
					UndoSceneEdit();
				if (ImGui::MenuItem(redoLabel.c_str(), EditorShortcuts::Label(EditorShortcuts::Action::Redo).c_str(), false, !redoStack.empty()))
					RedoSceneEdit();
				ImGui::Separator();

				if (ImGui::MenuItem("Reload C# Assembly", EditorShortcuts::Label(EditorShortcuts::Action::ReloadScripts).c_str()))
					ReloadScriptsWithFeedback();
				if (ImGui::MenuItem("Reload All Shaders", EditorShortcuts::Label(EditorShortcuts::Action::ReloadShaders).c_str()))
					Renderer::ReloadShaders(true);
				ImGui::Separator();
				if (ImGui::MenuItem("Create Prefab from Selection", nullptr, false,
					SelectionManager::GetSelectionCount(SelectionContext::Scene) > 0))
					CreatePrefabFromSelection();
				ImGui::EndMenu();
			}

			if (ImGui::BeginMenu("View"))
			{
				if (ImGui::MenuItem("Reset Layout"))
					m_Workspaces->RequestReset();
				if (ImGui::BeginMenu("Workspaces"))
				{
					m_Workspaces->DrawMenu();
					ImGui::EndMenu();
				}

				if (ImGui::BeginMenu("Camera Bookmarks"))
				{
					for (int slot = 1; slot <= 9; slot++)
					{
						const CameraBookmark& bookmark = m_CameraBookmarks[slot];
						char jumpLabel[32];
						std::snprintf(jumpLabel, sizeof(jumpLabel), "Jump to %d", slot);
						if (ImGui::MenuItem(jumpLabel, std::to_string(slot).c_str(), false, bookmark.Set))
							JumpToCameraBookmark(slot);

						char setLabel[40];
						std::snprintf(setLabel, sizeof(setLabel), "Set %d from current view", slot);
						char setShortcut[16];
						std::snprintf(setShortcut, sizeof(setShortcut), "Ctrl+Shift+%d", slot);
						if (ImGui::MenuItem(setLabel, setShortcut))
							SetCameraBookmark(slot);

						if (slot != 9)
							ImGui::Separator();
					}
					ImGui::EndMenu();
				}

				if (ImGui::BeginMenu("Entity Bookmarks"))
				{
					const bool hasSelection = SelectionManager::GetSelectionCount(SelectionContext::Scene) > 0;
					if (ImGui::MenuItem("Bookmark Selected", EditorShortcuts::Label(EditorShortcuts::Action::BookmarkEntity).c_str(), false, hasSelection))
						ToggleEntityBookmark();
					ImGui::Separator();

					bool anyShown = false;
					if (m_EditorScene)
					{
						for (UUID id : m_EntityBookmarks)
						{
							Entity entity = m_EditorScene->TryGetEntityWithUUID(id);
							if (!entity)
								continue;   // stale UUID (e.g. deleted) — skip
							anyShown = true;
							ImGui::PushID(reinterpret_cast<void*>(static_cast<uintptr_t>(id)));
							if (ImGui::MenuItem(entity.GetName().c_str()))
								JumpToEntityBookmark(id);
							ImGui::PopID();
						}
					}
					if (!anyShown)
						ImGui::MenuItem("No bookmarks", nullptr, false, false);
					else if (ImGui::MenuItem("Clear All"))
						m_EntityBookmarks.clear();

					ImGui::EndMenu();
				}

				ImGui::Separator();

				if (ImGui::BeginMenu("Panels"))
				{
					m_Workspaces->DrawPanelsMenu();
					ImGui::EndMenu();
				}
				ImGui::EndMenu();
			}

			if (ImGui::BeginMenu("Tools"))
			{
				if (ImGui::MenuItem("Command Palette", EditorShortcuts::Label(EditorShortcuts::Action::CommandPalette).c_str()) && m_CommandPalette)
				{
					RegisterCommands(); // shortcuts may have been rebound
					m_CommandPalette->Open();
				}
				ImGui::Separator();
#if LUX_ENABLE_PROFILING
				// The Tracy profiler, connected to this editor; offers to install it when it is missing.
				if (ImGui::MenuItem("Open Tracy"))
					OpenTracy();
#endif
				ImGui::MenuItem("ImGui Metrics", nullptr, &m_ShowImGuiMetrics);
				ImGui::MenuItem("ImGui Style Editor", nullptr, &m_ShowImGuiStyleEditor);
				ImGui::EndMenu();
			}

			if (ImGui::BeginMenu("Help"))
			{
				if (ImGui::MenuItem("Manual", EditorShortcuts::Label(EditorShortcuts::Action::Manual).c_str()))
					OpenHelpTopic(HelpPanel::HomeTopic);
				if (ImGui::MenuItem("Getting Started"))
					OpenHelpTopic("getting-started/first-game");
				ImGui::Separator();
				if (ImGui::MenuItem("Splash Screen") && m_SplashScreen)
					m_SplashScreen->Open();
				if (ImGui::MenuItem("Open User Data Folder"))
					FileSystem::OpenDirectoryInExplorer(FileSystem::GetPersistentStoragePath());
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Settings, window layout, preferences and logs:\n%s", FileSystem::GetPersistentStoragePath().string().c_str());
				ImGui::Separator();
				if (ImGui::MenuItem("About"))
					m_ShowAboutPopup = true;
				ImGui::EndMenu();
			}

			ImGuiEx::EndMenuBar();
		}

		ImGui::EndGroup();

	}

	void EditorLayer::UI_DrawTitlebar()
	{
		ImGuiWindow* window = ImGui::GetCurrentWindow();
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		const ImVec2 windowPos = window->Pos;
		const ImVec2 windowMax = ImVec2(window->Pos.x + window->Size.x, window->Pos.y + m_TitlebarHeight);

		ImU32 stateAccentColor = Colors::Theme::borderSubtle;
		if (m_SceneState == SceneState::Play)
			stateAccentColor = Colors::Theme::signal;
		else if (m_SceneState == SceneState::Simulate)
			stateAccentColor = Colors::Theme::accent;

		const ImVec4 targetColor = ImGui::ColorConvertU32ToFloat4(stateAccentColor);
		const float dt = ImGui::GetIO().DeltaTime;
		m_AnimatedTitlebarColor = ImLerp(m_AnimatedTitlebarColor, targetColor, std::clamp(dt * 8.0f, 0.0f, 1.0f));
		drawList->AddRectFilled(windowPos, windowMax, Colors::Theme::titlebar);
		// The line that ends the title bar, so the menus do not run straight into the panel tabs.
		ImGui::GetWindowDrawList()->AddLine(ImVec2(window->Pos.x, windowMax.y - 1.0f), ImVec2(windowMax.x, windowMax.y - 1.0f), Colors::Theme::borderSubtle);

		// The line under the title bar carries the scene state: teal in Play, amber in Simulate.
		drawList->AddRectFilled(ImVec2(windowPos.x, windowMax.y - (m_SceneState == SceneState::Edit ? 1.0f : 2.0f)), windowMax, ImGui::ColorConvertFloat4ToU32(m_AnimatedTitlebarColor));

		// --- LUX wordmark: the Lux mark + the Display wordmark. ---
		const float kNoWrap = std::numeric_limits<float>::max();
		const float scale = ImGui::GetStyle()._MainScale;
		const float markX = windowPos.x + ImFloor(12.0f * scale);
		const float markSize = 3.0f * ImFloor(5.0f * scale); // whole pixels for every cell of the 3x3 mark
		const float markCY = windowPos.y + m_TitlebarHeight * 0.5f;
		ImGuiEx::Draw::LuxMark(drawList, ImVec2(markX, markCY - markSize * 0.5f), markSize, Colors::Theme::textBrighter, Colors::Brand::lux);
		ImFont* displayFont = ImGuiEx::Fonts::Get("Display");
		const float wordmarkSize = 16.0f * scale;
		const char* wordmarkText = "LUX";
		const float wordmarkX = markX + markSize + 6.0f * scale;
		const ImVec2 wordmarkSizeVec = displayFont->CalcTextSizeA(wordmarkSize, kNoWrap, 0.0f, wordmarkText);
		drawList->AddText(displayFont, wordmarkSize, ImVec2(wordmarkX, markCY - wordmarkSizeVec.y * 0.5f), Colors::Theme::textBrighter, wordmarkText);

		GLFWwindow* nativeWindow = Application::Get().GetWindow().GetNativeWindow();
		const bool isMaximized = nativeWindow && glfwGetWindowAttrib(nativeWindow, GLFW_MAXIMIZED);

		// Cursor and native hit-test rectangles are window-local. The wordmark's
		// draw-list position is desktop-relative when platform viewports are enabled.
		const float menuBarX = wordmarkX - windowPos.x + wordmarkSizeVec.x + 8.0f * scale;
		const float iconWidth = 14.0f * scale;
		const float iconHeight = 14.0f * scale;
		const float buttonWidth = 46.0f * scale;
		const float buttonHeight = m_TitlebarHeight;
		const float buttonY = 0.0f;
		const float closeButtonX = window->Size.x - buttonWidth;
		const float maximizeButtonX = closeButtonX - buttonWidth;
		const float minimizeButtonX = maximizeButtonX - buttonWidth;
		const float titlebarGap = 12.0f * scale;
		const float sideButton = EditorChrome::ToolButtonSize * scale;
		const float sideButtonsX = minimizeButtonX - titlebarGap - sideButton * 3.0f;

		const float dragZoneMinX = 70.0f * scale;
		const float dragZoneMaxX = std::max(dragZoneMinX, sideButtonsX - titlebarGap);

		// Vertically centre the menu bar in the (tall) titlebar so it lines up with the logo,
		// breadcrumb, and window controls instead of hugging the top.
		const float menuBarY = std::max(0.0f, (m_TitlebarHeight - ImGui::GetFrameHeight()) * 0.5f);

		float menuBarRight = menuBarX;
#ifdef LUX_PLATFORM_LINUX
		// On Linux/Wayland, the compositor handles window dragging via
		// glfwSetTitlebarHitTestCallback — no InvisibleButton needed.
		// Draw the menu bar first, then set the drag zone to start AFTER it
		// so menu clicks aren't intercepted as window drags.
		ImGui::SetCursorPos(ImVec2(menuBarX, menuBarY));
		UI_DrawMenubar();
		menuBarRight = ImGui::GetItemRectMax().x - windowPos.x;
		m_TitleBarDragRectMin = ImVec2(menuBarRight, 0.0f);
		m_TitleBarDragRectMax = ImVec2(dragZoneMaxX, m_TitlebarHeight);
#else
		m_TitleBarDragRectMin = ImVec2(dragZoneMinX, 0.0f);
		m_TitleBarDragRectMax = ImVec2(dragZoneMaxX, m_TitlebarHeight);

		// A window narrower than the logo plus the window controls (the first frames of a hidden
		// or zero-size window) leaves no drag zone, and InvisibleButton asserts on a zero size.
		if (const float dragZoneWidth = dragZoneMaxX - dragZoneMinX; dragZoneWidth >= 1.0f)
		{
			ImGui::SetNextItemAllowOverlap();
			ImGui::SetCursorPos(ImVec2(dragZoneMinX, 0.0f));
			ImGui::InvisibleButton("##titleBarDragZone", ImVec2(dragZoneWidth, m_TitlebarHeight));
		}

		ImGui::SuspendLayout();
		{
			ImGui::SetCursorPos(ImVec2(menuBarX, menuBarY));
			UI_DrawMenubar();
			menuBarRight = ImGui::GetItemRectMax().x - windowPos.x;
		}
		ImGui::ResumeLayout();

		// Start the native drag zone after the menu bar, as on Linux: the OS hit-test turns
		// everything inside it into HTCAPTION, which would swallow clicks on the menus.
		m_TitleBarDragRectMin.x = std::max(m_TitleBarDragRectMin.x, menuBarRight);
#endif


		const ImU32 buttonColN = ImGuiEx::ColourWithMultipliedValue(Colors::Theme::text, 0.9f);
		const ImU32 buttonColH = ImGuiEx::ColourWithMultipliedValue(Colors::Theme::text, 1.2f);
		const ImU32 buttonColP = Colors::Theme::textDarker;

		auto drawWindowControlButton = [&](const char* id, const Ref<Texture2D>& icon, float localX, auto&& onClick)
			{
				ImGui::SetCursorPos(ImVec2(localX, buttonY));
				ImGui::InvisibleButton(id, ImVec2(buttonWidth, buttonHeight));
				if (icon)
				{
					const ImVec2 buttonMin = ImGui::GetItemRectMin();
					const ImVec2 iconMin(
						buttonMin.x + (buttonWidth - iconWidth) * 0.5f,
						buttonMin.y + (buttonHeight - iconHeight) * 0.5f);
					const ImVec2 iconMax(iconMin.x + iconWidth, iconMin.y + iconHeight);
					ImGuiEx::DrawButtonImage(icon, buttonColN, buttonColH, buttonColP, iconMin, iconMax, ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f));
				}

				if (ImGui::IsItemClicked(ImGuiMouseButton_Left))
					onClick();
			};

		ImGui::SetCursorPos(ImVec2(minimizeButtonX, buttonY));
		ImGui::InvisibleButton("##minimizeWindow", ImVec2(buttonWidth, buttonHeight));
		if (EditorResources::MinimizeIcon)
		{
			const float iconHeight = (float)EditorResources::MinimizeIcon->GetHeight() * scale;
			const ImVec2 buttonMin = ImGui::GetItemRectMin();
			const float padY = (14.0f * scale - iconHeight) * 0.5f;
			const ImVec2 iconMin(
				buttonMin.x + (buttonWidth - iconWidth) * 0.5f,
				buttonMin.y + (buttonHeight - 14.0f * scale) * 0.5f);
			const ImVec2 iconMax(iconMin.x + iconWidth, iconMin.y + 14.0f * scale);
			ImGuiEx::DrawButtonImage(EditorResources::MinimizeIcon, buttonColN, buttonColH, buttonColP,
				ImGuiEx::RectExpanded(ImRect(iconMin, iconMax), 0.0f, -padY));
		}
		if (ImGui::IsItemClicked(ImGuiMouseButton_Left))
		{
			if (nativeWindow)
				Application::Get().QueueEvent([nativeWindow]() { glfwIconifyWindow(nativeWindow); });
		}

		drawWindowControlButton("##maximizeRestoreWindow", isMaximized ? EditorResources::RestoreIcon : EditorResources::MaximizeIcon, maximizeButtonX, [nativeWindow, isMaximized]()
			{
				if (!nativeWindow)
					return;
				Application::Get().QueueEvent([nativeWindow, isMaximized]()
					{
						if (isMaximized)
							glfwRestoreWindow(nativeWindow);
						else
							Application::Get().GetWindow().Maximize();
					});
			});

		drawWindowControlButton("##closeWindow", EditorResources::CloseIcon, closeButtonX, []()
			{
				Application::Get().QueueEvent([]()
				{
					Application::Get().DispatchEvent<WindowCloseEvent, true>();
				});
			});

		// Reserve scene controls before clipping project/scene identification.
		m_TitleBarTransportRectMin = m_TitleBarTransportRectMax = {};
		if (Project::GetActive())
		{
			if (m_Workspaces && sideButtonsX >= menuBarRight)
			{
				const std::tuple<ImGuiDir, const char*, const char*> sides[] = {
					{ImGuiDir_Left, "##side_left", "Show or hide the left panels"},
					{ImGuiDir_Down, "##side_bottom", "Show or hide the bottom panels"},
					{ImGuiDir_Right, "##side_right", "Show or hide the right panels"}};
				float x = sideButtonsX;
				for (const auto& [side, id, tooltip] : sides)
				{
					ImGui::SetCursorPos({x, ImFloor((m_TitlebarHeight - sideButton) * 0.5f)});
					if (EditorChrome::SideButton(id, side, m_Workspaces->IsSideShown(side), tooltip))
						m_Workspaces->ToggleSide(side);
					x += sideButton;
				}
			}
			// The Scene View and the Game View carry these controls; with neither in front they move here.
			if (!m_EditorViewport->IsVisible() && !(m_GameViewPanel && m_GameViewPanel->IsShown()))
				UI_TitlebarTransport(menuBarRight + 8.0f * scale, dragZoneMaxX);
		}

		// --- Project · Scene, centred on the window as long as the menus and buttons leave the room. ---
		{
			const float titleSize = 14.0f * scale;
			const std::string projectName = GetProjectDisplayName();
			const std::string sceneName = GetSceneDisplayName(m_EditorScenePath);
			// Identification stays available even when the control group leaves no label space.
			if (ImGui::IsWindowHovered() &&
				ImGui::IsMouseHoveringRect({markX, windowPos.y},
										   {windowPos.x + menuBarX, windowPos.y + m_TitlebarHeight}))
			{
				ImGui::SetNextWindowSize({ImGui::GetFontSize() * 30.0f, 0.0f});
				if (ImGui::BeginTooltip())
				{
					ImGui::TextWrapped("%s\n%s", projectName.c_str(), sceneName.c_str());
					ImGui::EndTooltip();
				}
			}

			const float left = windowPos.x + menuBarRight + 12.0f * scale;
			const float right =
				windowPos.x + (m_TitleBarTransportRectMax.x > m_TitleBarTransportRectMin.x
								   ? std::min(dragZoneMaxX, m_TitleBarTransportRectMin.x - 8.0f * scale)
								   : dragZoneMaxX);
			if (right > left)
			{
				ImFont* font = ImGui::GetFont();
				const auto width = [&](const std::string& text)
				{ return font->CalcTextSizeA(titleSize, kNoWrap, 0.0f, text.c_str()).x; };
				const std::string project = projectName + "  \xc2\xb7  ";
				const float projectWidth = width(project);
				const float total = projectWidth + width(sceneName);
				const float x = ImFloor(std::max(left, std::min(windowPos.x + (window->Size.x - total) * 0.5f, right - total)));
				const float textY = ImFloor(markCY - titleSize * 0.5f);
				drawList->PushClipRect(ImVec2(left, windowPos.y), ImVec2(right, windowPos.y + m_TitlebarHeight), true);
				drawList->AddText(font, titleSize, ImVec2(x, textY), Colors::Theme::textDarker, project.c_str());
				drawList->AddText(font, titleSize, ImVec2(x + projectWidth, textY), Colors::Theme::textBrighter, sceneName.c_str());
				drawList->PopClipRect();
			}
		}
	}

	namespace
	{
		enum class ToolGlyph { Play, Simulate, Stop, Pause, Step };

		void DrawToolGlyph(ImDrawList* dl, const ImVec2& mn, const ImVec2& mx, ToolGlyph glyph, ImU32 col)
		{
			const ImVec2 c((mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f);
			const float s = mx.x - mn.x;
			switch (glyph)
			{
			case ToolGlyph::Play:
			{
				const float hw = s * 0.22f, hh = s * 0.27f;
				dl->AddTriangleFilled(ImVec2(c.x - hw, c.y - hh), ImVec2(c.x - hw, c.y + hh), ImVec2(c.x + hw * 1.6f, c.y), col);
				break;
			}
			case ToolGlyph::Simulate:
			{
				const float hw = s * 0.15f, hh = s * 0.25f;
				dl->AddTriangleFilled(ImVec2(c.x - hw * 2.2f, c.y - hh), ImVec2(c.x - hw * 2.2f, c.y + hh), ImVec2(c.x - hw * 0.2f, c.y), col);
				dl->AddTriangleFilled(ImVec2(c.x - hw * 0.2f, c.y - hh), ImVec2(c.x - hw * 0.2f, c.y + hh), ImVec2(c.x + hw * 1.8f, c.y), col);
				break;
			}
			case ToolGlyph::Stop:
			{
				const float r = s * 0.23f;
				dl->AddRectFilled(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), col, 1.0f);
				break;
			}
			case ToolGlyph::Pause:
			{
				const float hh = s * 0.25f, w = s * 0.12f, gap = s * 0.07f;
				dl->AddRectFilled(ImVec2(c.x - gap - w, c.y - hh), ImVec2(c.x - gap, c.y + hh), col, 1.0f);
				dl->AddRectFilled(ImVec2(c.x + gap, c.y - hh), ImVec2(c.x + gap + w, c.y + hh), col, 1.0f);
				break;
			}
			case ToolGlyph::Step:
			{
				const float hh = s * 0.25f, hw = s * 0.18f;
				dl->AddTriangleFilled(ImVec2(c.x - hw, c.y - hh), ImVec2(c.x - hw, c.y + hh), ImVec2(c.x + hw * 0.8f, c.y), col);
				dl->AddRectFilled(ImVec2(c.x + hw * 0.8f, c.y - hh), ImVec2(c.x + hw * 1.4f, c.y + hh), col);
				break;
			}
			}
		}
	}

	// Against the right of the free space, so the title keeps the middle. The local hit rectangle also
	// excludes this group from native titlebar dragging.
	void EditorLayer::UI_TitlebarTransport(float minimumX, float maximumX)
	{
		const float scale = ImGui::GetStyle()._MainScale;
		const ImVec2 buttonSize(22.0f * scale, 22.0f * scale);
		const float transportSpacing = 2.0f * scale;
		const float hitPadding = 4.0f * scale;
		const float availableWidth = maximumX - minimumX - hitPadding * 2.0f;
		const float buttons = m_SceneState == SceneState::Edit ? 3.0f : 5.0f; // Pause and Step only while running
		const float totalWidth = buttonSize.x * buttons + transportSpacing * (buttons - 1.0f);
		if (availableWidth < totalWidth)
			return;

		const float startX = maximumX - hitPadding - totalWidth;
		const float startY = (m_TitlebarHeight - buttonSize.y) * 0.5f;
		m_TitleBarTransportRectMin = ImVec2(startX - hitPadding, 0.0f);
		m_TitleBarTransportRectMax = ImVec2(startX + totalWidth + hitPadding, m_TitlebarHeight);

		ImGui::SetCursorPos(ImVec2(startX, startY));
		UI_TransportButtons(buttonSize.x, transportSpacing);
	}

	void EditorLayer::UI_TransportButtons(float size, float transportSpacing)
	{
		const float scale = ImGui::GetStyle()._MainScale;
		const ImVec2 buttonSize(size, size);
		auto controlButton = [&](const char* id, const char* tooltip, ToolGlyph glyph, ImU32 normalCol, ImU32 hoverCol, bool active, const std::function<void()>& onClick, bool primary = false)
			{
				ImGui::SetNextItemAllowOverlap();
				ImGui::InvisibleButton(id, buttonSize);
				const bool hovered = ImGui::IsItemHovered();
				ImDrawList* dl = ImGui::GetWindowDrawList();
				const ImVec2 mn = ImGui::GetItemRectMin();
				const ImVec2 mx = ImGui::GetItemRectMax();
				if (primary)
					dl->AddRectFilled(mn, mx, hovered ? Colors::Theme::highlight : Colors::Theme::accent, 4.0f * scale);
				else if (hovered)
					dl->AddRectFilled(mn, mx, IM_COL32(255, 255, 255, 16), 4.0f * scale);
				DrawToolGlyph(dl, mn, mx, glyph, hovered ? hoverCol : normalCol);
				if (active)
					dl->AddRect(mn, mx, Colors::Theme::signal, 4.0f * scale, 0, 1.5f * scale);
				const bool clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
				ImGui::SetItemTooltip("%s", tooltip); // replaces the last item, so the click is read first
				if (clicked)
					onClick();
			};

		const bool playing = m_SceneState == SceneState::Play;
		const bool simulating = m_SceneState == SceneState::Simulate;
		const bool editing = m_SceneState == SceneState::Edit;

		ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(transportSpacing, 0.0f));
		controlButton("##tb_play", "Play", ToolGlyph::Play,
			playing ? Colors::Theme::titlebar : Colors::Theme::text,
			playing ? Colors::Theme::titlebar : Colors::Theme::textBrighter,
			false, [this]() { if (m_SceneState != SceneState::Play) OnScenePlay(); }, playing);
		ImGui::SameLine();
		controlButton("##tb_simulate", "Simulate physics", ToolGlyph::Simulate,
			simulating ? Colors::Theme::accent : Colors::Theme::textDarker,
			simulating ? Colors::Theme::accent : Colors::Theme::textBrighter,
			simulating, [this]() { if (m_SceneState != SceneState::Simulate) OnSceneSimulate(); });
		ImGui::SameLine();
		controlButton("##tb_stop", "Stop", ToolGlyph::Stop,
			editing ? Colors::Theme::textDarker : Colors::Theme::text,
			editing ? Colors::Theme::textDarker : Colors::Theme::textBrighter,
			false, [this]() { if (m_SceneState != SceneState::Edit) OnSceneStop(); });
		if (!editing)
		{
			const bool paused = m_ActiveScene->IsPaused();
			const auto withShortcut = [](std::string text, EditorShortcuts::Action action)
			{
				const std::string keys = EditorShortcuts::Label(action);
				return keys.empty() ? text : text + " (" + keys + ")";
			};
			ImGui::SameLine();
			controlButton("##tb_pause", withShortcut(paused ? "Resume" : "Pause", EditorShortcuts::Action::PauseGame).c_str(), ToolGlyph::Pause,
				paused ? Colors::Theme::signal : Colors::Theme::text,
				paused ? Colors::Theme::signal : Colors::Theme::textBrighter,
				paused, [this]() { OnScenePause(); });
			ImGui::SameLine();
			controlButton("##tb_step", withShortcut("Step one frame", EditorShortcuts::Action::StepFrame).c_str(), ToolGlyph::Step,
				paused ? Colors::Theme::text : Colors::Theme::textDarker,
				paused ? Colors::Theme::textBrighter : Colors::Theme::textDarker,
				false, [this]() { OnSceneStepFrame(); });
		}
		ImGui::PopStyleVar();
	}

	// Legend for the acoustic material view: the tags present in the scene, with their tint.
	void EditorLayer::UI_AcousticMaterialLegend()
	{
		if (!m_SceneRenderer || !m_SceneRenderer->GetOptions().ShowDebugCategories || !m_EditorViewport || !m_EditorViewport->IsVisible() || !m_ActiveScene)
			return;

		std::array<bool, AcousticMaterialCount> present{};
		for (auto handle : m_ActiveScene->GetAllEntitiesWith<MeshColliderComponent>())
		{
			Entity entity = { handle, m_ActiveScene.Raw() };
			if (entity.GetComponent<MeshColliderComponent>().AcousticMotion != AcousticGeometryMode::Disabled)
				present[static_cast<size_t>(m_ActiveScene->ResolveAcousticMaterial(entity))] = true;
		}
		for (auto handle : m_ActiveScene->GetAllEntitiesWith<AudioPortalComponent>())
		{
			const auto& portal = Entity{ handle, m_ActiveScene.Raw() }.GetComponent<AudioPortalComponent>();
			if (portal.Enabled && IsValidAcousticMaterial(portal.Material))
				present[static_cast<size_t>(portal.Material)] = true;
		}

		const glm::vec2* viewportBounds = m_EditorViewport->GetBounds();
		const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking |
			ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize |
			ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs;
		const float availableWidth = viewportBounds[1].x - viewportBounds[0].x;
		const float width = std::min(m_EditorViewport->GetOverlayFontSize() * k_ViewportReadoutWidthInFonts,
									 m_ShowViewportPerformanceHUD
										 ? (availableWidth - ImGui::GetStyle().ItemSpacing.x * 3.0f) * 0.5f
										 : availableWidth - ImGui::GetStyle().ItemSpacing.x * 2.0f);
		if (width < 1.0f)
			return;
		if (!m_EditorViewport->PrepareOverlay({0.0f, 1.0f}, {m_ToolShelfWidth, 0.0f}, width))
			return;
		ImGui::SetNextWindowSize({width, 0.0f});
		ImGui::SetNextWindowBgAlpha(0.48f);
		const float scale = ImGui::GetStyle()._MainScale;
		ImGuiEx::ScopedStyle padding(ImGuiStyleVar_WindowPadding, ImVec2(6.0f * scale, 4.0f * scale));
		m_EditorViewport->BeginOverlay("##acoustic_material_legend", flags);
		ImGuiLayer::RequestGlassBackdrop();
		ImGui::TextWrapped("Acoustic materials");
		bool any = false;
		for (size_t i = 0; i < AcousticMaterialCount; ++i)
		{
			if (!present[i])
				continue;
			any = true;
			ImGuiEx::ScopedID id(static_cast<int>(i));
			const glm::vec3& color = DebugCategoryPalette[i];
			ImGui::ColorButton("##swatch", ImVec4(color.r, color.g, color.b, 1.0f),
							   ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop,
							   ImVec2(12.0f * scale, 12.0f * scale));
			ImGui::SameLine();
			ImGui::TextWrapped("%s", AcousticMaterialName(static_cast<AcousticMaterial>(i)));
		}
		if (!any)
			ImGui::TextWrapped("No acoustic geometry in this scene");
		ImGui::End();
	}

	float EditorLayer::GetGPUFrameTime() const
	{
		float time = m_SceneRenderer ? m_SceneRenderer->GetStatistics().TotalGPUTime : 0.0f;
		if (ImGuiLayer* imguiLayer = Application::Get().GetImGuiLayer())
		{
			if (ImGuiRenderer* imguiRenderer = imguiLayer->GetImGuiRenderer())
				time += imguiRenderer->GetGPUTime();
		}
		return time;
	}

	std::string EditorLayer::GetPerformanceReadout() const
	{
		if (!m_SceneRenderer)
			return {};
		const auto& stats = m_SceneRenderer->GetStatistics();
		const auto& memory = stats.MemoryStats;
		const float fps = ImGui::GetIO().Framerate;
		const auto& appTimers = Application::Get().GetPerformanceTimers();

		std::string memoryText = Utils::BytesToString(memory.UsedBytes);
		if (memory.BudgetBytes > 0)
			memoryText += " / " + Utils::BytesToString(memory.BudgetBytes);
		return std::format("{:.0f} fps  {:.2f} ms\nGPU {:.2f} ms\nMain thread {:.2f} ms\nRender thread {:.2f} ms, with its wait for the GPU\nDraws {}  Visible {} ({} GPU)\nVRAM {}\n{:.0f}%  {}x{}",
						   fps, fps > 0.0f ? 1000.0f / fps : 0.0f, GetGPUFrameTime(), appTimers.MainThreadWorkTime,
						   appTimers.RenderThreadWorkTime, stats.DrawCalls,
						   stats.VisibleInstances, stats.GPUVisibleInstances, memoryText,
						   m_SceneRenderer->GetRenderResolutionScale() * 100.0f, m_SceneRenderer->GetOutputViewportWidth(),
						   m_SceneRenderer->GetOutputViewportHeight());
	}

	void EditorLayer::UI_StatusBar(float height)
	{
		EditorChrome::Status status;
		if (m_SceneState == SceneState::Play)
			status.Mode = "Playing";
		else if (m_SceneState == SceneState::Simulate)
			status.Mode = "Simulating";
		if (m_SceneHierarchyPanel)
		{
			const std::vector<Entity> selected = m_SceneHierarchyPanel->GetSelectedEntities();
			if (selected.size() == 1)
				status.Selection = selected.front().Name();
			else if (selected.size() > 1)
				status.Selection = std::format("{} entities selected", selected.size());
		}
		if (m_ConsolePanel)
		{
			const auto problems = m_ConsolePanel->GetProblemCounts();
			status.Errors = problems.Errors;
			status.Warnings = problems.Warnings;
		}
		status.FramesPerSecond = ImGui::GetIO().Framerate;
		// The frame rate is already an average; smooth the GPU time beside it so it can be read.
		if (const float gpuTime = GetGPUFrameTime(); std::isfinite(gpuTime))
			m_StatusGPUTime = ImLerp(m_StatusGPUTime, gpuTime, 0.05f);
		status.GPUTime = m_StatusGPUTime;
		if (m_SceneRenderer)
		{
			const auto& memory = m_SceneRenderer->GetStatistics().MemoryStats;
			status.VideoMemoryUsed = memory.UsedBytes;
			status.VideoMemoryBudget = memory.BudgetBytes;
		}
		const ProcessUsage usage = GetProcessUsage();
		status.Memory = usage.Memory;
		status.CPU = usage.CPU;
		status.Details = GetPerformanceReadout() + "\nClick to show this over the Scene View.";

		const ImGuiWindow* window = ImGui::GetCurrentWindow();
		switch (EditorChrome::StatusBar({window->Pos.x, window->Pos.y + window->Size.y - height}, {window->Size.x, height}, status))
		{
		case EditorChrome::StatusAction::OpenLog:
			m_PanelManager->SetOpen(Hash::GenerateFNVHash(CONSOLE_PANEL_ID), true);
			m_ConsolePanel->Focus();
			break;
		case EditorChrome::StatusAction::TogglePerformance:
			m_ShowViewportPerformanceHUD = !m_ShowViewportPerformanceHUD;
			SaveEditorPreferences();
			break;
		case EditorChrome::StatusAction::None:
			break;
		}
	}

	void EditorLayer::UI_ViewportPerformanceHUD()
	{
		if (!m_ShowViewportPerformanceHUD || !m_EditorViewport || !m_SceneRenderer || !m_EditorViewport->IsVisible())
			return;

		const glm::vec2& viewportSize = m_EditorViewport->GetSize();
		const glm::vec2* viewportBounds = m_EditorViewport->GetBounds();
		if (viewportSize.x <= 0.0f || viewportSize.y <= 0.0f)
			return;

		const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking |
			ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize |
			ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs;

		const float availableWidth = viewportBounds[1].x - viewportBounds[0].x;
		const float scale = ImGui::GetStyle()._MainScale;
		const std::string readout = GetPerformanceReadout();
		// Measured here, drawn at the Scene View's own DPI.
		const float overlayScale = m_EditorViewport->GetOverlayFontSize() / ImGui::GetFontSize();
		ImGuiEx::Fonts::PushFont("Mono");
		const float textWidth = ImGui::CalcTextSize(readout.c_str()).x * overlayScale;
		ImGuiEx::Fonts::PopFont();
		const float width = std::min(std::ceil(textWidth) + 12.0f * scale,
									 m_SceneRenderer->GetOptions().ShowDebugCategories
										 ? (availableWidth - ImGui::GetStyle().ItemSpacing.x * 3.0f) * 0.5f
										 : availableWidth - ImGui::GetStyle().ItemSpacing.x * 2.0f);
		if (width < 1.0f)
			return;
		if (!m_EditorViewport->PrepareOverlay({1.0f, 1.0f}, {}, width))
			return;
		ImGui::SetNextWindowSize({width, 0.0f});
		ImGui::SetNextWindowBgAlpha(0.48f);
		ImGuiEx::ScopedStyle padding(ImGuiStyleVar_WindowPadding, ImVec2(6.0f * scale, 4.0f * scale));
		m_EditorViewport->BeginOverlay("##viewport_performance_hud", flags);
		ImGuiLayer::RequestGlassBackdrop();
		// Numeric readout in the monospace face (JetBrains Mono), like the mock's fps/ms pill.
		ImGuiEx::Fonts::PushFont("Mono");
		ImGui::TextWrapped("%s", readout.c_str());
		ImGuiEx::Fonts::PopFont();
		ImGui::End();
	}

	void EditorLayer::UI_SceneToolbar()
	{
		const ImGuiStyle& style = ImGui::GetStyle();
		const float scale = style._MainScale;
		const float button = EditorChrome::ToolButtonSize * scale;
		const float height = EditorChrome::ToolbarHeight * scale;
		const float spacing = 2.0f * scale, gap = 10.0f * scale, edge = 6.0f * scale;
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		const float right = origin.x + ImGui::GetContentRegionAvail().x;
		const float y = ImFloor(origin.y + (height - button) * 0.5f);
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		drawList->AddRectFilled(origin, {right, origin.y + height}, Colors::Theme::background);
		drawList->AddLine({origin.x, origin.y + height - 1.0f}, {right, origin.y + height - 1.0f}, Colors::Theme::borderSubtle);

		// Menus open under their button, aligned to its right edge so they stay on the Scene View.
		const auto openUnder = [&](const char* popup)
		{
			ImGui::OpenPopup(popup);
			m_ToolbarPopupPos = {ImGui::GetItemRectMax().x, origin.y + height};
		};
		const auto beginMenu = [&](const char* popup)
		{
			ImGui::SetNextWindowPos(m_ToolbarPopupPos, ImGuiCond_Appearing, {1.0f, 0.0f});
			return ImGui::BeginPopup(popup);
		};

		// From the right edge inwards: the settings always show, the rest while there is room.
		float x = right - edge - button * 2.0f - spacing;
		ImGui::SetCursorScreenPos({x, y});
		if (EditorChrome::IconButton("##viewport_settings_btn", EditorChrome::Icon::Settings,
									 ImGui::IsPopupOpen("##viewport_settings_popup"), "Scene View settings"))
			openUnder("##viewport_settings_popup");
		ImGui::SetCursorScreenPos({x + button + spacing, y});
		const bool focused = m_Workspaces && m_Workspaces->IsSceneFocus();
		if (EditorChrome::IconButton("##viewport_maximize", EditorChrome::Icon::Maximize, focused,
									 focused ? "Leave Scene Focus" : "Scene Focus: the scene with its tools and settings, the other panels put away") &&
			m_Workspaces)
			m_Workspaces->ToggleSceneFocus();

		const float transport = button * 3.0f + spacing * 2.0f;
		const float transportX = ImFloor(std::min(origin.x + (right - origin.x - transport) * 0.5f, x - gap - transport));
		const bool showTransport = transportX >= origin.x + edge;
		if (showTransport)
		{
			ImGui::SetCursorScreenPos({transportX, y});
			UI_TransportButtons(button, spacing);
		}
		const float toolsRight = origin.x + edge;

		// Reserves room for a control to the left of the last one.
		const float limit = showTransport ? transportX + transport + gap : toolsRight;
		const auto place = [&](float width)
		{
			if (x - 4.0f * scale - width < limit)
				return false;
			x -= 4.0f * scale + width;
			ImGui::SetCursorScreenPos({x, y});
			return true;
		};
		SceneRendererOptions* options = m_SceneRenderer ? &m_SceneRenderer->GetOptions() : nullptr;
		if (options)
		{
			const char* mode = !options->EnablePathTracer ? "Raster###render_mode"
				: options->PathTracerDiffHeatmap ? "Diff vs Raster###render_mode"
				: options->PathTracerDebugView || options->PathTracerSampleHeatmap ? "Trace Debug###render_mode" : "Path Traced###render_mode";
			if (place(EditorChrome::DropdownWidth(mode)) && EditorChrome::Dropdown(mode, "How the scene is rendered"))
				openUnder("##render_mode_menu");
			const char* colliders = !options->ShowPhysicsColliders ? "Colliders: Off###colliders"
									: options->PhysicsColliderMode == SceneRendererOptions::PhysicsColliderView::All
										? "Colliders: All###colliders"
										: "Colliders: Selected###colliders";
			if (place(EditorChrome::DropdownWidth(colliders)) && EditorChrome::Dropdown(colliders, "Physics collider shapes"))
				openUnder("##colliders_menu");
		}
		const bool wireframe = m_EditorViewport->GetDisplayMode() == Viewport::DisplayMode::SelectedWireframe;
		const char* shading = wireframe ? "Wireframe###shading" : "Lit###shading";
		ImGui::BeginDisabled(m_PlayModeDebugViewsSuspended);
		if (place(EditorChrome::DropdownWidth(shading)) && EditorChrome::Dropdown(shading, "How the selection is drawn"))
			openUnder("##shading_menu");
		ImGui::EndDisabled();
		const bool view2D = m_EditorViewport->GetCamera().Is2DMode();
		const char* view = view2D ? "2D###view_mode" : "3D###view_mode";
		if (place(EditorChrome::DropdownWidth(view)) && EditorChrome::Dropdown(view, "Switch between the 3D and 2D views"))
			openUnder("##view_mode_menu");

		ImGuiEx::ScopedStyleStack popupStyle(ImGuiStyleVar_WindowPadding, ImVec2(12.0f * scale, 10.0f * scale),
											 ImGuiStyleVar_ItemSpacing, ImVec2(8.0f * scale, 6.0f * scale));
		if (options && beginMenu("##render_mode_menu"))
		{
			const auto choose = [&](bool pathTraced)
			{
				const bool diagnostic = options->PathTracerDiffHeatmap || options->PathTracerDebugView || options->PathTracerSampleHeatmap;
				if (m_SceneRendererPanel)
					m_SceneRendererPanel->EndLightingComparison();
				options->PathTracerDebugView = 0;
				options->PathTracerSampleHeatmap = false;
				if (options->EnablePathTracer == pathTraced && !diagnostic)
					return;
				options->EnablePathTracer = pathTraced;
				options->PathTracerResetCounter++;
				if (m_ActiveScene)
				{
					m_ActiveScene->GetPathTracingSettings().Enabled = pathTraced;
					EditorStack::Get().MarkSceneEdited("Path Tracing Settings");
				}
			};
			if (ImGui::MenuItem("Raster", nullptr, !options->EnablePathTracer))
				choose(false);
			if (ImGui::MenuItem("Path Traced", nullptr, options->EnablePathTracer && !options->PathTracerDiffHeatmap && !options->PathTracerDebugView && !options->PathTracerSampleHeatmap, RHIDevice::SupportsRayQuery()))
				choose(true);
			if (!RHIDevice::SupportsRayQuery())
				ImGui::SetItemTooltip("Needs a GPU with ray queries.");
			ImGui::EndPopup();
		}
		if (options && beginMenu("##colliders_menu"))
		{
			using Scope = SceneRendererOptions::PhysicsColliderView;
			const auto choose = [&](const char* label, bool show, Scope scope)
			{
				const bool current = options->ShowPhysicsColliders == show && (!show || options->PhysicsColliderMode == scope);
				if (!ImGui::MenuItem(label, nullptr, current))
					return;
				options->ShowPhysicsColliders = m_ShowPhysicsColliders = show;
				if (show)
					options->PhysicsColliderMode = scope;
				if (!m_PlayModeDebugViewsSuspended) // a Play-only toggle isn't the saved preference
					SaveEditorPreferences();
			};
			choose("Off", false, Scope::SelectedEntity);
			choose("Selected Entity", true, Scope::SelectedEntity);
			choose("All Entities", true, Scope::All);
			ImGui::EndPopup();
		}
		if (beginMenu("##shading_menu"))
		{
			if (ImGui::MenuItem("Lit", nullptr, !wireframe))
				m_EditorViewport->SetDisplayMode(Viewport::DisplayMode::Lit);
			if (ImGui::MenuItem("Selected Wireframe", nullptr, wireframe))
				m_EditorViewport->SetDisplayMode(Viewport::DisplayMode::SelectedWireframe);
			ImGui::EndPopup();
		}
		if (beginMenu("##view_mode_menu"))
		{
			if (ImGui::MenuItem("3D", nullptr, !view2D))
				m_EditorViewport->GetCamera().Set2DMode(false);
			if (ImGui::MenuItem("2D", nullptr, view2D))
				m_EditorViewport->GetCamera().Set2DMode(true);
			ImGui::EndPopup();
		}
		if (beginMenu("##viewport_settings_popup"))
		{
			UI_ViewportSettings();
			ImGui::EndPopup();
		}
		ImGui::SetCursorScreenPos(origin);
		ImGui::Dummy({right - origin.x, height}); // the row counts as content even with no image under it
		ImGui::SetCursorScreenPos({origin.x, origin.y + height});
	}

	// Play, simulate and stop alone, for the Game View.
	void EditorLayer::UI_GameToolbar()
	{
		const float scale = ImGui::GetStyle()._MainScale;
		const float button = EditorChrome::ToolButtonSize * scale, height = EditorChrome::ToolbarHeight * scale;
		const float spacing = 2.0f * scale;
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		const float width = ImGui::GetContentRegionAvail().x;
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		drawList->AddRectFilled(origin, {origin.x + width, origin.y + height}, Colors::Theme::background);
		if (const float x = (width - button * 3.0f - spacing * 2.0f) * 0.5f; x >= 0.0f)
		{
			ImGui::SetCursorScreenPos({ImFloor(origin.x + x), ImFloor(origin.y + (height - button) * 0.5f)});
			UI_TransportButtons(button, spacing);
		}
		ImGui::SetCursorScreenPos(origin);
		ImGui::Dummy({width, height});
		ImGui::SetCursorScreenPos({origin.x, origin.y + height});
	}

	// The icons down the left edge: each shows its panel, or closes it when it is already in front.
	void EditorLayer::UI_PanelRail(ImVec2 position, ImVec2 size)
	{
		struct Entry
		{
			const char* ID; // a workspace preset, or a panel below the presets
			const char* Icon;
			const char* Tooltip;
		};
		const std::string manualKeys = EditorShortcuts::Label(EditorShortcuts::Action::Manual);
		const std::string manualTooltip = manualKeys.empty() ? "Manual" : "Manual (" + manualKeys + ")";
		const Entry entries[] = {
			{"default.layout", LUX_ICON_CUBE, "Layout: build the scene"},
			{"default.focus", LUX_ICON_ARROWS_ALT, "Scene Focus: the scene, its tools and settings"},
			{"default.assets", LUX_ICON_FOLDER_OPEN_O, "Assets: browse and import"},
			{"default.scripting", LUX_ICON_CODE, "Scripting: write C# in Beam"},
			{"default.shading", LUX_ICON_SHARE_ALT, "Shading: materials in the Node Canvas"},
			{"default.audio", LUX_ICON_VOLUME_UP, "Audio: sounds and the mixer"},
			{"default.debugging", LUX_ICON_TACHOMETER, "Debugging: profiler and renderer"},
			{HELP_PANEL_ID, LUX_ICON_GRADUATION_CAP, manualTooltip.c_str()},
			{APPLICATION_SETTINGS_PANEL_ID, LUX_ICON_COG, "Application Settings"},
		};
		constexpr size_t presetCount = 7;
		const auto windowOf = [&](const char* id) -> ImGuiWindow*
		{
			const PanelData* panel = m_PanelManager->GetPanelData(Hash::GenerateFNVHash(id));
			return panel && panel->IsOpen ? ImGui::FindWindowByName(panel->GetWindowName()) : nullptr;
		};
		const auto inFront = [](const ImGuiWindow* window)
		{ return window && window->WasActive && !window->Hidden && (!window->DockIsActive || window->DockTabIsVisible); };

		std::array<EditorChrome::RailItem, std::size(entries)> items;
		for (size_t i = 0; i < items.size(); i++)
			items[i] = {entries[i].ID, entries[i].Icon, entries[i].Tooltip,
				i < presetCount ? m_Workspaces->ActiveLayout() == entries[i].ID : inFront(windowOf(entries[i].ID)), false};
		const std::span<const EditorChrome::RailItem> all = items;
		const int clicked = EditorChrome::Rail(position, size, all.first(presetCount), all.subspan(presetCount));
		if (clicked >= 0 && clicked < static_cast<int>(presetCount))
			m_Workspaces->Activate(entries[clicked].ID);
		else if (clicked >= 0)
		{
			const char* id = entries[clicked].ID;
			ImGuiWindow* window = windowOf(id);
			if (items[clicked].Active)
				m_PanelManager->SetOpen(Hash::GenerateFNVHash(id), false);
			else
			{
				m_PanelManager->SetOpen(Hash::GenerateFNVHash(id), true);
				if (window)
					ImGui::FocusWindow(window);
			}
		}
	}

	void EditorLayer::SetTool(EditorTool tool)
	{
		// Not in the middle of a drag: it would orphan the stroke's undo step.
		if (ImGuizmo::IsUsing() || Input::IsMouseButtonDown(MouseButton::Left))
			return;
		// The brushes edit the authored scene: their keys and palette commands do nothing during Play.
		if (tool > EditorTool::Scale && m_SceneState != SceneState::Edit)
			return;
		m_ActiveTool = tool;
		m_GizmoType = tool == EditorTool::Move ? ImGuizmo::OPERATION::TRANSLATE
			: tool == EditorTool::Rotate ? ImGuizmo::OPERATION::ROTATE
			: tool == EditorTool::Scale ? ImGuizmo::OPERATION::SCALE : -1;
		m_Collider2DTool.SetEnabled(tool == EditorTool::Collider2D);

		if (m_TilePalettePanel)
			m_TilePalettePanel->SetPainting(tool == EditorTool::Tiles);
		if (tool == EditorTool::Tiles)
			m_PanelManager->SetOpen(Hash::GenerateFNVHash(TILE_PALETTE_PANEL_ID), true);

		if (m_EnvironmentPanel)
		{
			using Brush = EnvironmentPanel::Brush;
			m_EnvironmentPanel->SetBrush(tool == EditorTool::Grass ? std::optional(Brush::Grass)
				: tool == EditorTool::River ? std::optional(Brush::River)
				: tool == EditorTool::Mist ? std::optional(Brush::Mist) : std::nullopt);
		}

		if (tool != EditorTool::Sculpt && tool != EditorTool::PaintTerrain)
			return;
		if (tool == EditorTool::PaintTerrain)
			m_TerrainBrush.Mode = TerrainBrushMode::Paint;
		else if (m_TerrainBrush.Mode == TerrainBrushMode::Paint)
			m_TerrainBrush.Mode = TerrainBrushMode::Raise;
		// With a single terrain there is nothing to choose.
		const Entity selected = m_SceneHierarchyPanel ? m_SceneHierarchyPanel->GetSelectedEntity() : Entity{};
		if (m_SceneState != SceneState::Edit || !m_SceneHierarchyPanel || (selected && selected.HasComponent<TerrainComponent>()))
			return;
		auto terrains = m_ActiveScene->GetAllEntitiesWith<TerrainComponent>();
		if (terrains.size() == 1)
			m_SceneHierarchyPanel->SetSelectedEntity(Entity{ *terrains.begin(), m_ActiveScene.Raw() });
	}

	void EditorLayer::ScaleBrush(float factor)
	{
		if (m_ActiveTool == EditorTool::Sculpt || m_ActiveTool == EditorTool::PaintTerrain)
			m_TerrainBrush.Radius = std::clamp(m_TerrainBrush.Radius * factor, 1.0f, 100.0f);
		else if (m_EnvironmentPanel && m_EnvironmentPanel->IsPainting())
			m_EnvironmentPanel->ScaleBrush(factor);
	}

	// The tools down the Scene View's left edge, with the chosen tool's settings beside them.
	void EditorLayer::UI_ToolShelf()
	{
		m_ToolShelfWidth = 0.0f;
		using Action = EditorShortcuts::Action;
		using Icon = EditorChrome::Icon;
		struct Entry
		{
			EditorTool Tool;
			Action Shortcut;
			const char* ID;
			Icon Shape;
			const char* Help;
			bool Divider;
		};
		static constexpr Entry entries[] = {
			{ EditorTool::Select, Action::GizmoNone, "##tool_select", Icon::Select, "Click an object to select it.", false },
			{ EditorTool::Move, Action::GizmoTranslate, "##tool_move", Icon::Move, "Drag the arrows to move the selection.", false },
			{ EditorTool::Rotate, Action::GizmoRotate, "##tool_rotate", Icon::Rotate, "Drag the rings to turn the selection.", false },
			{ EditorTool::Scale, Action::GizmoScale, "##tool_scale", Icon::Scale, "Drag the handles to resize the selection.", false },
			{ EditorTool::Sculpt, Action::ToolSculpt, "##tool_sculpt", Icon::Sculpt, "Raise, lower, smooth and flatten terrain.", true },
			{ EditorTool::PaintTerrain, Action::ToolPaintTerrain, "##tool_paint", Icon::Paint, "Paint the terrain's layers.", false },
			{ EditorTool::Grass, Action::ToolGrass, "##tool_grass", Icon::Grass, "Paint grass, trees, rocks or any mesh. Shift erases.", false },
			{ EditorTool::River, Action::ToolRiver, "##tool_river", Icon::River, "Click along a river's course.", false },
			{ EditorTool::Mist, Action::ToolMist, "##tool_mist", Icon::Mist, "Click to place a body of mist.", false },
			{ EditorTool::Tiles, Action::ToolTiles, "##tool_tiles", Icon::Tiles, "Paint the selected tilemap.", true },
			{ EditorTool::Collider2D, Action::ToolCollider2D, "##tool_collider2d", Icon::Collider, "Shape the selected entity's 2D colliders.", false },
		};

		const float scale = ImGui::GetStyle()._MainScale;
		const bool editing = m_SceneState == SceneState::Edit;
		std::array<EditorChrome::ShelfItem, std::size(entries) + 2> items; // the tools, then snapping and weather
		for (size_t i = 0; i < std::size(entries); i++)
		{
			const Entry& entry = entries[i];
			const std::string keys = EditorShortcuts::Label(entry.Shortcut);
			std::string tooltip = EditorShortcuts::Name(entry.Shortcut) + std::string(keys.empty() ? "" : " (" + keys + ")") + "\n" + entry.Help;
			// Moving objects also works during Play; the brushes edit the scene being authored.
			items[i] = { entry.ID, entry.Shape, std::move(tooltip), m_ActiveTool == entry.Tool,
				editing || entry.Tool <= EditorTool::Scale, entry.Divider };
		}
		// Not a mouse tool: it opens the panel and leaves the current tool in hand.
		items[std::size(entries)] = { "##tool_snap", Icon::Snap,
			std::format("Snap while dragging (or hold Ctrl)\nMove {:g}, rotate {:g} degrees, scale {:g}. Change them in the Scene View settings.",
				m_TranslationSnapValue, m_RotationSnapValue, m_ScaleSnapValue), m_UseGizmoSnap, true, false };
		// Beside the transform tools it belongs to.
		std::rotate(items.begin() + 4, items.begin() + std::size(entries), items.begin() + std::size(entries) + 1);
		items.back() = { "##tool_weather", Icon::Weather, "Sky and weather\nOpens the Environment panel.", false, editing, true };

		const glm::vec2* bounds = m_EditorViewport->GetImageBounds();
		const float maxHeight = bounds[1].y - bounds[0].y - 24.0f * scale;
		constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking |
			ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing;
		if (!m_EditorViewport->PrepareOverlay({0.0f, 0.0f}))
			return;
		ImGui::SetNextWindowBgAlpha(0.85f);
		{
			ImGuiEx::ScopedStyleStack padding(ImGuiStyleVar_WindowPadding, ImVec2(4.0f * scale, 4.0f * scale),
				ImGuiStyleVar_WindowRounding, EditorChrome::ShelfRounding * scale);
			m_EditorViewport->BeginOverlay("##viewport_tool_shelf", flags);
			const int clicked = EditorChrome::ToolShelf(items, maxHeight);
			m_ToolShelfWidth = ImGui::GetWindowWidth() + ImGui::GetStyle().ItemSpacing.x;
			ImGui::End();
			if (clicked == 4)
			{
				m_UseGizmoSnap = !m_UseGizmoSnap;
				SaveEditorPreferences();
			}
			else if (clicked == static_cast<int>(items.size()) - 1)
				m_PanelManager->SetOpen(Hash::GenerateFNVHash("EnvironmentPanel"), true);
			else if (clicked >= 0)
				SetTool(entries[clicked > 4 ? clicked - 1 : clicked].Tool);
		}

		// Select, move, rotate and scale have no settings of their own (snapping is in the toolbar).
		if (!editing || m_ActiveTool <= EditorTool::Scale)
			return;
		const float width = ImGui::GetFontSize() * 17.0f;
		if (!m_EditorViewport->PrepareOverlay({0.0f, 0.0f}, {m_ToolShelfWidth, 0.0f}, width))
			return;
		// The Scene View window has no padding, and this one must not inherit that.
		ImGuiEx::ScopedStyleStack optionsStyle(ImGuiStyleVar_WindowPadding, ImVec2(12.0f * scale, 8.0f * scale),
			ImGuiStyleVar_WindowRounding, EditorChrome::ShelfRounding * scale);
		ImGui::SetNextWindowSize({width, 0.0f});
		ImGui::SetNextWindowBgAlpha(0.85f);
		m_EditorViewport->BeginOverlay("##viewport_tool_options", flags);
		DrawToolOptions();
		m_ToolShelfWidth += ImGui::GetWindowWidth() + ImGui::GetStyle().ItemSpacing.x;
		ImGui::End();
	}

	void EditorLayer::DrawToolOptions()
	{
		const Entity selected = m_SceneHierarchyPanel ? m_SceneHierarchyPanel->GetSelectedEntity() : Entity{};
		switch (m_ActiveTool)
		{
		case EditorTool::Sculpt:
		case EditorTool::PaintTerrain:
		{
			if (!selected || !selected.HasComponent<TerrainComponent>())
			{
				ImGui::TextWrapped("Select a terrain, or create one from the Scene Hierarchy.");
				return;
			}
			TerrainBrush& brush = m_TerrainBrush;
			if (m_ActiveTool == EditorTool::Sculpt)
			{
				static constexpr const char* modes[] = { "Raise", "Lower", "Smooth", "Flatten" };
				for (int i = 0; i < IM_ARRAYSIZE(modes); i++)
				{
					if (i > 0)
						ImGui::SameLine();
					if (ImGui::RadioButton(modes[i], static_cast<int>(brush.Mode) == i))
						brush.Mode = static_cast<TerrainBrushMode>(i);
				}
			}
			else
			{
				int layer = static_cast<int>(brush.Layer);
				if (ImGui::Combo("Layer##terrain_brush", &layer, "Layer 1\0Layer 2\0Layer 3\0Layer 4\0"))
					brush.Layer = static_cast<uint32_t>(layer);
			}
			ImGui::SliderFloat("Radius##terrain_brush", &brush.Radius, 1.0f, 100.0f, "%.0f m");
			ImGui::SliderFloat("Strength##terrain_brush", &brush.Strength, 0.05f, 1.0f, "%.2f");
			ImGui::TextDisabled(m_ActiveTool == EditorTool::Sculpt ? "Shift swaps Raise and Lower." : "Layer textures are in Properties.");
			return;
		}
		case EditorTool::Grass:
		case EditorTool::River:
		case EditorTool::Mist:
			if (m_EnvironmentPanel)
				m_EnvironmentPanel->DrawBrushOptions();
			return;
		case EditorTool::Tiles:
			if (!selected || !selected.HasComponent<TilemapComponent>())
				ImGui::TextWrapped("Select an entity with a Tilemap.");
			else if (ImGui::Button("Open Tile Palette##tool_options", ImVec2(-FLT_MIN, 0.0f)))
				m_PanelManager->SetOpen(Hash::GenerateFNVHash(TILE_PALETTE_PANEL_ID), true);
			return;
		case EditorTool::Collider2D:
			ImGui::TextWrapped("Select an entity with a 2D collider and drag its handles. Shift+click removes a point.");
			return;
		default:
			return;
		}
	}

	// The contents of the Scene View's settings menu.
	void EditorLayer::UI_ViewportSettings()
	{
		{
			ImGui::PushItemWidth(ImGui::GetFontSize() * 9.0f);
			ImGui::SeparatorText("Snapping");
			bool settingsChanged = false;

			if (ImGui::Checkbox("Enable Gizmo Snap", &m_UseGizmoSnap))
				settingsChanged = true;
			if (m_UseGizmoSnap)
			{
				if (ImGui::DragFloat("Translate Snap", &m_TranslationSnapValue, 0.05f, 0.05f, 10.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp))
					settingsChanged = true;
				if (ImGui::DragFloat("Rotate Snap", &m_RotationSnapValue, 1.0f, 1.0f, 180.0f, "%.0f", ImGuiSliderFlags_AlwaysClamp))
					settingsChanged = true;
				if (ImGui::DragFloat("Scale Snap", &m_ScaleSnapValue, 0.01f, 0.01f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp))
					settingsChanged = true;
			}

			ImGui::SeparatorText("View");
			{
				EditorCamera& viewCamera = m_EditorViewport->GetCamera();
				bool view2D = viewCamera.Is2DMode();
				if (ImGui::Checkbox("2D View", &view2D))
					viewCamera.Set2DMode(view2D);
				ImGui::SetItemTooltip("Orthographic view of the XY plane. Middle or right drag pans, the wheel zooms.");
				if (view2D)
				{
					ImGui::Checkbox("Tile Grid", &m_ShowTileGrid2D);
					ImGui::SetItemTooltip("Cell lines over each tilemap, matching its cell size.");
					ImGui::Checkbox("Pixel Snap", &m_PixelSnap2D);
					ImGui::SetItemTooltip("Move gizmos snap to whole pixels at the scale below.");
					if (m_PixelSnap2D)
						ImGui::DragFloat("Pixels Per Unit", &m_PixelsPerUnit2D, 1.0f, 1.0f, 1024.0f, "%.0f", ImGuiSliderFlags_AlwaysClamp);
				}
			}

			ImGui::SeparatorText("Overlays");
			if (m_PlayModeDebugViewsSuspended)
				ImGui::TextDisabled("Debug views are suspended during Play.");

			if (m_PlayModeDebugViewsSuspended)
				ImGui::BeginDisabled();

			if (ImGui::Checkbox("Show Bounding Boxes", &m_ShowBoundingBoxes))
				settingsChanged = true;
			if (ImGui::Checkbox("Show Entity Icons", &m_ShowEntityIcons))
				settingsChanged = true;

			{
				static const char* volumeModeNames = "Off\0Selected\0All\0";
				int cameraFrustumMode = static_cast<int>(m_CameraFrustumMode);
				if (ImGui::Combo("Camera Frustums", &cameraFrustumMode, volumeModeNames))
				{
					m_CameraFrustumMode = static_cast<OverlayVolumeMode>(cameraFrustumMode);
					settingsChanged = true;
				}
				int lightVolumeMode = static_cast<int>(m_LightVolumeMode);
				if (ImGui::Combo("Light Volumes", &lightVolumeMode, volumeModeNames))
				{
					m_LightVolumeMode = static_cast<OverlayVolumeMode>(lightVolumeMode);
					settingsChanged = true;
				}
				ImGui::SetItemTooltip("Point light range spheres, spot light cones, and area light shadow frustums (or range spheres)");
			}

			if (m_SceneRenderer)
			{
				auto& options = m_SceneRenderer->GetOptions();
				if (ImGui::Checkbox("Show Grid", &options.ShowGrid))
				{
					auto& settings = Application::Get().GetSettings();
					settings.SetInt("Editor.ShowGrid", options.ShowGrid ? 1 : 0);
					settings.Serialize();
				}
			}

			if (ImGui::Checkbox("Performance HUD", &m_ShowViewportPerformanceHUD))
				settingsChanged = true;

			int displayMode = (int)m_EditorViewport->GetDisplayMode();
			if (ImGui::Combo("Display Mode", &displayMode, "Lit\0Selected Wireframe\0"))
				m_EditorViewport->SetDisplayMode((Viewport::DisplayMode)displayMode);

			if (m_PlayModeDebugViewsSuspended)
				ImGui::EndDisabled();

			// Outside the suspended block: colliders are checked against moving bodies, so they stay
			// available in Play (off on entry, restored on Stop; the Scene View keeps the editor camera).
			if (m_SceneRenderer)
			{
				auto& options = m_SceneRenderer->GetOptions();
				int colliderMode = static_cast<int>(options.PhysicsColliderMode);
				if (ImGui::Combo("Collider Scope", &colliderMode, "Selected Entity\0All Entities\0"))
					options.PhysicsColliderMode = static_cast<SceneRendererOptions::PhysicsColliderView>(colliderMode);
				ImGui::Checkbox("Colliders On Top", &options.ShowPhysicsCollidersOnTop);
				if (ImGui::Checkbox("Show Physics Colliders", &options.ShowPhysicsColliders))
				{
					m_ShowPhysicsColliders = options.ShowPhysicsColliders;
					settingsChanged |= !m_PlayModeDebugViewsSuspended; // a Play-only toggle isn't the saved preference
				}
			}

			// The acoustics only run in Play, so this is where it matters.
			if (m_AudioDebugPanel)
			{
				ImGui::SeparatorText("Acoustics");
				bool seeTheSound = m_AudioDebugPanel->IsSeeTheSoundEnabled();
				if (ImGui::Checkbox("See the Sound", &seeTheSound))
					m_AudioDebugPanel->SetSeeTheSoundEnabled(seeTheSound);
				ImGui::SetItemTooltip("Soundwave paths with wall labels, zones and emitters, drawn during Play.");
			}
			if (m_SceneRenderer)
			{
				ImGui::Checkbox("Acoustic Materials", &m_SceneRenderer->GetOptions().ShowDebugCategories);
				ImGui::SetItemTooltip("Tints every surface the acoustics see by its acoustic material, in edit mode and Play. Replaces the physics collider view while on.");
			}

			// The doc places the "back to Simple" affordance in the viewport toolbar, shown only
			// while Advanced mode is active.
			if (!m_SimpleLayout)
			{
				ImGui::Separator();
				if (ImGui::MenuItem("Switch to Simple Mode"))
					SetEditorLayoutMode(true);
			}

			if (settingsChanged)
			{
				ApplyEditorPreferences();
				SaveEditorPreferences();
			}

			ImGui::PopItemWidth();
		}
	}

	void EditorLayer::UI_ViewportOrientationGizmo()
	{
		// The 2D view has one fixed orientation; the axis widget would only let the user rotate out of it.
		if (!m_EditorViewport || m_EditorViewport->GetCamera().Is2DMode())
			return;

		const glm::vec2& viewportSize = m_EditorViewport->GetSize();
		if (viewportSize.x <= 0.0f || viewportSize.y <= 0.0f)
			return;

		ImGuiEx::ScopedWindowScale windowScale("Scene View");
		const float scale = ImGui::GetStyle()._MainScale;
		const auto& gap = ImGui::GetStyle().ItemSpacing;
		if (!m_EditorViewport->PrepareOverlay({1.0f, 0.0f}))
			return;
		const float windowExtent =
			std::min({(k_OrientationRadius + k_OrientationPadding) * 2.0f * scale,
					  viewportSize.x - gap.x * 2.0f, viewportSize.y - gap.y * 2.0f});
		const float gizmoRadius = std::max(0.0f, windowExtent * 0.5f - k_OrientationPadding * scale);

		const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking |
			ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize |
			ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;

		ImGui::SetNextWindowBgAlpha(0.0f);
		ImGuiEx::ScopedStyleStack padding(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f), ImGuiStyleVar_WindowBorderSize, 0.0f);
		m_EditorViewport->BeginOverlay("##viewport_orientation_gizmo", flags);
		ImGui::Dummy(ImVec2(windowExtent, windowExtent));

		const ImVec2 winMin = ImGui::GetItemRectMin();
		const ImVec2 center(winMin.x + windowExtent * 0.5f, winMin.y + windowExtent * 0.5f);
		ImDrawList* drawList = ImGui::GetWindowDrawList();

		// Rotation-only basis from the camera view matrix: transforming a world axis by it gives the
		// axis direction in view space. Screen projection is orthographic — (x, -y), z only for
		// draw ordering so nearer axis heads paint over farther ones.
		const glm::mat4& view = m_EditorViewport->GetCamera().GetViewMatrix();

		struct Axis { glm::vec3 world; ImU32 color; const char* label; };
		const Axis axes[6] = {
			{ { 1.0f, 0.0f, 0.0f }, Colors::Theme::axisX, "X" },
			{ { 0.0f, 1.0f, 0.0f }, Colors::Theme::axisY, "Y" },
			{ { 0.0f, 0.0f, 1.0f }, Colors::Theme::axisZ, "Z" },
			{ { -1.0f, 0.0f, 0.0f }, Colors::Theme::axisX, "-X" },
			{ { 0.0f, -1.0f, 0.0f }, Colors::Theme::axisY, "-Y" },
			{ { 0.0f, 0.0f, -1.0f }, Colors::Theme::axisZ, "-Z" },
		};

		struct Projected { ImVec2 tip; float depth; ImU32 color; const char* label; };
		Projected projected[6];
		for (int i = 0; i < 6; i++)
		{
			const glm::vec3 v = glm::vec3(view * glm::vec4(axes[i].world, 0.0f));
			projected[i] = {
				ImVec2(center.x + v.x * gizmoRadius, center.y - v.y * gizmoRadius),
				v.z, axes[i].color, axes[i].label };
		}

		int order[6] = { 0, 1, 2, 3, 4, 5 };
		std::sort(order, order + 6, [&](int a, int b) { return projected[a].depth < projected[b].depth; });

		// Hit-test front to back so overlapping axis heads select the visible one.
		int hoveredAxis = -1;
		if (ImGui::IsWindowHovered())
		{
			const ImVec2 mouse = ImGui::GetMousePos();
			for (int idx = 5; idx >= 0; idx--)
			{
				const ImVec2 delta(mouse.x - projected[order[idx]].tip.x, mouse.y - projected[order[idx]].tip.y);
				if (delta.x * delta.x + delta.y * delta.y <=
					k_OrientationTipRadius * k_OrientationTipRadius * scale * scale)
				{
					hoveredAxis = order[idx];
					break;
				}
			}
		}
		if (hoveredAxis >= 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
		{
			EditorCamera& camera = m_EditorViewport->GetCamera();
			const glm::vec3 axis = axes[hoveredAxis].world;
			const float pitch = glm::asin(axis.y);
			const float yaw = axis.y != 0.0f ? camera.GetYaw() : glm::atan(-axis.x, axis.z);
			camera.SetOrbitState(camera.GetFocalPoint(), camera.GetDistance(), pitch, yaw);
		}

		// A plate in the editor's own panel colour, with square chips on the axes.
		const ImVec2 plateMax(winMin.x + windowExtent, winMin.y + windowExtent);
		drawList->AddRectFilled(winMin, plateMax, IM_COL32(21, 23, 26, ImGui::IsWindowHovered() ? 235 : 170), EditorChrome::ShelfRounding * scale);
		drawList->AddRect(winMin, plateMax, Colors::Theme::borderSubtle, EditorChrome::ShelfRounding * scale);
		for (int idx = 0; idx < 6; idx++)
		{
			const int axis = order[idx];
			const Projected& p = projected[axis];
			const bool positive = axis < 3, hovered = axis == hoveredAxis;
			// Positive axes carry a stem and a lettered chip; negative ones are a small tick.
			const float half = k_OrientationTipRadius * scale * (positive || hovered ? 0.85f : 0.4f);
			const ImVec2 lo(p.tip.x - half, p.tip.y - half), hi(p.tip.x + half, p.tip.y + half);
			if (positive)
				drawList->AddLine(center, p.tip, p.color, 2.0f * scale);
			drawList->AddRectFilled(lo, hi, p.color, 3.0f * scale);
			if (hovered)
				drawList->AddRect(lo, hi, Colors::Theme::textBrighter, 3.0f * scale, 0, 1.5f * scale);
			if (positive || hovered)
			{
				ImGuiEx::Fonts::PushFont("Small");
				const ImVec2 labelSize = ImGui::CalcTextSize(p.label);
				drawList->AddText(ImVec2(p.tip.x - labelSize.x * 0.5f, p.tip.y - labelSize.y * 0.5f), Colors::Theme::titlebar, p.label);
				ImGuiEx::Fonts::PopFont();
			}
		}

		ImGui::End();
	}


	static EditorShortcuts::Chord CurrentChord(KeyCode key)
	{
		return { key,
			Input::IsKeyDown(Key::LeftControl) || Input::IsKeyDown(Key::RightControl),
			Input::IsKeyDown(Key::LeftShift) || Input::IsKeyDown(Key::RightShift),
			Input::IsKeyDown(Key::LeftAlt) || Input::IsKeyDown(Key::RightAlt) };
	}

	// A key bound without Ctrl or Alt is typing while a text field is active. F1 and up never type.
	static bool IsTyping(const EditorShortcuts::Chord& chord)
	{
		return ImGui::GetIO().WantTextInput && !chord.Ctrl && !chord.Alt && chord.Key < Key::F1;
	}

	void EditorLayer::OnEvent(Event& e)
	{
		// The export overlay locks the editor: no shortcuts, picking or camera input until it ends.
		// The title bar still drags the window.
		if (m_PendingRuntimeExport)
		{
			EventDispatcher dispatcher(e);
			dispatcher.Dispatch<WindowTitleBarHitTestEvent>(LUX_BIND_EVENT_FN(EditorLayer::OnTitleBarHitTest));
			return;
		}

		// Rebinding takes every key press before anything can act on it.
		if (EditorShortcuts::IsCapturing())
		{
			EventDispatcher captureDispatcher(e);
			captureDispatcher.Dispatch<KeyPressedEvent>([](KeyPressedEvent& key)
			{
				if (key.GetRepeatCount() == 0)
				{
					EditorShortcuts::Capture(CurrentChord(key.GetKeyCode()));
					if (!EditorShortcuts::IsCapturing())
						EditorShortcuts::Save(Application::Get().GetSettings());
				}
				return true;
			});
			if (e.Handled)
				return;
		}

		// The command palette opens from anywhere, whichever panel has the keyboard.
		EventDispatcher paletteDispatcher(e);
		paletteDispatcher.Dispatch<KeyPressedEvent>([this](KeyPressedEvent& key)
		{
			const EditorShortcuts::Chord chord = CurrentChord(key.GetKeyCode());
			// Without a project nothing draws the palette.
			if (!m_CommandPalette || !Project::GetActive() || key.GetRepeatCount() != 0 || IsTyping(chord) ||
				(m_EditorViewport && m_EditorViewport->GetCamera().IsMouseCaptured()) ||
				EditorShortcuts::Find(chord) != EditorShortcuts::Action::CommandPalette)
				return false;
			if (!m_CommandPalette->IsOpen())
				RegisterCommands(); // shortcuts may have been rebound
			m_CommandPalette->Toggle();
			return true;
		});
		if (e.Handled)
			return;

		// Workspace navigation is global, including focused document and graph editors.
		EventDispatcher workspaceDispatcher(e);
		workspaceDispatcher.Dispatch<KeyPressedEvent>(
			[this](KeyPressedEvent& key)
			{
				const bool control =
					Input::IsKeyDown(Key::LeftControl) || Input::IsKeyDown(Key::RightControl);
				const bool shift =
					Input::IsKeyDown(Key::LeftShift) || Input::IsKeyDown(Key::RightShift);
				const bool alt = Input::IsKeyDown(Key::LeftAlt) || Input::IsKeyDown(Key::RightAlt);
				if (!Project::GetActive() || !control || shift || alt || key.GetKeyCode() < Key::D1 ||
					key.GetKeyCode() > Key::D9 || ImGui::GetTopMostPopupModal() ||
					(m_EditorViewport && m_EditorViewport->GetCamera().IsMouseCaptured()))
					return false;
				if (key.GetRepeatCount() == 0)
					m_Workspaces->RequestShortcut(static_cast<size_t>(key.GetKeyCode()) -
												  static_cast<size_t>(Key::D0));
				return true;
			});
		if (e.Handled)
			return;

		// Hover reads false while the camera holds the mouse, and right-drag + scroll sets fly speed.
		if (m_EditorViewport && (m_EditorViewport->IsHovered() || m_EditorViewport->GetCamera().IsMouseCaptured()))
			m_EditorViewport->GetCamera().OnEvent(e);

		// The key a rebind screen is waiting for is not also a shortcut (Delete would delete the selection).
		if (e.GetEventType() == EventType::KeyPressed && InputActions::IsCapturing())
			return;

		m_PanelManager->OnEvent(e);

		EventDispatcher dispatcher(e);
		dispatcher.Dispatch<KeyPressedEvent>(LUX_BIND_EVENT_FN(EditorLayer::OnKeyPressed));
		dispatcher.Dispatch<MouseButtonPressedEvent>(LUX_BIND_EVENT_FN(EditorLayer::OnMouseButtonPressed));
		dispatcher.Dispatch<WindowTitleBarHitTestEvent>(LUX_BIND_EVENT_FN(EditorLayer::OnTitleBarHitTest));
	}

	bool EditorLayer::OnKeyPressed(KeyPressedEvent& e)
	{
		// Popup navigation consumes an unmodified key by matching a menu item's first letter, so
		// while a popup is open that key must not also edit the scene underneath it. Ctrl/Shift
		// chords stay live: an open popup (the narrow-window Controls menu, a panel's More overflow)
		// must not swallow Save, Undo or Open Project.
		bool control = Input::IsKeyDown(Key::LeftControl) || Input::IsKeyDown(Key::RightControl);
		bool shift = Input::IsKeyDown(Key::LeftShift) || Input::IsKeyDown(Key::RightShift);
		if (ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup) && !control && !shift)
			return true;

		using Action = EditorShortcuts::Action;
		const EditorShortcuts::Chord chord = CurrentChord(e.GetKeyCode());
		const Action action = EditorShortcuts::Find(chord);

		// On the start screen only Open Project applies; everything else acts on a scene or project.
		if (!Project::GetActive())
		{
			if (action == Action::OpenProject)
				OpenProject();
			return false;
		}

		// While the camera holds the mouse, WASD/QE fly it and Ctrl/Shift set its speed: those keys
		// must not also switch gizmos, duplicate the selection (Ctrl+D) or save (Ctrl+S).
		if (m_EditorViewport && m_EditorViewport->GetCamera().IsMouseCaptured())
			return false;

		if (IsTyping(chord))
			return false;
		// Undo and redo also stay with ImGui's own in-field undo.
		const bool typing = ImGui::GetIO().WantTextInput;

		switch (action)
		{
		case Action::NewScene:    NewScene(); break;
		case Action::OpenProject: OpenProject(); break;
		case Action::SaveScene:   SaveScene(); break;
		case Action::SaveSceneAs: SaveSceneAs(); break;
		case Action::Duplicate:   OnDuplicateEntity(); break;
		case Action::Manual:      OpenHelpTopic(HelpPanel::HomeTopic); break;
		case Action::BookmarkEntity: ToggleEntityBookmark(); break;
		case Action::Undo: if (!typing) UndoSceneEdit(); break;
		case Action::Redo:
		case Action::RedoAlternate: if (!typing) RedoSceneEdit(); break;
		case Action::GizmoNone:      SetTool(EditorTool::Select); break;
		case Action::GizmoTranslate: SetTool(EditorTool::Move); break;
		case Action::GizmoRotate:    SetTool(EditorTool::Rotate); break;
		case Action::GizmoScale:     SetTool(EditorTool::Scale); break;
		case Action::ToolSculpt:       SetTool(EditorTool::Sculpt); break;
		case Action::ToolPaintTerrain: SetTool(EditorTool::PaintTerrain); break;
		case Action::ToolGrass:        SetTool(EditorTool::Grass); break;
		case Action::ToolRiver:        SetTool(EditorTool::River); break;
		case Action::ToolMist:         SetTool(EditorTool::Mist); break;
		case Action::ToolTiles:        SetTool(EditorTool::Tiles); break;
		case Action::ToolCollider2D:   SetTool(EditorTool::Collider2D); break;
		case Action::BrushSmaller:     ScaleBrush(1.0f / 1.2f); break;
		case Action::BrushLarger:      ScaleBrush(1.2f); break;
		case Action::SceneFocus:       if (m_Workspaces) m_Workspaces->ToggleSceneFocus(); break;
		case Action::ReloadShaders:  Renderer::ReloadShaders(true); break;
		case Action::ReloadScripts:  ReloadScriptsWithFeedback(); break;
		case Action::PauseGame:      OnScenePause(); break;
		case Action::StepFrame:      OnSceneStepFrame(); break;
		default: break;
		}

		// Viewport camera bookmarks: Ctrl+Shift+<1-9> stores the view, <1-9> jumps to it. Gated on
		// the viewport being hovered and no text field active, so digits typed elsewhere are untouched.
		const int keyCode = static_cast<int>(e.GetKeyCode());
		if (keyCode >= static_cast<int>(Key::D1) && keyCode <= static_cast<int>(Key::D9)
			&& m_EditorViewport && m_EditorViewport->IsHovered() && !ImGui::GetIO().WantTextInput)
		{
			const int slot = keyCode - static_cast<int>(Key::D0);
			if (control && shift)
				SetCameraBookmark(slot);
			else if (!control && !shift)
				JumpToCameraBookmark(slot);
		}

		return false;
	}

	bool EditorLayer::OnMouseButtonPressed(MouseButtonPressedEvent& e)
	{
		if (e.GetMouseButton() == MouseButton::Left)
		{
			const bool paintingTiles = m_TilePalettePanel && m_SceneState == SceneState::Edit && m_TilePalettePanel->IsPainting();
			const bool sculpting = m_SceneState == SceneState::Edit && m_SceneHierarchyPanel
				&& (m_ActiveTool == EditorTool::Sculpt || m_ActiveTool == EditorTool::PaintTerrain)
				&& m_SceneHierarchyPanel->GetSelectedEntity() && m_SceneHierarchyPanel->GetSelectedEntity().HasComponent<TerrainComponent>();
			const bool painting = m_SceneState == SceneState::Edit && m_EnvironmentPanel && m_EnvironmentPanel->IsPainting();
			if (m_EditorViewport && m_EditorViewport->IsHovered() && !paintingTiles && !sculpting && !painting && !m_Collider2DTool.IsHot()
				&& (m_Collider2DTool.IsEditing() || !ImGuizmo::IsOver()) && !Input::IsKeyDown(Key::LeftAlt))
			{
				if (m_SceneHierarchyPanel && !RequestGPUPick())
					m_SceneHierarchyPanel->SetSelectedEntity(CastMousePick());
			}
		}
		return false;
	}

	void EditorLayer::GetViewportCameraMatrices(glm::mat4& outView, glm::mat4& outProjection)
	{
		// The Scene View renders through the editor camera in every scene state, Play included; the
		// primary camera is the Game View's.
		const EditorCamera& editorCamera = m_EditorViewport->GetCamera();
		outView = editorCamera.GetViewMatrix();
		outProjection = editorCamera.GetUnReversedProjectionMatrix();
	}

	// The Scene View's mouse sculpts and paints the selected terrain while its brush is on. Returns
	// whether it is, in which case selection and the gizmo step aside. Edit state only.
	bool EditorLayer::UpdateTerrainSculpting(float deltaTime)
	{
		m_TerrainBrushVisible = false;
		Entity selected = m_SceneHierarchyPanel ? m_SceneHierarchyPanel->GetSelectedEntity() : Entity{};
		Ref<Terrain> terrain;
		AssetHandle handle = 0;
		const bool explaining = m_SceneHierarchyPanel && m_SceneHierarchyPanel->IsExplainingTerrain();
		if (m_SceneState == SceneState::Edit && (explaining || m_ActiveTool == EditorTool::Sculpt || m_ActiveTool == EditorTool::PaintTerrain)
			&& selected && selected.HasComponent<TerrainComponent>())
		{
			handle = selected.GetComponent<TerrainComponent>().Terrain;
			if (handle && AssetManager::GetAssetType(handle) == AssetType::Terrain)
				terrain = AssetManager::GetAsset<Terrain>(handle);
		}

		// Read before any early return: the click that selects a terrain must not count as a new press next frame.
		const bool down = Input::IsMouseButtonDown(MouseButton::Left);
		const bool pressed = down && !m_TerrainMouseWasDown;
		m_TerrainMouseWasDown = down;

		// A stroke ends with the button, or with the tool or selection it belongs to.
		if (m_TerrainStroke && (m_TerrainStroke->Terrain != handle || !Input::IsMouseButtonDown(MouseButton::Left)))
			EndTerrainStroke();
		if (!terrain || !m_EditorViewport)
			return false;

		TerrainBrush brush = m_TerrainBrush;
		if (Input::IsKeyDown(Key::LeftShift) && brush.Mode <= TerrainBrushMode::Lower)
			brush.Mode = brush.Mode == TerrainBrushMode::Raise ? TerrainBrushMode::Lower : TerrainBrushMode::Raise;

		const bool navigating = Input::IsKeyDown(Key::LeftAlt) || Input::IsMouseButtonDown(MouseButton::Right) || Input::IsMouseButtonDown(MouseButton::Middle);

		const glm::vec2* bounds = m_EditorViewport->GetImageBounds();
		const float width = bounds[1].x - bounds[0].x, height = bounds[1].y - bounds[0].y;
		const float mouseX = Viewport::MousePosition().x - bounds[0].x, mouseY = Viewport::MousePosition().y - bounds[0].y;
		if (!m_EditorViewport->IsHovered() || navigating || width <= 1.0f || height <= 1.0f || mouseX < 0.0f || mouseY < 0.0f || mouseX > width || mouseY > height)
			return true;

		glm::vec3 rayOrigin, rayDirection;
		if (!GetPickRay({ mouseX / width, mouseY / height }, rayOrigin, rayDirection))
			return true;
		const glm::mat4 world = m_ActiveScene->GetWorldSpaceTransformMatrix(selected);
		const glm::mat4 inverseWorld = glm::inverse(world);
		const glm::vec3 origin = glm::vec3(inverseWorld * glm::vec4(rayOrigin, 1.0f));
		const glm::vec3 direction = glm::vec3(inverseWorld * glm::vec4(rayDirection, 0.0f));
		float distance = 0.0f;
		if (!terrain->Raycast(origin, direction, distance))
			return true;
		const glm::vec3 hit = origin + direction * distance;

		if (explaining)
		{
			if (pressed)
				m_SceneHierarchyPanel->ExplainTerrainSpot(terrain, hit, selected.GetComponent<TerrainComponent>().World);
			return true;
		}

		m_TerrainBrushVisible = true;
		m_TerrainBrushCenter = hit;
		m_TerrainBrushRadius = brush.Radius;
		m_TerrainBrushWorld = world;
		m_TerrainBrushTerrain = handle;

		if (pressed && !m_TerrainStroke)
		{
			m_TerrainStroke.emplace(TerrainStroke{}); // clang: the nested struct has no default constructor inside optional
			m_TerrainStroke->Terrain = handle;
			m_TerrainStroke->Before = terrain->CopyPatch(terrain->GetFullRect());
			m_TerrainStroke->FlattenHeight = hit.y;
			terrain->SetSculpting(true);
		}
		if (m_TerrainStroke && down)
		{
			brush.FlattenHeight = m_TerrainStroke->FlattenHeight;
			m_TerrainStroke->Rect.Include(terrain->ApplyBrush(brush, hit.x, hit.z, std::min(deltaTime, 0.05f)));
		}
		return true;
	}

	void EditorLayer::EndTerrainStroke()
	{
		const TerrainStroke stroke = std::move(*m_TerrainStroke);
		m_TerrainStroke.reset();
		Ref<Terrain> terrain = AssetManager::GetAsset<Terrain>(stroke.Terrain);
		if (terrain)
			terrain->SetSculpting(false);
		if (!terrain || stroke.Rect.IsEmpty())
			return;

		const auto before = std::make_shared<TerrainPatch>(terrain->CropPatch(stroke.Before, stroke.Rect));
		const auto after = std::make_shared<TerrainPatch>(terrain->CopyPatch(stroke.Rect));
		auto apply = [handle = stroke.Terrain](const TerrainPatch& patch)
		{
			if (Ref<Terrain> target = AssetManager::GetAsset<Terrain>(handle))
				target->ApplyPatch(patch);
		};
		PushUndoCommand("Terrain Brush", [apply, before]() { apply(*before); }, [apply, after]() { apply(*after); },
			before->GetBytes() + after->GetBytes());
	}

	// The Scene View's mouse paints grass, meshes, rivers and mist while one of those tools is chosen.
	// Returns whether it is, in which case selection and the gizmo step aside. Edit state only.
	bool EditorLayer::UpdateEnvironmentPainting()
	{
		m_PaintPoint.reset();
		const bool down = Input::IsMouseButtonDown(MouseButton::Left);
		const bool pressed = down && !m_PaintMouseWasDown;
		m_PaintMouseWasDown = down;
		if (!m_EnvironmentPanel)
			return false;
		const bool painting = m_SceneState == SceneState::Edit && m_EnvironmentPanel->IsPainting() && m_EditorViewport;
		if (!painting || !down)
		{
			m_PaintStroking = false;
			m_EnvironmentPanel->EndStroke();
		}
		if (!painting)
			return false;

		const bool navigating = Input::IsKeyDown(Key::LeftAlt) || Input::IsMouseButtonDown(MouseButton::Right) || Input::IsMouseButtonDown(MouseButton::Middle);
		const glm::vec2* bounds = m_EditorViewport->GetImageBounds();
		const float width = bounds[1].x - bounds[0].x, height = bounds[1].y - bounds[0].y;
		const float mouseX = Viewport::MousePosition().x - bounds[0].x, mouseY = Viewport::MousePosition().y - bounds[0].y;
		if (!m_EditorViewport->IsHovered() || navigating || width <= 1.0f || height <= 1.0f || mouseX < 0.0f || mouseY < 0.0f || mouseX > width || mouseY > height)
			return true;

		glm::vec3 origin, direction;
		if (!GetPickRay({ mouseX / width, mouseY / height }, origin, direction))
			return true;

		// The terrain under the mouse, else the level plane at height zero.
		std::optional<glm::vec3> hit;
		for (auto e : m_ActiveScene->GetAllEntitiesWith<TerrainComponent>())
		{
			Entity entity{ e, m_ActiveScene.Raw() };
			const AssetHandle handle = entity.GetComponent<TerrainComponent>().Terrain;
			if (!handle || AssetManager::GetAssetType(handle) != AssetType::Terrain)
				continue;
			const Ref<Terrain> terrain = AssetManager::GetAsset<Terrain>(handle);
			const glm::mat4 world = m_ActiveScene->GetWorldSpaceTransformMatrix(entity);
			const glm::mat4 inverseWorld = glm::inverse(world);
			const glm::vec3 localOrigin = inverseWorld * glm::vec4(origin, 1.0f);
			const glm::vec3 localDirection = inverseWorld * glm::vec4(direction, 0.0f);
			float distance = 0.0f;
			if (terrain && terrain->Raycast(localOrigin, localDirection, distance))
			{
				hit = glm::vec3(world * glm::vec4(localOrigin + localDirection * distance, 1.0f));
				break;
			}
		}
		if (!hit && std::abs(direction.y) > 1.0e-4f && -origin.y / direction.y > 0.0f)
			hit = origin - direction * (origin.y / direction.y);
		if (!hit)
			return true;

		m_PaintPoint = hit;
		m_PaintStroking = down && (m_PaintStroking || pressed);
		if (m_PaintStroking)
			m_EnvironmentPanel->Stroke(*hit, pressed, Input::IsKeyDown(Key::LeftShift));
		return true;
	}

	void EditorLayer::DrawEnvironmentBrush()
	{
		if (!m_PaintPoint)
			return;
		constexpr int segments = 64;
		const float radius = m_EnvironmentPanel->GetBrushRadius();
		glm::vec3 previous(0.0f);
		for (int i = 0; i <= segments; i++)
		{
			const float angle = glm::two_pi<float>() * i / segments;
			glm::vec3 point = *m_PaintPoint + glm::vec3(std::cos(angle), 0.0f, std::sin(angle)) * radius;
			point.y = EnvironmentTools::GroundHeight(*m_ActiveScene, point) + 0.1f;
			if (i > 0)
				m_Renderer2D->DrawLine(previous, point, { 0.4f, 0.9f, 0.4f, 1.0f }, true);
			previous = point;
		}
	}

	// The brush circle, laid on the ground.
	void EditorLayer::DrawTerrainBrush()
	{
		if (!m_TerrainBrushVisible)
			return;
		const Ref<Terrain> terrain = AssetManager::GetAsset<Terrain>(m_TerrainBrushTerrain);
		if (!terrain)
			return;
		constexpr int segments = 64;
		glm::vec3 previous(0.0f);
		bool hasPrevious = false;
		for (int i = 0; i <= segments; i++)
		{
			const float angle = glm::two_pi<float>() * i / segments;
			glm::vec3 local = m_TerrainBrushCenter + glm::vec3(std::cos(angle), 0.0f, std::sin(angle)) * m_TerrainBrushRadius;
			const bool inside = terrain->GetHeight(local.x, local.z, local.y);
			const glm::vec3 point = glm::vec3(m_TerrainBrushWorld * glm::vec4(local.x, local.y + 0.1f, local.z, 1.0f));
			if (inside && hasPrevious)
				m_Renderer2D->DrawLine(previous, point, { 1.0f, 0.85f, 0.2f, 1.0f }, true);
			previous = point;
			hasPrevious = inside;
		}
	}

	// Routes the Scene View's mouse to the Tile Palette while it paints. Returns whether it is painting, in which case
	// selection and the gizmo step aside. Edit state only: playing scenes keep their tiles.
	bool EditorLayer::UpdateTilePainting()
	{
		if (!m_TilePalettePanel || !m_ActiveScene || !m_EditorViewport)
			return false;

		Entity selected = m_SceneHierarchyPanel ? m_SceneHierarchyPanel->GetSelectedEntity() : Entity{};
		m_TilePalettePanel->SetTarget(m_SceneState == SceneState::Edit ? selected : Entity{});
		if (m_SceneState != SceneState::Edit || !m_TilePalettePanel->IsPainting())
			return false;

		const Entity target = m_TilePalettePanel->GetTarget();
		const glm::mat4 world = m_ActiveScene->GetWorldSpaceTransformMatrix(target);
		const glm::vec2 cellSize = target.GetComponent<TilemapComponent>().CellSize;
		const EditorCamera& camera = m_EditorViewport->GetCamera();

		const bool navigating = Input::IsKeyDown(Key::LeftAlt) || Input::IsMouseButtonDown(MouseButton::Right) || Input::IsMouseButtonDown(MouseButton::Middle);
		const bool down = m_EditorViewport->IsHovered() && !navigating && !ImGuizmo::IsOver() && Input::IsMouseButtonDown(MouseButton::Left);

		// The mouse ray against the tilemap's plane (local z = 0); the NDC comes from the image, as in CastMousePick.
		bool onPlane = false;
		glm::ivec2 cell(0);
		const glm::vec2* bounds = m_EditorViewport->GetImageBounds();
		const float width = bounds[1].x - bounds[0].x, height = bounds[1].y - bounds[0].y;
		const float mouseX = Viewport::MousePosition().x - bounds[0].x, mouseY = Viewport::MousePosition().y - bounds[0].y;
		if (m_EditorViewport->IsHovered() && width > 1.0f && height > 1.0f && mouseX >= 0.0f && mouseY >= 0.0f && mouseX <= width && mouseY <= height)
		{
			const glm::mat4 inverseViewProjection = glm::inverse(camera.GetViewProjection());
			const float ndcX = (mouseX / width) * 2.0f - 1.0f, ndcY = 1.0f - (mouseY / height) * 2.0f;
			glm::vec4 nearPoint = inverseViewProjection * glm::vec4(ndcX, ndcY, 0.0f, 1.0f);
			glm::vec4 farPoint = inverseViewProjection * glm::vec4(ndcX, ndcY, 1.0f, 1.0f);
			if (nearPoint.w != 0.0f && farPoint.w != 0.0f)
			{
				const glm::mat4 inverseWorld = glm::inverse(world);
				const glm::vec3 origin = glm::vec3(inverseWorld * (nearPoint / nearPoint.w));
				const glm::vec3 direction = glm::vec3(inverseWorld * (farPoint / farPoint.w)) - origin;
				if (std::abs(direction.z) > 1e-8f)
				{
					const float t = -origin.z / direction.z;
					const glm::vec2 local = glm::vec2(origin) + glm::vec2(direction) * t;
					cell = glm::ivec2(glm::floor(local / cellSize));
					onPlane = true;
				}
			}
		}

		Tilemap::CellRect visible;
		if (!Tilemap::ComputeVisibleCells(camera.GetViewProjection(), world, cellSize, visible))
			visible = { cell.x - 64, cell.y - 64, 129, 129 };
		m_TilePalettePanel->OnSceneMouse(onPlane, cell, visible, down);
		return true;
	}

	void EditorLayer::CreateDroppedSprite(AssetHandle handle, AssetType type)
	{
		std::string name = "Sprite";
		if (Ref<EditorAssetManager> editorAssetManager = Project::GetEditorAssetManager())
		{
			const AssetMetadata metadata = editorAssetManager->GetMetadata(handle);
			if (metadata.IsValid() && !metadata.FilePath.empty())
				name = metadata.FilePath.stem().string();
		}
		Entity entity = m_ActiveScene->CreateEntity(name);
		auto& sprite = entity.AddComponent<SpriteRendererComponent>();
		// After AddComponent: the renderer's entt group reorders TransformComponents when a sprite is added.
		auto& transform = entity.GetComponent<TransformComponent>();
		if (type == AssetType::SpriteSheet)
			sprite.Sheet = handle; // sized by its frame
		else
		{
			sprite.Texture = handle;
			// The image's shape at 100 pixels per unit, the sprite sheet's default.
			if (const Ref<Texture2D> texture = AssetManager::GetAsset<Texture2D>(handle))
				transform.Scale = glm::vec3(glm::vec2(texture->GetSize()) / 100.0f, 1.0f);
		}

		// Where the mouse ray meets the z = 0 plane, where 2D lives; straight ahead when it does not.
		const glm::vec2* bounds = m_EditorViewport->GetImageBounds();
		const glm::vec2 uv = (Viewport::MousePosition() - bounds[0]) / (bounds[1] - bounds[0]);
		glm::vec3 origin, direction;
		if (GetPickRay(uv, origin, direction))
		{
			const float t = std::abs(direction.z) > 1e-6f ? -origin.z / direction.z : -1.0f;
			transform.Translation = origin + direction * (t > 0.0f ? t : 5.0f);
		}

		if (m_SceneHierarchyPanel)
			m_SceneHierarchyPanel->SetSelectedEntity(entity);
		EditorStack::Get().MarkSceneEdited("Create Sprite");
	}

	void EditorLayer::AcceptTextureLibraryMaterial(Entity entity, std::optional<uint32_t> slot)
	{
		if (!entity || !entity.HasComponent<StaticMeshComponent>())
			return;
		const auto request = TextureLibrary::AcceptMaterialDrop();
		if (!request)
			return;
		auto textureLibrary = m_PanelManager->GetPanel<TextureLibraryPanel>("TextureLibraryPanel");
		const Ref<Scene> scene = m_ActiveScene;
		const UUID id = entity.GetUUID();
		const AssetHandle mesh = entity.GetComponent<StaticMeshComponent>().StaticMesh;
		textureLibrary->StartDownload(*request, [this, scene, id, mesh, slot](AssetHandle material) {
			if (m_SceneState != SceneState::Edit || m_ActiveScene != scene)
				return;
			Entity target = scene->TryGetEntityWithUUID(id);
			if (!target || !target.HasComponent<StaticMeshComponent>())
				return;
			auto& component = target.GetComponent<StaticMeshComponent>();
			if (component.StaticMesh == mesh && SceneHierarchyPanel::ApplyMaterial(component, material, slot))
				EditorStack::Get().MarkEntitiesEdited({ id }, "Apply texture library material");
		});
	}

	bool EditorLayer::RequestGPUPick()
	{
		if (!m_ActiveScene || !m_EditorViewport)
			return false;
		Ref<SceneRenderer> renderer = m_EditorViewport->GetSceneRenderer();
		if (!renderer || !renderer->GetOptions().EnableGPUPicking)
			return false;
		const glm::vec2* bounds = m_EditorViewport->GetImageBounds();
		const glm::vec2 size = bounds[1] - bounds[0];
		if (size.x <= 1.0f || size.y <= 1.0f)
			return false;
		const glm::vec2 uv = (Viewport::MousePosition() - bounds[0]) / size;
		if (uv.x < 0.0f || uv.y < 0.0f || uv.x >= 1.0f || uv.y >= 1.0f)
			return false;
		// What the ID buffer does not hold (sprites, icons, glass) keeps the CPU ray, taken now with this click's camera.
		m_PickFallback = CastPick(uv);
		GetPickRay(uv, m_PickRayOrigin, m_PickRayDirection);
		m_PendingPick = renderer->RequestPick(uv);
		return m_PendingPick != nullptr;
	}

	void EditorLayer::ApplyGPUPick()
	{
		if (!m_PendingPick || !m_PendingPick->Done)
			return;
		const uint32_t id = m_PendingPick->ObjectID;
		m_PendingPick.reset();
		Entity picked = m_PickFallback;
		m_PickFallback = {};
		Ref<SceneRenderer> renderer = m_EditorViewport ? m_EditorViewport->GetSceneRenderer() : nullptr;
		if (id && renderer && m_ActiveScene)
		{
			UUID pickedID = renderer->FindPickedEntity(id);
			if (const UUID owner = m_ActiveScene->FindTerrainChunkOwner(pickedID))
				pickedID = owner;
			if (Entity entity = m_ActiveScene->TryGetEntityWithUUID(pickedID))
			{
				// The ID buffer sees through what it does not hold, so that stays picked when the ray meets it first.
				float fallbackDistance = 0.0f, meshDistance = 0.0f;
				const bool inFront = picked && picked.GetScene() == m_ActiveScene.Raw() && !IsInObjectIDBuffer(picked)
					&& RayIntersectsEntity(picked, m_PickRayOrigin, m_PickRayDirection, fallbackDistance)
					&& (RayIntersectsEntity(entity, m_PickRayOrigin, m_PickRayDirection, meshDistance), fallbackDistance < meshDistance);
				if (!inFront)
					picked = entity;
			}
		}
		if (m_SceneHierarchyPanel && (!picked || picked.GetScene() == m_ActiveScene.Raw()))
			m_SceneHierarchyPanel->SetSelectedEntity(picked);
	}

	bool EditorLayer::IsInObjectIDBuffer(Entity entity) const
	{
		if (entity.HasComponent<TerrainComponent>())
			return true;
		if (!entity.HasComponent<StaticMeshComponent>())
			return false;
		const auto& component = entity.GetComponent<StaticMeshComponent>();
		Ref<StaticMesh> staticMesh = StaticMesh::GetOrCreateRuntime(component.StaticMesh);
		Ref<MeshSource> meshSource = staticMesh ? AssetManager::GetAsset<MeshSource>(staticMesh->GetMeshSource()) : nullptr;
		if (!meshSource)
			return false;
		for (uint32_t index : staticMesh->GetSubmeshes())
		{
			const uint32_t slot = meshSource->GetSubmeshes()[index].MaterialIndex;
			const AssetHandle handle = ResolveStaticMeshMaterialHandle(component.MaterialTable, staticMesh, meshSource, slot);
			Ref<MaterialAsset> material = handle ? AssetManager::GetAsset<MaterialAsset>(handle) : nullptr;
			if (material && material->IsTransparent())
				return false;
		}
		return true;
	}

	// The Scene View's ray through uv (0..1 across the rendered image, from its top left).
	bool EditorLayer::GetPickRay(glm::vec2 uv, glm::vec3& outOrigin, glm::vec3& outDirection)
	{
		const float ndcX = uv.x * 2.0f - 1.0f;
		const float ndcY = 1.0f - uv.y * 2.0f;

		glm::mat4 cameraView, cameraProjection;
		GetViewportCameraMatrices(cameraView, cameraProjection);
		glm::mat4 inverseViewProjection = glm::inverse(cameraProjection * cameraView);
		glm::vec4 nearPoint = inverseViewProjection * glm::vec4(ndcX, ndcY, 0.0f, 1.0f);
		glm::vec4 farPoint = inverseViewProjection * glm::vec4(ndcX, ndcY, 1.0f, 1.0f);
		if (nearPoint.w == 0.0f || farPoint.w == 0.0f)
			return false;

		nearPoint /= nearPoint.w;
		farPoint /= farPoint.w;

		outOrigin = glm::vec3(nearPoint);
		const glm::vec3 rayVector = glm::vec3(farPoint - nearPoint);
		if (glm::dot(rayVector, rayVector) <= std::numeric_limits<float>::epsilon())
			return false;
		outDirection = glm::normalize(rayVector);
		return true;
	}

	Entity EditorLayer::CastMousePick()
	{
		if (!m_ActiveScene || !m_EditorViewport)
			return {};

		// uv has to be derived from the rendered image, not the panel: when the render aspect
		// differs from the panel's the image is letterboxed, so panel-relative coordinates are
		// offset by the bars and the picked ray misses what the cursor is actually over. Clicks
		// that land on a bar fall outside the image and correctly pick nothing.
		const glm::vec2* viewportBounds = m_EditorViewport->GetImageBounds();
		const glm::vec2 size = viewportBounds[1] - viewportBounds[0];
		if (size.x <= 1.0f || size.y <= 1.0f)
			return {};

		const glm::vec2 uv = (Viewport::MousePosition() - viewportBounds[0]) / size;
		if (uv.x < 0.0f || uv.y < 0.0f || uv.x > 1.0f || uv.y > 1.0f)
			return {};
		return CastPick(uv);
	}

	Entity EditorLayer::CastPick(glm::vec2 uv)
	{
		glm::vec3 rayOrigin, rayDirection;
		if (!m_ActiveScene || !GetPickRay(uv, rayOrigin, rayDirection))
			return {};

		Entity closestEntity = {};
		float closestDistance = std::numeric_limits<float>::max();

		const auto is2DRenderer = [](Entity entity)
		{
			return entity.HasComponent<SpriteRendererComponent>() || entity.HasComponent<CircleRendererComponent>() || entity.HasComponent<TextComponent>()
				|| entity.HasComponent<TilemapComponent>();
		};

		auto view = m_ActiveScene->GetAllEntitiesWith<TransformComponent>();
		for (auto entityID : view)
		{
			Entity entity(entityID, m_ActiveScene.Raw());
			float distance = 0.0f;
			if (!RayIntersectsEntity(entity, rayOrigin, rayDirection, distance))
				continue;

			// Overlapping 2D renderers: the one drawn last (the sorting layer and order, then depth) is on top.
			bool wins = distance < closestDistance;
			if (closestEntity && is2DRenderer(entity) && is2DRenderer(closestEntity))
			{
				const int64_t order = m_ActiveScene->GetDrawOrder(entity);
				const int64_t closestOrder = m_ActiveScene->GetDrawOrder(closestEntity);
				if (order != closestOrder)
					wins = order > closestOrder;
			}
			if (wins)
			{
				closestDistance = distance;
				closestEntity = entity;
			}
		}

		return closestEntity;
	}

	bool EditorLayer::RayIntersectsEntity(Entity entity, const glm::vec3& rayOrigin, const glm::vec3& rayDirection, float& outDistance) const
	{
		outDistance = std::numeric_limits<float>::max();
		if (!entity || !entity.HasComponent<TransformComponent>())
			return false;

		// World transform: most scene entities are parented, and the local transform would test
		// their bounds at the wrong place.
		const glm::mat4 worldTransform = entity.GetScene()->GetWorldSpaceTransformMatrix(entity);
		bool hit = false;

		auto testAABB = [&](const AABB& localAABB, const glm::mat4& localTransform = glm::mat4(1.0f))
			{
				const glm::mat4 inverseTransform = glm::inverse(worldTransform * localTransform);
				const glm::vec3 localOrigin = glm::vec3(inverseTransform * glm::vec4(rayOrigin, 1.0f));
				const glm::vec3 localDirectionVector = glm::vec3(inverseTransform * glm::vec4(rayDirection, 0.0f));
				if (glm::dot(localDirectionVector, localDirectionVector) <= std::numeric_limits<float>::epsilon())
					return;
				const glm::vec3 localDirection = glm::normalize(localDirectionVector);

				Ray localRay(localOrigin, localDirection);
				float t = 0.0f;
				if (!localRay.IntersectsAABB(localAABB, t) || t < 0.0f)
					return;

				// t is in this entity's local units, so it cannot be compared across entities with
				// different scales (a large ground plane would always win). Measure in world space.
				const glm::vec3 worldHit = glm::vec3(worldTransform * localTransform * glm::vec4(localOrigin + localDirection * t, 1.0f));
				const float worldDistance = glm::dot(worldHit - rayOrigin, rayDirection);
				if (worldDistance >= 0.0f && worldDistance < outDistance)
				{
					outDistance = worldDistance;
					hit = true;
				}
			};

		if (entity.HasComponent<StaticMeshComponent>())
		{
			const auto& staticMeshComponent = entity.GetComponent<StaticMeshComponent>();
			Ref<StaticMesh> staticMesh = StaticMesh::GetOrCreateRuntime(staticMeshComponent.StaticMesh);
			if (staticMesh)
			{
				Ref<MeshSource> meshSource = AssetManager::GetAsset<MeshSource>(staticMesh->GetMeshSource());
				if (meshSource)
					testAABB(meshSource->GetBoundingBox());
			}
		}

		if (entity.HasComponent<BoxCollider2DComponent>())
		{
			const auto& collider = entity.GetComponent<BoxCollider2DComponent>();
			const glm::vec3 extents = glm::vec3(collider.Size, 0.05f);
			const glm::vec3 center = glm::vec3(collider.Offset, 0.0f);
			testAABB(AABB(center - extents, center + extents));
		}

		if (entity.HasComponent<CircleCollider2DComponent>())
		{
			const auto& collider = entity.GetComponent<CircleCollider2DComponent>();
			const glm::vec3 extents = glm::vec3(collider.Radius, collider.Radius, 0.05f);
			const glm::vec3 center = glm::vec3(collider.Offset, 0.0f);
			testAABB(AABB(center - extents, center + extents));
		}

		const bool shouldUseIconSelection = entity.HasComponent<CameraComponent>() ||
			entity.HasComponent<AudioSourceComponent>() ||
			entity.HasComponent<AudioListenerComponent>() ||
			entity.HasComponent<DirectionalLightComponent>() ||
			entity.HasComponent<PointLightComponent>() ||
			entity.HasComponent<SpotLightComponent>() ||
			entity.HasComponent<AreaLightComponent>();

		if (!hit && shouldUseIconSelection)
		{
			const glm::vec3 center = glm::vec3(worldTransform[3]);
			const float radius = 0.35f;
			const glm::vec3 toCenter = rayOrigin - center;
			const float b = glm::dot(toCenter, rayDirection);
			const float c = glm::dot(toCenter, toCenter) - radius * radius;
			const float discriminant = b * b - c;
			if (discriminant >= 0.0f)
			{
				const float t = -b - std::sqrt(discriminant);
				if (t >= 0.0f && t < outDistance)
				{
					outDistance = t;
					hit = true;
				}
			}
		}

		// 2D renderers: a sprite is the unit quad and a circle the unit-diameter disc on the entity's local
		// z = 0 plane, so a click on one picks it even though it has no mesh bounds.
		const bool isSprite = entity.HasComponent<SpriteRendererComponent>();
		if (isSprite || entity.HasComponent<CircleRendererComponent>())
		{
			const glm::mat4 quad = isSprite ? Scene::GetSpriteQuadTransform(worldTransform, entity.GetComponent<SpriteRendererComponent>()) : worldTransform;
			const glm::mat4 inverseTransform = glm::inverse(quad);
			const glm::vec3 localOrigin = glm::vec3(inverseTransform * glm::vec4(rayOrigin, 1.0f));
			const glm::vec3 localDirection = glm::vec3(inverseTransform * glm::vec4(rayDirection, 0.0f));
			if (std::abs(localDirection.z) > std::numeric_limits<float>::epsilon())
			{
				const glm::vec3 local = localOrigin + localDirection * (-localOrigin.z / localDirection.z);
				const bool inside = isSprite ? (std::abs(local.x) <= 0.5f && std::abs(local.y) <= 0.5f)
					: glm::length(glm::vec2(local)) <= 0.5f;
				const glm::vec3 worldHit = glm::vec3(quad * glm::vec4(local, 1.0f));
				const float worldDistance = glm::dot(worldHit - rayOrigin, rayDirection);
				if (inside && worldDistance >= 0.0f && worldDistance < outDistance)
				{
					outDistance = worldDistance;
					hit = true;
				}
			}
		}

		if (entity.HasComponent<TilemapComponent>())
		{
			const auto& tilemap = entity.GetComponent<TilemapComponent>();
			const glm::mat4 inverseTransform = glm::inverse(worldTransform);
			const glm::vec3 localOrigin = glm::vec3(inverseTransform * glm::vec4(rayOrigin, 1.0f));
			const glm::vec3 localDirection = glm::vec3(inverseTransform * glm::vec4(rayDirection, 0.0f));
			if (tilemap.Enabled && tilemap.CellSize.x > 0.0f && tilemap.CellSize.y > 0.0f && std::abs(localDirection.z) > std::numeric_limits<float>::epsilon())
			{
				const glm::vec3 local = localOrigin + localDirection * (-localOrigin.z / localDirection.z);
				const glm::ivec2 cell = glm::ivec2(glm::floor(glm::vec2(local) / tilemap.CellSize));
				const bool painted = std::any_of(tilemap.Layers.begin(), tilemap.Layers.end(),
					[&cell](const TilemapLayer& layer) { return layer.Visible && Tilemap::GetTile(layer, cell.x, cell.y) >= 0; });
				const float worldDistance = glm::dot(glm::vec3(worldTransform * glm::vec4(local, 1.0f)) - rayOrigin, rayDirection);
				if (painted && worldDistance >= 0.0f && worldDistance < outDistance)
				{
					outDistance = worldDistance;
					hit = true;
				}
			}
		}

		return hit;
	}

	bool EditorLayer::OnTitleBarHitTest(WindowTitleBarHitTestEvent& e)
	{
		const float x = (float)e.GetX();
		const float y = (float)e.GetY();

		const bool inTransport = x >= m_TitleBarTransportRectMin.x && x <= m_TitleBarTransportRectMax.x
			&& y >= m_TitleBarTransportRectMin.y && y <= m_TitleBarTransportRectMax.y;

		// An open menu's dropdown starts inside the tall titlebar; while any popup is open the
		// titlebar must not claim the click, or the top items of the dropdown start a window drag.
		const bool popupOpen = ImGui::GetCurrentContext() && ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup);

		const bool inDragZone = !inTransport && !popupOpen
			&& x >= m_TitleBarDragRectMin.x && x <= m_TitleBarDragRectMax.x
			&& y >= m_TitleBarDragRectMin.y && y <= m_TitleBarDragRectMax.y;

		if (inDragZone)
			e.SetHit(true);

		return inDragZone;
	}

	void EditorLayer::OnOverlayRender()
	{
		Ref<Framebuffer> overlayTarget = m_Framebuffer;
		if (m_SceneRenderer && m_SceneRenderer->GetExternalCompositeFramebuffer())
			overlayTarget = m_SceneRenderer->GetExternalCompositeFramebuffer();

		if (overlayTarget)
			m_Renderer2D->SetTargetFramebuffer(overlayTarget);

		EditorCamera& viewportCamera = m_EditorViewport->GetCamera();
		const glm::mat4 overlayView = viewportCamera.GetViewMatrix();
		m_Renderer2D->BeginScene(viewportCamera.GetViewProjection(), overlayView);

		if (m_TilePalettePanel && m_SceneState == SceneState::Edit && m_TilePalettePanel->IsPainting())
			m_TilePalettePanel->DrawOverlay(*m_Renderer2D, m_ActiveScene->GetWorldSpaceTransformMatrix(m_TilePalettePanel->GetTarget()));

		DrawTerrainBrush();
		DrawEnvironmentBrush();

		if (m_ShowTileGrid2D && viewportCamera.Is2DMode() && m_SceneState == SceneState::Edit)
		{
			// The view is orthographic and looks down Z, so the visible rectangle is the unprojected NDC square.
			const glm::mat4 inverseViewProj = glm::inverse(viewportCamera.GetViewProjection());
			const glm::vec4 gridColor = { 1.0f, 1.0f, 1.0f, 0.18f };
			for (auto entity : m_ActiveScene->GetAllEntitiesWith<TransformComponent, TilemapComponent>())
			{
				Entity tilemap = { entity, m_ActiveScene.Raw() };
				const glm::vec2 cell = tilemap.GetComponent<TilemapComponent>().CellSize;
				if (cell.x <= 0.0f || cell.y <= 0.0f)
					continue;
				const glm::mat4 world = m_ActiveScene->GetWorldSpaceTransformMatrix(tilemap);
				const glm::mat4 toLocal = glm::inverse(world);
				glm::vec2 lo(FLT_MAX), hi(-FLT_MAX);
				for (const glm::vec2 corner : { glm::vec2(-1, -1), glm::vec2(1, -1), glm::vec2(1, 1), glm::vec2(-1, 1) })
				{
					glm::vec4 p = inverseViewProj * glm::vec4(corner, 0.0f, 1.0f);
					p = toLocal * glm::vec4(glm::vec3(p) / p.w, 1.0f);
					lo = glm::min(lo, glm::vec2(p));
					hi = glm::max(hi, glm::vec2(p));
				}
				const int x0 = (int)std::floor(lo.x / cell.x), x1 = (int)std::ceil(hi.x / cell.x);
				const int y0 = (int)std::floor(lo.y / cell.y), y1 = (int)std::ceil(hi.y / cell.y);
				if (x1 - x0 > 400 || y1 - y0 > 400) // zoomed out so far the lines would be a solid wash
					continue;
				auto point = [&](float x, float y) { return glm::vec3(world * glm::vec4(x, y, 0.0005f, 1.0f)); };
				for (int x = x0; x <= x1; x++)
					m_Renderer2D->DrawLine(point(x * cell.x, y0 * cell.y), point(x * cell.x, y1 * cell.y), gridColor);
				for (int y = y0; y <= y1; y++)
					m_Renderer2D->DrawLine(point(x0 * cell.x, y * cell.y), point(x1 * cell.x, y * cell.y), gridColor);
			}
		}

		if (m_ShowPhysicsColliders || m_Collider2DTool.IsEditing())
		{
			const auto& colliderOptions = m_SceneRenderer->GetOptions();
			const bool onTop = colliderOptions.ShowPhysicsCollidersOnTop;
			const glm::vec4 color = colliderOptions.SimplePhysicsCollidersColor;
			auto shouldDrawCollider = [&](entt::entity entityID)
			{
				return (m_ShowPhysicsColliders && colliderOptions.PhysicsColliderMode == SceneRendererOptions::PhysicsColliderView::All)
					|| (m_SceneHierarchyPanel && m_SceneHierarchyPanel->GetSelectedEntity() == Entity(entityID, m_ActiveScene.Raw()));
			};
			// Box Colliders
			{
				auto view = m_ActiveScene->GetAllEntitiesWith<TransformComponent, BoxCollider2DComponent>();
				for (auto entity : view)
				{
					if (!shouldDrawCollider(entity))
						continue;
					auto [tc, bc2d] = view.get<TransformComponent, BoxCollider2DComponent>(entity);

					glm::vec3 scale = tc.Scale * glm::vec3(bc2d.Size * 2.0f, 1.0f);

					glm::mat4 transform = glm::translate(glm::mat4(1.0f), tc.Translation)
						* glm::rotate(glm::mat4(1.0f), tc.GetRotationEuler().z, glm::vec3(0.0f, 0.0f, 1.0f))
						* glm::translate(glm::mat4(1.0f), glm::vec3(bc2d.Offset, 0.001f))
						* glm::scale(glm::mat4(1.0f), scale);

					glm::vec4 corners[4] = {
						{-0.5f, -0.5f, 0.0f, 1.0f}, { 0.5f, -0.5f, 0.0f, 1.0f},
						{ 0.5f,  0.5f, 0.0f, 1.0f}, {-0.5f,  0.5f, 0.0f, 1.0f}
					};
					for (int i = 0; i < 4; i++)
					{
						glm::vec3 p0 = transform * corners[i];
						glm::vec3 p1 = transform * corners[(i + 1) % 4];
						m_Renderer2D->DrawLine(p0, p1, color, onTop);
					}
				}
			}

			// Circle Colliders
			{
				auto view = m_ActiveScene->GetAllEntitiesWith<TransformComponent, CircleCollider2DComponent>();
				for (auto entity : view)
				{
					if (!shouldDrawCollider(entity))
						continue;
					auto [tc, cc2d] = view.get<TransformComponent, CircleCollider2DComponent>(entity);

					// Box2D rotates the local offset and uses X scale for a circle's radius.
					// DrawCircle's unit geometry already has radius one.
					const float radius = tc.Scale.x * cc2d.Radius;
					glm::mat4 transform = glm::translate(glm::mat4(1.0f), tc.Translation)
						* glm::rotate(glm::mat4(1.0f), tc.GetRotationEuler().z, glm::vec3(0.0f, 0.0f, 1.0f))
						* glm::translate(glm::mat4(1.0f), glm::vec3(cc2d.Offset, 0.001f))
						* glm::scale(glm::mat4(1.0f), glm::vec3(radius));

					m_Renderer2D->DrawCircle(transform, color, onTop);
				}
			}

			// Polygon, capsule and edge colliders and joints follow Box2D's rules too: the body's translation and Z
			// rotation, an unscaled offset, geometry scaled by the entity's X/Y scale.
			constexpr float kOverlayDepth = 0.001f;
			constexpr int kCapSegments = 10;
			const auto bodyTransform = [](const TransformComponent& tc)
			{
				return glm::translate(glm::mat4(1.0f), tc.Translation)
					* glm::rotate(glm::mat4(1.0f), tc.GetRotationEuler().z, glm::vec3(0.0f, 0.0f, 1.0f));
			};
			const auto drawOutline = [&](const glm::mat4& body, const std::vector<glm::vec2>& points, bool loop)
			{
				const size_t segments = loop ? points.size() : (points.empty() ? 0 : points.size() - 1);
				for (size_t i = 0; i < segments; i++)
				{
					const glm::vec2& a = points[i];
					const glm::vec2& b = points[(i + 1) % points.size()];
					m_Renderer2D->DrawLine(glm::vec3(body * glm::vec4(a, kOverlayDepth, 1.0f)), glm::vec3(body * glm::vec4(b, kOverlayDepth, 1.0f)), color, onTop);
				}
			};

			for (auto entity : m_ActiveScene->GetAllEntitiesWith<TransformComponent, PolygonCollider2DComponent>())
			{
				if (!shouldDrawCollider(entity))
					continue;
				auto [tc, collider] = m_ActiveScene->GetAllEntitiesWith<TransformComponent, PolygonCollider2DComponent>().get<TransformComponent, PolygonCollider2DComponent>(entity);
				std::vector<glm::vec2> points;
				for (const glm::vec2& point : collider.Points)
					points.push_back(point * glm::vec2(std::abs(tc.Scale.x), std::abs(tc.Scale.y)) + collider.Offset);
				drawOutline(bodyTransform(tc), points, true);
			}

			for (auto entity : m_ActiveScene->GetAllEntitiesWith<TransformComponent, EdgeCollider2DComponent>())
			{
				if (!shouldDrawCollider(entity))
					continue;
				auto [tc, collider] = m_ActiveScene->GetAllEntitiesWith<TransformComponent, EdgeCollider2DComponent>().get<TransformComponent, EdgeCollider2DComponent>(entity);
				std::vector<glm::vec2> points;
				for (const glm::vec2& point : collider.Points)
					points.push_back(point * glm::vec2(std::abs(tc.Scale.x), std::abs(tc.Scale.y)) + collider.Offset);
				drawOutline(bodyTransform(tc), points, collider.Loop && points.size() >= 3);
			}

			for (auto entity : m_ActiveScene->GetAllEntitiesWith<TransformComponent, CapsuleCollider2DComponent>())
			{
				if (!shouldDrawCollider(entity))
					continue;
				auto [tc, collider] = m_ActiveScene->GetAllEntitiesWith<TransformComponent, CapsuleCollider2DComponent>().get<TransformComponent, CapsuleCollider2DComponent>(entity);
				const bool vertical = collider.CapsuleDirection == CapsuleCollider2DComponent::Direction::Vertical;
				const float radius = (vertical ? std::abs(tc.Scale.x) : std::abs(tc.Scale.y)) * collider.Radius;
				const float height = std::max((vertical ? std::abs(tc.Scale.y) : std::abs(tc.Scale.x)) * collider.Height, 2.0f * radius);
				const float straight = height * 0.5f - radius;
				// Half a circle at each end, counter-clockwise around the capsule.
				std::vector<glm::vec2> points;
				for (int end = 0; end < 2; end++)
				{
					const float sign = end == 0 ? 1.0f : -1.0f;
					for (int step = 0; step <= kCapSegments; step++)
					{
						// end 0 is the +axis cap (angles 0..pi about its centre), end 1 the -axis cap (pi..2pi).
						const float angle = glm::pi<float>() * (static_cast<float>(step) / kCapSegments) + (end == 0 ? 0.0f : glm::pi<float>());
						const glm::vec2 local = glm::vec2(std::cos(angle) * radius, std::sin(angle) * radius + sign * straight);
						// The cap geometry is built for a vertical capsule (axis = Y); a horizontal one swaps X and Y.
						points.push_back(collider.Offset + (vertical ? local : glm::vec2(local.y, local.x)));
					}
				}
				drawOutline(bodyTransform(tc), points, true);
			}

			for (auto entity : m_ActiveScene->GetAllEntitiesWith<TransformComponent, Joint2DComponent>())
			{
				if (!shouldDrawCollider(entity))
					continue;
				auto [tc, joint] = m_ActiveScene->GetAllEntitiesWith<TransformComponent, Joint2DComponent>().get<TransformComponent, Joint2DComponent>(entity);
				if (!joint.Enabled)
					continue;
				// From this body's anchor to the connected anchor (the connected body's origin for a hinge, slider
				// or weld), or the world point it is pinned to.
				const glm::vec3 anchor = glm::vec3(bodyTransform(tc) * glm::vec4(joint.Anchor, kOverlayDepth, 1.0f));
				glm::vec3 other = glm::vec3(joint.ConnectedAnchor, kOverlayDepth);
				if (const Entity connected = m_ActiveScene->TryGetEntityWithUUID(joint.ConnectedEntity); connected && connected.HasComponent<TransformComponent>())
				{
					const glm::mat4 connectedBody = bodyTransform(connected.GetComponent<TransformComponent>());
					other = glm::vec3(connectedBody * glm::vec4(joint.JointType == Joint2DComponent::Type::Distance ? joint.ConnectedAnchor : glm::vec2(0.0f), kOverlayDepth, 1.0f));
				}
				else if (joint.JointType != Joint2DComponent::Type::Distance)
					other = anchor;
				m_Renderer2D->DrawLine(anchor, other, color, onTop);
				m_Renderer2D->DrawLine(anchor - glm::vec3(0.1f, 0.0f, 0.0f), anchor + glm::vec3(0.1f, 0.0f, 0.0f), color, onTop);
				m_Renderer2D->DrawLine(anchor - glm::vec3(0.0f, 0.1f, 0.0f), anchor + glm::vec3(0.0f, 0.1f, 0.0f), color, onTop);
			}

			// 3D joints: a cross at the anchor, a line to what it is joined to, and the hinge or slider axis.
			for (auto handle : m_ActiveScene->GetAllEntitiesWith<TransformComponent, JointComponent>())
			{
				if (!shouldDrawCollider(handle))
					continue;
				const Entity entity{ handle, m_ActiveScene.Raw() };
				const JointComponent& joint = entity.GetComponent<JointComponent>();
				if (!joint.Enabled)
					continue;
				const TransformComponent transform = m_ActiveScene->GetWorldSpaceTransform(entity);
				const glm::vec3 anchor = transform.Translation + transform.GetRotation() * (joint.Anchor * glm::abs(transform.Scale));
				for (int axis = 0; axis < 3; axis++)
				{
					glm::vec3 half(0.0f);
					half[axis] = 0.1f;
					m_Renderer2D->DrawLine(anchor - half, anchor + half, color, onTop);
				}

				const bool isLength = joint.JointType == JointComponent::Type::Spring || joint.JointType == JointComponent::Type::Distance;
				if (const Entity connected = m_ActiveScene->TryGetEntityWithUUID(joint.ConnectedEntity); connected && connected.HasComponent<TransformComponent>())
				{
					const TransformComponent other = m_ActiveScene->GetWorldSpaceTransform(connected);
					m_Renderer2D->DrawLine(anchor, isLength ? other.Translation + other.GetRotation() * (joint.ConnectedAnchor * glm::abs(other.Scale)) : other.Translation, color, onTop);
				}
				else if (isLength)
					m_Renderer2D->DrawLine(anchor, joint.ConnectedAnchor, color, onTop);

				if ((joint.JointType == JointComponent::Type::Hinge || joint.JointType == JointComponent::Type::Slider) && glm::length(joint.Axis) > 1.0e-4f)
				{
					const glm::vec3 direction = transform.GetRotation() * glm::normalize(joint.Axis);
					m_Renderer2D->DrawLine(anchor - direction * 0.5f, anchor + direction * 0.5f, color, onTop);
				}
			}

		}

		Entity selectedEntity = {};
		if (m_SceneHierarchyPanel)
			selectedEntity = m_SceneHierarchyPanel->GetSelectedEntity();

		if (selectedEntity)
		{
			const glm::mat4 worldTransform = m_ActiveScene->GetWorldSpaceTransformMatrix(selectedEntity);

			// Where the selected particle system releases from, as Particles::Spawn reads the shape.
			if (m_SceneState == SceneState::Edit && selectedEntity.HasComponent<ParticleSystemComponent>())
			{
				const Particles::Settings& s = selectedEntity.GetComponent<ParticleSystemComponent>().Settings;
				const bool planar = s.Mode == Particles::RenderMode::Sprite2D;
				const glm::vec4 color(0.4f, 0.75f, 1.0f, 1.0f);
				const glm::vec3 x(1.0f, 0.0f, 0.0f), y(0.0f, 1.0f, 0.0f), z(0.0f, 0.0f, 1.0f);
				const auto line = [&](const glm::vec3& a, const glm::vec3& b)
					{
						m_Renderer2D->DrawLine(glm::vec3(worldTransform * glm::vec4(a, 1.0f)), glm::vec3(worldTransform * glm::vec4(b, 1.0f)), color, true);
					};
				const auto circle = [&](const glm::vec3& centre, const glm::vec3& a, const glm::vec3& b, float radius)
					{
						constexpr int kSegments = 32;
						glm::vec3 previous = centre + a * radius;
						for (int i = 1; i <= kSegments; i++)
						{
							const float angle = glm::two_pi<float>() * static_cast<float>(i) / kSegments;
							const glm::vec3 next = centre + (a * std::cos(angle) + b * std::sin(angle)) * radius;
							line(previous, next);
							previous = next;
						}
					};
				switch (s.EmitShape)
				{
					case Particles::Shape::Cone:
					{
						// One unit of each direction a particle can leave in.
						const float angle = glm::radians(std::clamp(s.ConeAngle, 0.0f, 180.0f));
						const float out = std::sin(angle), up = std::cos(angle);
						if (planar)
						{
							line(-x * s.Radius, x * s.Radius);
							line(-x * s.Radius, -x * s.Radius + glm::vec3(-out, up, 0.0f));
							line(x * s.Radius, x * s.Radius + glm::vec3(out, up, 0.0f));
							line(glm::vec3(0.0f), y);
						}
						else
						{
							circle(glm::vec3(0.0f), x, z, s.Radius);
							circle(y * up, x, z, s.Radius + out);
							for (const glm::vec3& side : { x, -x, z, -z })
								line(side * s.Radius, side * (s.Radius + out) + y * up);
						}
						break;
					}
					case Particles::Shape::Sphere:
					{
						circle(glm::vec3(0.0f), x, y, s.Radius);
						if (!planar)
						{
							circle(glm::vec3(0.0f), x, z, s.Radius);
							circle(glm::vec3(0.0f), y, z, s.Radius);
						}
						break;
					}
					case Particles::Shape::Box:
					{
						const glm::vec3 half = s.BoxSize * 0.5f;
						const float depth = planar ? 0.0f : half.z;
						for (const float side : { -depth, depth })
						{
							line({ -half.x, -half.y, side }, { half.x, -half.y, side });
							line({ half.x, -half.y, side }, { half.x, half.y, side });
							line({ half.x, half.y, side }, { -half.x, half.y, side });
							line({ -half.x, half.y, side }, { -half.x, -half.y, side });
						}
						for (const float cx : { -half.x, half.x })
							for (const float cy : { -half.y, half.y })
								line({ cx, cy, -depth }, { cx, cy, depth });
						break;
					}
				}
			}

			// How far the selected 3D sound carries: full volume inside the inner sphere, its range the
			// outer one, and the cone it speaks into.
			if (const auto* source = selectedEntity.TryGetComponent<AudioSourceComponent>())
			{
				if (const SoundSpatialSettings spatial = AudioSourcePlayback::GetSpatial(*source); spatial.Enabled && (source->OverrideSpatial || source->Event.IsValid()))
				{
					constexpr glm::vec4 kFullColor{ 1.0f, 0.6f, 0.2f, 1.0f }, kRangeColor{ 1.0f, 0.6f, 0.2f, 0.45f };
					const glm::vec3 position(worldTransform[3]);
					const auto sphere = [&](float radius, const glm::vec4& color)
						{
							m_Renderer2D->DrawCircle(position, glm::vec3(0.0f), radius, color);
							m_Renderer2D->DrawCircle(position, glm::vec3(glm::half_pi<float>(), 0.0f, 0.0f), radius, color);
							m_Renderer2D->DrawCircle(position, glm::vec3(0.0f, glm::half_pi<float>(), 0.0f), radius, color);
						};
					if (spatial.Attenuation != SoundAttenuation::None)
					{
						sphere(spatial.MinDistance, kFullColor);
						sphere(spatial.MaxDistance, kRangeColor);
					}
					// The frame a listener would have here: orthonormal whatever the entity's scale.
					AudioListenerState frame;
					if (spatial.ConeInnerAngle < 360.0f && AudioListener::SetTransform(frame, worldTransform))
					{
						const glm::vec3 right = glm::cross(frame.Forward, frame.Up);
						const auto cone = [&](float angle, const glm::vec4& color)
							{
								constexpr int kSegments = 32;
								const float half = glm::radians(angle * 0.5f), length = spatial.MaxDistance;
								glm::vec3 previous(0.0f);
								for (int i = 0; i <= kSegments; i++)
								{
									const float turn = glm::two_pi<float>() * static_cast<float>(i) / kSegments;
									const glm::vec3 rim = position + length * (frame.Forward * std::cos(half) + (right * std::cos(turn) + frame.Up * std::sin(turn)) * std::sin(half));
									if (i > 0)
										m_Renderer2D->DrawLine(previous, rim, color, true);
									if (i % 8 == 0)
										m_Renderer2D->DrawLine(position, rim, color, true);
									previous = rim;
								}
							};
						cone(spatial.ConeInnerAngle, kFullColor);
						if (spatial.ConeOuterAngle < 360.0f)
							cone(spatial.ConeOuterAngle, kRangeColor);
					}
				}
			}

			if (m_ShowBoundingBoxes && selectedEntity.HasComponent<StaticMeshComponent>())
			{
				const auto& smc = selectedEntity.GetComponent<StaticMeshComponent>();
				Ref<StaticMesh> staticMesh = StaticMesh::GetOrCreateRuntime(smc.StaticMesh);
				if (staticMesh)
				{
					Ref<MeshSource> meshSource = AssetManager::GetAsset<MeshSource>(staticMesh->GetMeshSource());
					if (meshSource)
					{
						const auto& submeshes = meshSource->GetSubmeshes();
						bool invalidSubmesh = false;
						for (uint32_t submeshIndex : staticMesh->GetSubmeshes())
						{
							// Mesh selections can outlive a reimport that removes submeshes.
							if (submeshIndex >= submeshes.size())
							{
								invalidSubmesh = true;
								continue;
							}
							const auto& submesh = submeshes[submeshIndex];
							m_Renderer2D->DrawAABB(submesh.BoundingBox, worldTransform * submesh.Transform,
								glm::vec4(1.0f, 0.5f, 0.0f, 1.0f), true);
						}
						if (invalidSubmesh && m_LastInvalidBoundsMesh != smc.StaticMesh)
						{
							LUX_CORE_ERROR_TAG("Editor", "Cannot draw all bounds for mesh {}: its submesh selection no longer matches the mesh source. Reimport the mesh selection.", smc.StaticMesh);
						}
						m_LastInvalidBoundsMesh = invalidSubmesh ? smc.StaticMesh : AssetHandle(0);
					}
				}
			}
		}

		if (m_ShowEntityIcons)
		{
			auto drawIconForView = [this](auto view, const Ref<Texture2D>& iconTexture)
				{
					if (!iconTexture)
						return;

					for (auto entityID : view)
					{
						const glm::mat4 transform = m_ActiveScene->GetWorldSpaceTransformMatrix({ entityID, m_ActiveScene.Raw() });
						m_Renderer2D->DrawQuadBillboard(glm::vec3(transform[3]), glm::vec2(0.35f), iconTexture, 1.0f, glm::vec4(1.0f));
					}
				};

			drawIconForView(m_ActiveScene->GetAllEntitiesWith<TransformComponent, CameraComponent>(), EditorResources::CameraIcon);
			drawIconForView(m_ActiveScene->GetAllEntitiesWith<TransformComponent, AudioSourceComponent>(), EditorResources::AudioIcon);
			drawIconForView(m_ActiveScene->GetAllEntitiesWith<TransformComponent, AudioListenerComponent>(), EditorResources::AudioListenerIcon);
			drawIconForView(m_ActiveScene->GetAllEntitiesWith<TransformComponent, DirectionalLightComponent>(), EditorResources::DirectionalLightIcon);
			drawIconForView(m_ActiveScene->GetAllEntitiesWith<TransformComponent, PointLightComponent>(), EditorResources::PointLightIcon);
			drawIconForView(m_ActiveScene->GetAllEntitiesWith<TransformComponent, SpotLightComponent>(), EditorResources::SpotLightIcon);
			drawIconForView(m_ActiveScene->GetAllEntitiesWith<TransformComponent, AreaLightComponent>(), EditorResources::PointLightIcon);
			drawIconForView(m_ActiveScene->GetAllEntitiesWith<TransformComponent, ReflectionProbeComponent>(), EditorResources::SkyLightIcon);
			drawIconForView(m_ActiveScene->GetAllEntitiesWith<TransformComponent, DecalComponent>(), EditorResources::SpriteIcon);
			drawIconForView(m_ActiveScene->GetAllEntitiesWith<TransformComponent, VolumetricCloudComponent>(), EditorResources::SkyLightIcon);

			// The boxes of selected probes and decals (their size; a decal also shows where it projects).
			{
				const auto drawBox = [this](const glm::mat4& transform, const glm::vec3& size, const glm::vec4& color)
				{
					glm::vec3 corners[8];
					for (uint32_t i = 0; i < 8; i++)
						corners[i] = glm::vec3(transform * glm::vec4(size * glm::vec3(i & 1 ? 0.5f : -0.5f, i & 2 ? 0.5f : -0.5f, i & 4 ? 0.5f : -0.5f), 1.0f));
					for (uint32_t i = 0; i < 8; i++)
					{
						for (uint32_t bit = 1; bit < 8; bit <<= 1)
						{
							if (!(i & bit))
								m_Renderer2D->DrawLine(corners[i], corners[i | bit], color);
						}
					}
				};
				for (const UUID id : SelectionManager::GetSelections(SelectionContext::Scene))
				{
					Entity entity = m_ActiveScene->TryGetEntityWithUUID(id);
					if (!entity)
						continue;
					const glm::mat4 transform = m_ActiveScene->GetWorldSpaceTransformMatrix(entity);
					if (entity.HasComponent<ReflectionProbeComponent>())
					{
						glm::vec3 scale;
						drawBox(RigidTransform(transform, scale), entity.GetComponent<ReflectionProbeComponent>().Size, { 0.4f, 0.8f, 1.0f, 1.0f });
					}
					if (entity.HasComponent<VolumetricCloudComponent>())
					{
						// The bounds and three rings per ellipsoid.
						const CloudShapeParams& shape = entity.GetComponent<VolumetricCloudComponent>().Shape;
						drawBox(transform, glm::max(shape.Extents, glm::vec3(0.1f)) * 2.0f, { 0.8f, 0.85f, 1.0f, 1.0f });
						constexpr uint32_t segments = 16;
						for (const CloudEllipsoid& ellipsoid : GenerateCloudShape(shape))
						{
							for (int axis = 0; axis < 3; axis++)
							{
								glm::vec3 previous{};
								for (uint32_t i = 0; i <= segments; i++)
								{
									const float angle = glm::two_pi<float>() * static_cast<float>(i) / static_cast<float>(segments);
									glm::vec3 offset{ 0.0f };
									offset[axis] = std::cos(angle);
									offset[(axis + 1) % 3] = std::sin(angle);
									const glm::vec3 point = glm::vec3(transform * glm::vec4(ellipsoid.Center + offset * ellipsoid.Radii, 1.0f));
									if (i > 0)
										m_Renderer2D->DrawLine(previous, point, { 0.55f, 0.65f, 0.9f, 0.6f });
									previous = point;
								}
							}
						}
					}
					if (entity.HasComponent<DecalComponent>())
					{
						const glm::vec3 size = entity.GetComponent<DecalComponent>().Size;
						drawBox(transform, size, { 1.0f, 0.5f, 0.9f, 1.0f });
						const glm::vec3 center = glm::vec3(transform[3]);
						m_Renderer2D->DrawLine(center, glm::vec3(transform * glm::vec4(0.0f, 0.0f, -0.5f * size.z, 1.0f)), { 1.0f, 0.5f, 0.9f, 1.0f });
					}
				}
			}

			// Area lights also show their emitting shape; flat ones a short line along the direction they face.
			constexpr glm::vec4 k_AreaLightOutlineColor = { 1.0f, 0.85f, 0.4f, 1.0f };
			constexpr uint32_t k_AreaLightCircleSegments = 32;
			auto drawEllipse = [this, k_AreaLightOutlineColor](const glm::vec3& center, const glm::vec3& axisA, const glm::vec3& axisB)
				{
					glm::vec3 previous = center + axisA;
					for (uint32_t i = 1; i <= k_AreaLightCircleSegments; i++)
					{
						const float angle = glm::two_pi<float>() * static_cast<float>(i) / static_cast<float>(k_AreaLightCircleSegments);
						const glm::vec3 point = center + axisA * std::cos(angle) + axisB * std::sin(angle);
						m_Renderer2D->DrawLine(previous, point, k_AreaLightOutlineColor);
						previous = point;
					}
				};
			for (auto entityID : m_ActiveScene->GetAllEntitiesWith<TransformComponent, AreaLightComponent>())
			{
				const auto& areaLight = Entity{ entityID, m_ActiveScene.Raw() }.GetComponent<AreaLightComponent>();
				const glm::mat4 transform = m_ActiveScene->GetWorldSpaceTransformMatrix({ entityID, m_ActiveScene.Raw() });
				const glm::vec3 center = glm::vec3(transform[3]);
				const glm::vec3 axisX = glm::vec3(transform[0]);
				const glm::vec3 axisY = glm::vec3(transform[1]);
				const glm::vec3 axisZ = glm::vec3(transform[2]);
				switch (areaLight.Shape)
				{
					case AreaLightShape::Rect:
					{
						const glm::vec3 right = axisX * (areaLight.Width * 0.5f);
						const glm::vec3 up = axisY * (areaLight.Height * 0.5f);
						const glm::vec3 corners[4] = { center - right - up, center + right - up, center + right + up, center - right + up };
						for (uint32_t i = 0; i < 4; i++)
							m_Renderer2D->DrawLine(corners[i], corners[(i + 1) % 4], k_AreaLightOutlineColor);
						break;
					}
					case AreaLightShape::Disk:
						drawEllipse(center, axisX * areaLight.Radius, axisY * areaLight.Radius);
						break;
					case AreaLightShape::Sphere:
						drawEllipse(center, axisX * areaLight.Radius, axisY * areaLight.Radius);
						drawEllipse(center, axisX * areaLight.Radius, axisZ * areaLight.Radius);
						drawEllipse(center, axisY * areaLight.Radius, axisZ * areaLight.Radius);
						break;
					case AreaLightShape::Tube:
					{
						const glm::vec3 halfLength = axisX * (areaLight.Length * 0.5f);
						const glm::vec3 radiusY = axisY * areaLight.Radius;
						const glm::vec3 radiusZ = axisZ * areaLight.Radius;
						drawEllipse(center - halfLength, radiusY, radiusZ);
						drawEllipse(center + halfLength, radiusY, radiusZ);
						for (const glm::vec3& offset : { radiusY, -radiusY, radiusZ, -radiusZ })
							m_Renderer2D->DrawLine(center - halfLength + offset, center + halfLength + offset, k_AreaLightOutlineColor);
						break;
					}
				}
				if (areaLight.Shape == AreaLightShape::Rect || areaLight.Shape == AreaLightShape::Disk)
					m_Renderer2D->DrawLine(center, center - glm::normalize(axisZ) * 0.5f, k_AreaLightOutlineColor);
			}
		}

		DrawCameraAndLightVolumes();
		DrawAudioVisualisation(overlayView);

		m_Renderer2D->EndScene();
	}

	void EditorLayer::DrawCameraAndLightVolumes()
	{
		if (m_CameraFrustumMode == OverlayVolumeMode::Off && m_LightVolumeMode == OverlayVolumeMode::Off)
			return;

		static constexpr glm::vec4 k_CameraFrustumColor = { 0.85f, 0.85f, 0.85f, 0.9f };
		static constexpr glm::vec4 k_AreaShadowFrustumColor = { 1.0f, 0.85f, 0.4f, 0.9f };
		static constexpr uint32_t k_VolumeCircleSegments = 32;
		// A camera's far plane is often hundreds of metres away; past this its frustum is cut off.
		static constexpr float k_MaxDrawnFrustumDistance = 50.0f;

		// Switched-off entities (and their children) draw no volume: they light and see nothing.
		auto shouldDraw = [this](entt::entity entityID, OverlayVolumeMode mode)
			{
				if (!m_ActiveScene->IsEntityActiveInHierarchy(Entity{ entityID, m_ActiveScene.Raw() }))
					return false;
				if (mode == OverlayVolumeMode::All)
					return true;
				return mode == OverlayVolumeMode::Selected
					&& SelectionManager::IsSelected(SelectionContext::Scene, Entity{ entityID, m_ActiveScene.Raw() }.GetUUID());
			};

		// A light's colour at full brightness, so a dim light's volume stays visible.
		auto lightColor = [](const glm::vec3& radiance)
			{
				const float peak = glm::max(glm::max(radiance.r, radiance.g), glm::max(radiance.b, 1e-4f));
				return glm::vec4(radiance / peak, 0.9f);
			};

		auto drawCircle = [this](const glm::vec3& center, const glm::vec3& axisA, const glm::vec3& axisB, const glm::vec4& color)
			{
				glm::vec3 previous = center + axisA;
				for (uint32_t i = 1; i <= k_VolumeCircleSegments; i++)
				{
					const float angle = glm::two_pi<float>() * static_cast<float>(i) / static_cast<float>(k_VolumeCircleSegments);
					const glm::vec3 point = center + axisA * std::cos(angle) + axisB * std::sin(angle);
					m_Renderer2D->DrawLine(previous, point, color);
					previous = point;
				}
			};

		auto drawSphere = [&drawCircle](const glm::vec3& center, float radius, const glm::vec4& color)
			{
				drawCircle(center, glm::vec3(radius, 0.0f, 0.0f), glm::vec3(0.0f, radius, 0.0f), color);
				drawCircle(center, glm::vec3(radius, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, radius), color);
				drawCircle(center, glm::vec3(0.0f, radius, 0.0f), glm::vec3(0.0f, 0.0f, radius), color);
			};

		// Corners ordered near (0-3) then far (4-7), each face counter-clockwise.
		auto drawBox = [this](const std::array<glm::vec3, 8>& corners, const glm::vec4& color)
			{
				for (uint32_t i = 0; i < 4; i++)
				{
					m_Renderer2D->DrawLine(corners[i], corners[(i + 1) % 4], color);
					m_Renderer2D->DrawLine(corners[4 + i], corners[4 + (i + 1) % 4], color);
					m_Renderer2D->DrawLine(corners[i], corners[4 + i], color);
				}
			};

		if (m_CameraFrustumMode != OverlayVolumeMode::Off)
		{
			for (auto entityID : m_ActiveScene->GetAllEntitiesWith<TransformComponent, CameraComponent>())
			{
				if (!shouldDraw(entityID, m_CameraFrustumMode))
					continue;

				const auto& cameraComponent = Entity{ entityID, m_ActiveScene.Raw() }.GetComponent<CameraComponent>();
				const SceneCamera& camera = cameraComponent.Camera;
				const glm::mat4 transform = m_ActiveScene->GetWorldSpaceTransformMatrix({ entityID, m_ActiveScene.Raw() });
				const glm::vec3 position = glm::vec3(transform[3]);
				const glm::vec3 right = glm::normalize(glm::vec3(transform[0]));
				const glm::vec3 up = glm::normalize(glm::vec3(transform[1]));
				const glm::vec3 forward = -glm::normalize(glm::vec3(transform[2]));

				// The projection holds the aspect the camera last rendered at: P[1][1] / P[0][0].
				const glm::mat4& projection = camera.GetProjectionMatrix();
				const float aspect = glm::abs(projection[0][0]) > 1e-6f ? glm::abs(projection[1][1] / projection[0][0]) : 16.0f / 9.0f;

				std::array<glm::vec3, 8> corners;
				const bool perspective = camera.GetProjectionType() == SceneCamera::ProjectionType::Perspective;
				const float nearDistance = perspective ? camera.GetPerspectiveNearClip() : camera.GetOrthographicNearClip();
				const float farDistance = glm::min(perspective ? camera.GetPerspectiveFarClip() : camera.GetOrthographicFarClip(), k_MaxDrawnFrustumDistance);
				for (uint32_t plane = 0; plane < 2; plane++)
				{
					const float distance = plane == 0 ? nearDistance : farDistance;
					const float halfHeight = perspective
						? distance * std::tan(0.5f * camera.GetRadPerspectiveVerticalFOV())
						: 0.5f * camera.GetOrthographicSize();
					const float halfWidth = halfHeight * aspect;
					const glm::vec3 planeCenter = position + forward * distance;
					corners[plane * 4 + 0] = planeCenter - right * halfWidth - up * halfHeight;
					corners[plane * 4 + 1] = planeCenter + right * halfWidth - up * halfHeight;
					corners[plane * 4 + 2] = planeCenter + right * halfWidth + up * halfHeight;
					corners[plane * 4 + 3] = planeCenter - right * halfWidth + up * halfHeight;
				}
				drawBox(corners, k_CameraFrustumColor);
				// An up marker over the far plane's top edge, so a rolled camera reads at a glance.
				const glm::vec3 upMarker = (corners[6] + corners[7]) * 0.5f + up * glm::distance(corners[6], corners[7]) * 0.15f;
				m_Renderer2D->DrawLine(corners[7], upMarker, k_CameraFrustumColor);
				m_Renderer2D->DrawLine(corners[6], upMarker, k_CameraFrustumColor);
			}
		}

		if (m_LightVolumeMode == OverlayVolumeMode::Off)
			return;

		for (auto entityID : m_ActiveScene->GetAllEntitiesWith<TransformComponent, PointLightComponent>())
		{
			if (!shouldDraw(entityID, m_LightVolumeMode))
				continue;

			const auto& light = Entity{ entityID, m_ActiveScene.Raw() }.GetComponent<PointLightComponent>();
			if (!light.Enabled)
				continue;
			const glm::mat4 transform = m_ActiveScene->GetWorldSpaceTransformMatrix({ entityID, m_ActiveScene.Raw() });
			drawSphere(glm::vec3(transform[3]), light.Radius, lightColor(light.Radiance));
		}

		for (auto entityID : m_ActiveScene->GetAllEntitiesWith<TransformComponent, SpotLightComponent>())
		{
			if (!shouldDraw(entityID, m_LightVolumeMode))
				continue;

			const auto& light = Entity{ entityID, m_ActiveScene.Raw() }.GetComponent<SpotLightComponent>();
			if (!light.Enabled)
				continue;
			const glm::mat4 transform = m_ActiveScene->GetWorldSpaceTransformMatrix({ entityID, m_ActiveScene.Raw() });
			const glm::vec3 apex = glm::vec3(transform[3]);
			const glm::vec3 right = glm::normalize(glm::vec3(transform[0]));
			const glm::vec3 up = glm::normalize(glm::vec3(transform[1]));
			const glm::vec3 direction = -glm::normalize(glm::vec3(transform[2]));
			// Angle is the full cone angle; the cone ends on a spherical cap at Range, drawn as its rim.
			const float halfAngle = glm::radians(glm::clamp(light.Angle, 1.0f, 179.0f)) * 0.5f;
			const glm::vec3 rimCenter = apex + direction * (light.Range * std::cos(halfAngle));
			const float rimRadius = light.Range * std::sin(halfAngle);
			const glm::vec4 color = lightColor(light.Radiance);
			drawCircle(rimCenter, right * rimRadius, up * rimRadius, color);
			for (const glm::vec3& side : { right, -right, up, -up })
				m_Renderer2D->DrawLine(apex, rimCenter + side * rimRadius, color);
		}

		for (auto entityID : m_ActiveScene->GetAllEntitiesWith<TransformComponent, AreaLightComponent>())
		{
			if (!shouldDraw(entityID, m_LightVolumeMode))
				continue;

			const auto& areaLight = Entity{ entityID, m_ActiveScene.Raw() }.GetComponent<AreaLightComponent>();
			if (!areaLight.Enabled)
				continue;
			const glm::mat4 transform = m_ActiveScene->GetWorldSpaceTransformMatrix({ entityID, m_ActiveScene.Raw() });
			const bool flatShape = areaLight.Shape == AreaLightShape::Rect || areaLight.Shape == AreaLightShape::Disk;
			if (!flatShape || !areaLight.CastsShadows)
			{
				drawSphere(glm::vec3(transform[3]), areaLight.Range, lightColor(areaLight.Radiance));
				continue;
			}

			// The tiles the renderer shadows it from (Scene::CollectLightEnvironment builds the same extents):
			// the front, and for a two-sided light the back, mirrored through the emitter's plane.
			AreaLight light;
			light.Position = glm::vec3(transform[3]);
			const float halfRight = areaLight.Shape == AreaLightShape::Rect ? areaLight.Width * 0.5f : areaLight.Radius;
			const float halfUp = areaLight.Shape == AreaLightShape::Rect ? areaLight.Height * 0.5f : areaLight.Radius;
			light.HalfRight = glm::vec3(transform[0]) * halfRight;
			light.HalfUp = glm::vec3(transform[1]) * halfUp;
			light.Range = areaLight.Range;
			if (glm::length(glm::cross(light.HalfRight, light.HalfUp)) <= 1e-8f)
				continue;

			for (uint32_t side = 0; side < (areaLight.TwoSided ? 2u : 1u); side++)
			{
				AreaLight sideLight = light;
				if (side == 1)
					sideLight.HalfUp = -light.HalfUp;

				const glm::mat4 inverseViewProjection = glm::inverse(ComputeAreaLightShadowFrustum(sideLight).ViewProjection);
				std::array<glm::vec3, 8> corners;
				for (uint32_t plane = 0; plane < 2; plane++)
				{
					const float depth = static_cast<float>(plane); // [0, 1] depth: near, then far
					const glm::vec2 ndc[4] = { { -1.0f, -1.0f }, { 1.0f, -1.0f }, { 1.0f, 1.0f }, { -1.0f, 1.0f } };
					for (uint32_t i = 0; i < 4; i++)
					{
						const glm::vec4 world = inverseViewProjection * glm::vec4(ndc[i], depth, 1.0f);
						corners[plane * 4 + i] = glm::vec3(world) / world.w;
					}
				}
				drawBox(corners, k_AreaShadowFrustumColor);
			}
		}
	}

	// Draws the ray-traced acoustics simulation into the viewport: the visualisation rays the
	// listener casts, where they bounced, the emitters they connect and the engine occlusion paths.
	// Settings come from the Audio Debugger panel, which is where they are edited; this applies them
	// to the running simulation and draws.
	//
	// Runs inside OnOverlayRender's BeginScene/EndScene, so it must not open its own scene.
	void EditorLayer::DrawAudioVisualisation(const glm::mat4& view)
	{
		if (!m_AudioDebugPanel || !m_ActiveScene)
			return;
		const AudioVisualisationSettings& settings = m_AudioDebugPanel->GetVisualisationSettings();
		if (settings.DrawEmitters)
		{
			constexpr glm::vec4 kListenerColor{ 0.4f, 1.0f, 0.45f, 1.0f };
			constexpr glm::vec4 kSourceColor{ 1.0f, 0.6f, 0.2f, 1.0f };
			// Three rings per emitter so it reads as a sphere from any angle, rather than
			// disappearing when the camera lines up with a single circle's plane.
			auto drawEmitterGizmo = [this](const glm::vec3& position, float radius, const glm::vec4& color)
				{
					m_Renderer2D->DrawCircle(position, glm::vec3(0.0f), radius, color);
					m_Renderer2D->DrawCircle(position, glm::vec3(glm::half_pi<float>(), 0.0f, 0.0f), radius, color);
					m_Renderer2D->DrawCircle(position, glm::vec3(0.0f, glm::half_pi<float>(), 0.0f), radius, color);
				};
			if (const AudioListenerState* listener = m_ActiveScene->GetPrimaryAudioListener())
				drawEmitterGizmo(listener->UseAttenuationPosition ? listener->AttenuationPosition : listener->Position, settings.EmitterRadius, kListenerColor);
			for (entt::entity entityHandle : m_ActiveScene->GetAllEntitiesWith<TransformComponent, AudioSourceComponent>())
			{
				Entity entity = { entityHandle, m_ActiveScene.Raw() };
				drawEmitterGizmo(glm::vec3(m_ActiveScene->GetWorldSpaceTransformMatrix(entity)[3]), settings.EmitterRadius * 0.75f, kSourceColor);
			}
		}
		if (settings.ShowOcclusion)
			DrawAudioOcclusion(view, settings);
		if (settings.ShowAllZones)
			DrawAudioZoneWeights(view);
	}

	// Each source's Soundwave paths: the direct path coloured by how much the walls on it remove,
	// every wall's entry and exit marked and labelled, and the reflection/opening routes the solve
	// kept. Drawn over the scene so the part of a path inside a wall stays visible.
	void EditorLayer::DrawAudioOcclusion(const glm::mat4& view, const AudioVisualisationSettings& settings)
	{
		constexpr glm::vec4 kClearColor{ 0.4f, 1.0f, 0.45f, 0.95f };
		constexpr glm::vec4 kMuffledColor{ 1.0f, 0.82f, 0.3f, 0.95f };
		constexpr glm::vec4 kBlockedColor{ 1.0f, 0.32f, 0.3f, 0.95f };
		constexpr glm::vec4 kWallColor{ 1.0f, 1.0f, 1.0f, 0.95f };
		constexpr glm::vec4 kPortalColor{ 0.55f, 0.75f, 1.0f, 0.95f };
		// Loss at which a path reads fully red; 30 dB is about a solid masonry wall.
		constexpr float kBlockedLossDb = 30.0f;
		// Text is depth tested, so a label sits this far in front of the wall face nearest the camera.
		constexpr float kLabelStandOff = 0.15f;
		constexpr float kMarkerScale = 0.006f;
		constexpr glm::vec4 kIndirectAlpha{ 1.0f, 1.0f, 1.0f, 0.45f };

		const AudioAcoustics& acoustics = m_ActiveScene->GetAudioAcoustics();
		const glm::mat3 cameraToWorld = glm::transpose(glm::mat3(view));
		const glm::vec3 cameraPosition = glm::vec3(glm::inverse(view)[3]);
		UUID selected = 0;
		if (settings.OcclusionSelectedOnly && m_SceneHierarchyPanel)
		{
			if (Entity entity = m_SceneHierarchyPanel->GetSelectedEntity())
				selected = entity.GetUUID();
			else
				return;
		}

		auto billboard = [&](const glm::vec3& position, float worldScale)
			{
				return glm::translate(glm::mat4(1.0f), position) * glm::mat4(cameraToWorld) * glm::scale(glm::mat4(1.0f), glm::vec3(worldScale));
			};
		auto drawLabel = [&](const std::string& text, const glm::vec3& position, const glm::vec4& color)
			{
				DrawOverlayLabel(text, position, color, view);
			};
		auto drawMarker = [&](const glm::vec3& position, const glm::vec4& color)
			{
				m_Renderer2D->DrawCircle(billboard(position, kMarkerScale * glm::distance(cameraPosition, position)), color, true);
			};
		auto lossColor = [&](float lossDb)
			{
				const float t = glm::clamp(lossDb / kBlockedLossDb, 0.0f, 1.0f);
				return t < 0.5f ? glm::mix(kClearColor, kMuffledColor, t * 2.0f) : glm::mix(kMuffledColor, kBlockedColor, t * 2.0f - 1.0f);
			};

		auto sources = m_ActiveScene->GetAllEntitiesWith<AudioSourceComponent>();
		for (entt::entity entityHandle : sources)
		{
			const UUID id = Entity{ entityHandle, m_ActiveScene.Raw() }.GetUUID();
			if (selected && id != selected)
				continue;
			const Soundwave::SolveResult* result = acoustics.GetResult(id);
			if (!result)
				continue;
			const auto point = [](const Soundwave::Position& p) { return glm::vec3(p.X, p.Y, p.Z); };
			for (const Soundwave::PropagationPath& route : result->Indirect)
			{
				const float lossDb = -20.0f * std::log10(std::max(route.GainLF, 1e-6f));
				for (uint32_t i = 1; i < route.PointCount; ++i)
					m_Renderer2D->DrawLine(point(route.Points[i - 1]), point(route.Points[i]), lossColor(lossDb) * kIndirectAlpha, true);
			}
			const Soundwave::Path* path = &result->Direct;
			const glm::vec3 from = point(path->From), to = point(path->To);
			const float length = glm::distance(from, to);
			if (length <= 0.0f)
				continue;
			const glm::vec3 direction = (to - from) / length;

			m_Renderer2D->DrawLine(from, to, lossColor(path->LossLF), true);
			for (const Soundwave::Crossing& wall : path->Crossings)
			{
				const glm::vec3 entry = from + direction * wall.Start;
				const glm::vec3 exit = from + direction * wall.End;
				const glm::vec4 color = wall.Portal ? kPortalColor : kWallColor;
				drawMarker(entry, color);
				if (!wall.OneSided)
				{
					drawMarker(exit, color);
					m_Renderer2D->DrawLine(entry, exit, kBlockedColor, true);
				}
				if (!settings.DrawOcclusionLabels)
					continue;

				const char* material = AcousticMaterialName(static_cast<AcousticMaterial>(wall.Material));
				std::string text;
				if (wall.Portal)
					text = std::format("Portal ({}) {:.2f} m  -{:.1f} dB", material, wall.End - wall.Start, wall.LossLF);
				else if (wall.OneSided)
					text = std::format("{} surface  -{:.1f} dB", material, wall.LossLF);
				else
					text = std::format("{} {:.2f} m  -{:.1f} dB", material, wall.End - wall.Start, wall.LossLF);
				const glm::vec3 face = glm::distance(entry, cameraPosition) <= glm::distance(exit, cameraPosition) ? entry : exit;
				drawLabel(text, face + glm::normalize(cameraPosition - face) * kLabelStandOff, color);
			}

			if (settings.DrawOcclusionLabels)
			{
				const std::string total = path->Crossings.empty() ? std::string("clear") : std::format("-{:.1f} dB", path->LossLF);
				drawLabel(total, to + glm::normalize(cameraPosition - to) * kLabelStandOff, lossColor(path->LossLF));
			}
		}
	}

	// World-space text that faces the camera and keeps a constant on-screen size. Text is depth
	// tested, so callers place it in front of the surface it describes.
	void EditorLayer::DrawOverlayLabel(const std::string& text, const glm::vec3& position, const glm::vec4& color, const glm::mat4& view)
	{
		// World height is this fraction of the camera distance.
		constexpr float kLabelScale = 0.018f;
		constexpr float kLabelMaxWidth = 40.0f;
		const glm::mat3 cameraToWorld = glm::transpose(glm::mat3(view));
		const glm::vec3 cameraPosition = glm::vec3(glm::inverse(view)[3]);
		const float scale = kLabelScale * glm::distance(cameraPosition, position);
		const glm::mat4 transform = glm::translate(glm::mat4(1.0f), position) * glm::mat4(cameraToWorld) * glm::scale(glm::mat4(1.0f), glm::vec3(scale));
		m_Renderer2D->DrawString(text, Font::GetDefaultFont(), transform, kLabelMaxWidth, color);
	}

	// Every zone and portal, brightened by its live weight: zones by how much of the listener
	// they hold, portals by how open they are. Labels carry the numbers.
	void EditorLayer::DrawAudioZoneWeights(const glm::mat4& view)
	{
		constexpr glm::vec3 kZoneColor{ 0.35f, 0.75f, 1.0f };
		constexpr glm::vec3 kPortalColor{ 0.55f, 0.75f, 1.0f };
		// Alpha of an empty zone, so its shape stays readable at zero weight.
		constexpr float kIdleAlpha = 0.25f;
		constexpr float kSecondaryAlpha = 0.4f;

		m_ActiveScene->ForEachAudioZoneLine([](Entity) { return true; },
			[&](Entity entity, const glm::vec3& a, const glm::vec3& b, bool secondary)
			{
				const bool portal = entity.HasComponent<AudioPortalComponent>();
				const float weight = portal ? entity.GetComponent<AudioPortalComponent>().Open : m_ActiveScene->GetAudioZoneWeight(entity.GetUUID());
				float alpha = kIdleAlpha + (1.0f - kIdleAlpha) * glm::clamp(weight, 0.0f, 1.0f);
				if (secondary)
					alpha *= kSecondaryAlpha;
				m_Renderer2D->DrawLine(a, b, glm::vec4(portal ? kPortalColor : kZoneColor, alpha), true);
			});

		const glm::vec3 cameraPosition = glm::vec3(glm::inverse(view)[3]);
		for (auto handle : m_ActiveScene->GetAllEntitiesWith<AudioZoneComponent>())
		{
			Entity entity = { handle, m_ActiveScene.Raw() };
			const AudioZoneVolume volume = m_ActiveScene->GetAudioZoneVolume(entity);
			if (!volume.Valid)
				continue;
			const float weight = m_ActiveScene->GetAudioZoneWeight(entity.GetUUID());
			const glm::vec3 center = glm::vec3(volume.Transform[3]);
			DrawOverlayLabel(std::format("{} {:.0f}%", entity.GetName(), weight * 100.0f), center,
				glm::vec4(kZoneColor, kIdleAlpha + (1.0f - kIdleAlpha) * weight), view);
		}
		for (auto handle : m_ActiveScene->GetAllEntitiesWith<AudioPortalComponent>())
		{
			Entity entity = { handle, m_ActiveScene.Raw() };
			const auto& portal = entity.GetComponent<AudioPortalComponent>();
			if (!portal.Enabled)
				continue;
			const glm::vec3 center = glm::vec3(m_ActiveScene->GetWorldSpaceTransformMatrix(entity)[3]);
			const glm::vec3 toCamera = cameraPosition - center;
			const glm::vec3 standOff = glm::length(toCamera) > 0.0f ? glm::normalize(toCamera) * 0.15f : glm::vec3(0.0f);
			DrawOverlayLabel(std::format("{} open {:.0f}%", entity.GetName(), portal.Open * 100.0f), center + standOff, glm::vec4(kPortalColor, 1.0f), view);
		}
	}

	// The listener's room as Soundwave last measured it.
	void EditorLayer::UI_RoomAcousticsReadout()
	{
		if (!m_AudioDebugPanel || !m_AudioDebugPanel->GetVisualisationSettings().ShowRoomAcoustics || !m_EditorViewport || !m_EditorViewport->IsVisible() || !m_ActiveScene)
			return;
		const Soundwave::ReverbResult* reverb = m_ActiveScene->GetAudioAcoustics().GetReverb();
		if (!reverb)
			return;
		const auto* viewportBounds = m_EditorViewport->GetBounds();
		const float width =
			std::min(m_EditorViewport->GetOverlayFontSize() * k_ViewportReadoutWidthInFonts,
					 viewportBounds[1].x - viewportBounds[0].x - ImGui::GetStyle().ItemSpacing.x * 2.0f);
		if (width < 1.0f)
			return;

		const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking |
			ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize |
			ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs;
		if (!m_EditorViewport->PrepareOverlay({0.0f, 0.0f}, {m_ToolShelfWidth, 0.0f}, width))
			return;
		ImGui::SetNextWindowSize({width, 0.0f});
		ImGui::SetNextWindowBgAlpha(0.48f);
		const float scale = ImGui::GetStyle()._MainScale;
		ImGuiEx::ScopedStyle padding(ImGuiStyleVar_WindowPadding, ImVec2(6.0f * scale, 4.0f * scale));
		m_EditorViewport->BeginOverlay("##room_acoustics_readout", flags);
		ImGuiLayer::RequestGlassBackdrop();
		ImGui::TextWrapped("Room (Soundwave)");
		ImGuiEx::Fonts::PushFont("Mono");
		ImGui::TextWrapped("Decay  %4.2f s   Send %5.1f%%", reverb->DecaySeconds,
						   m_ActiveScene->GetAudioAcoustics().GetReverbSend() * 100.0f);
		ImGui::TextWrapped("Outside %5.1f%%  Free path %4.1f m", reverb->EscapedFraction * 100.0f,
						   reverb->MeanFreePath);
		ImGuiEx::Fonts::PopFont();
		ImGui::End();
	}

	namespace {

		// Grid preferences live under "Editor.Grid.*", one float per channel.
		constexpr std::string_view k_ColorChannels = "RGBA";

		void LoadGridColor(const ApplicationSettings& settings, std::string_view key, glm::vec4& color)
		{
			for (int channel = 0; channel < 4; channel++)
				color[channel] = settings.GetFloat(std::format("Editor.Grid.{}.{}", key, k_ColorChannels[channel]), color[channel]);
		}

		void SaveGridColor(ApplicationSettings& settings, std::string_view key, const glm::vec4& color)
		{
			for (int channel = 0; channel < 4; channel++)
				settings.SetFloat(std::format("Editor.Grid.{}.{}", key, k_ColorChannels[channel]), color[channel]);
		}

		void LoadGridPreferences(const ApplicationSettings& settings, SceneRenderer::GridSettings& grid)
		{
			grid = SceneRenderer::GridSettings{};
			LoadGridColor(settings, "XAxisColor", grid.XAxisColor);
			LoadGridColor(settings, "ZAxisColor", grid.ZAxisColor);
			LoadGridColor(settings, "MinorColor", grid.MinorColor);
			LoadGridColor(settings, "MajorColor", grid.MajorColor);
			grid.CellSize = settings.GetFloat("Editor.Grid.CellSize", grid.CellSize);
			grid.FadeDistance = settings.GetFloat("Editor.Grid.FadeDistance", grid.FadeDistance);
			grid.AxisLineWidth = settings.GetFloat("Editor.Grid.AxisLineWidth", grid.AxisLineWidth);
			grid.MinorLineWidth = settings.GetFloat("Editor.Grid.MinorLineWidth", grid.MinorLineWidth);
			grid.MajorLineWidth = settings.GetFloat("Editor.Grid.MajorLineWidth", grid.MajorLineWidth);
		}

		void SaveGridPreferences(ApplicationSettings& settings, const SceneRenderer::GridSettings& grid)
		{
			SaveGridColor(settings, "XAxisColor", grid.XAxisColor);
			SaveGridColor(settings, "ZAxisColor", grid.ZAxisColor);
			SaveGridColor(settings, "MinorColor", grid.MinorColor);
			SaveGridColor(settings, "MajorColor", grid.MajorColor);
			settings.SetFloat("Editor.Grid.CellSize", grid.CellSize);
			settings.SetFloat("Editor.Grid.FadeDistance", grid.FadeDistance);
			settings.SetFloat("Editor.Grid.AxisLineWidth", grid.AxisLineWidth);
			settings.SetFloat("Editor.Grid.MinorLineWidth", grid.MinorLineWidth);
			settings.SetFloat("Editor.Grid.MajorLineWidth", grid.MajorLineWidth);
		}

	}

	void EditorLayer::LoadEditorPreferences()
	{
		auto& settings = Application::Get().GetSettings();

		m_VSync = settings.GetInt("Editor.VSync", Application::Get().GetWindow().IsVSync() ? 1 : 0) != 0;
		m_TargetFrameRate = std::max(settings.GetInt("Editor.TargetFrameRate", 0), 0);
		m_SwapChainBufferCount = std::clamp(settings.GetInt("Editor.SwapChainBufferCount",
			(int)Application::Get().GetWindow().GetSwapChainBufferCount()), 2, 8);
		m_PreferImmediatePresentMode = settings.GetInt("Editor.PreferImmediatePresentMode",
			Application::Get().GetWindow().PrefersImmediatePresentMode() ? 1 : 0) != 0;
		m_UseGizmoSnap = settings.GetInt("Editor.UseGizmoSnap", 0) != 0;
		m_TranslationSnapValue = std::max(settings.GetFloat("Editor.TranslationSnapValue", 0.5f), 0.05f);
		m_RotationSnapValue = std::max(settings.GetFloat("Editor.RotationSnapValue", 45.0f), 1.0f);
		m_ScaleSnapValue = std::max(settings.GetFloat("Editor.ScaleSnapValue", 0.1f), 0.01f);
		m_ShowBoundingBoxes = settings.GetInt("Editor.ShowBoundingBoxes", 0) != 0;
		m_ShowEntityIcons = settings.GetInt("Editor.ShowEntityIcons", 1) != 0;
		m_CameraFrustumMode = static_cast<OverlayVolumeMode>(std::clamp(settings.GetInt("Editor.CameraFrustums",
			static_cast<int>(OverlayVolumeMode::Selected)), 0, static_cast<int>(OverlayVolumeMode::All)));
		m_LightVolumeMode = static_cast<OverlayVolumeMode>(std::clamp(settings.GetInt("Editor.LightVolumes",
			static_cast<int>(OverlayVolumeMode::Selected)), 0, static_cast<int>(OverlayVolumeMode::All)));
		// Off until asked for, now that the status bar has the numbers. The old key was saved as on for everyone.
		m_ShowViewportPerformanceHUD = settings.GetInt("Editor.PerformanceHUD", 0) != 0;
		m_ShowPhysicsColliders = settings.GetInt("Editor.ShowPhysicsColliders", 0) != 0;
		LoadGridPreferences(settings, m_GridSettings);
		EditorShortcuts::Load(settings);
		m_GamepadNavigation = settings.GetInt("Editor.GamepadNavigation", 0) != 0;
		m_GamepadNavigationDevice.GUID = settings.Get("Editor.GamepadNavigationGUID");
		m_GamepadNavigationDevice.Name = settings.Get("Editor.GamepadNavigationName");
		m_GamepadNavigationDevice.JoystickID = settings.GetInt("Editor.GamepadNavigationSlot", -1);
		m_SimpleLayout = settings.GetInt("Editor.SimpleLayout", 1) != 0;
		m_GlassOverlays = settings.GetInt("Editor.GlassOverlays", 1) != 0;

		ApplyEditorPreferences();
	}

	void EditorLayer::SaveEditorPreferences() const
	{
		auto& settings = Application::Get().GetSettings();
		settings.SetInt("Editor.VSync", m_VSync ? 1 : 0);
		settings.SetInt("Editor.TargetFrameRate", m_TargetFrameRate);
		settings.SetInt("Editor.SwapChainBufferCount", m_SwapChainBufferCount);
		settings.SetInt("Editor.PreferImmediatePresentMode", m_PreferImmediatePresentMode ? 1 : 0);
		settings.SetInt("Editor.UseGizmoSnap", m_UseGizmoSnap ? 1 : 0);
		settings.SetFloat("Editor.TranslationSnapValue", m_TranslationSnapValue);
		settings.SetFloat("Editor.RotationSnapValue", m_RotationSnapValue);
		settings.SetFloat("Editor.ScaleSnapValue", m_ScaleSnapValue);
		settings.SetInt("Editor.ShowBoundingBoxes", m_ShowBoundingBoxes ? 1 : 0);
		settings.SetInt("Editor.ShowEntityIcons", m_ShowEntityIcons ? 1 : 0);
		settings.SetInt("Editor.CameraFrustums", static_cast<int>(m_CameraFrustumMode));
		settings.SetInt("Editor.LightVolumes", static_cast<int>(m_LightVolumeMode));
		settings.SetInt("Editor.PerformanceHUD", m_ShowViewportPerformanceHUD ? 1 : 0);
		settings.SetInt("Editor.ShowPhysicsColliders", m_ShowPhysicsColliders ? 1 : 0);
		SaveGridPreferences(settings, m_GridSettings);
		settings.SetInt("Editor.GamepadNavigation", m_GamepadNavigation ? 1 : 0);
		settings.Set("Editor.GamepadNavigationGUID", m_GamepadNavigationDevice.GUID);
		settings.Set("Editor.GamepadNavigationName", m_GamepadNavigationDevice.Name);
		settings.SetInt("Editor.GamepadNavigationSlot", m_GamepadNavigationDevice.JoystickID);
		settings.SetInt("Editor.SimpleLayout", m_SimpleLayout ? 1 : 0);
		settings.SetInt("Editor.GlassOverlays", m_GlassOverlays ? 1 : 0);
		settings.Serialize();
	}

	void EditorLayer::UpdateGamepadNavigation()
	{
		ImGuiLayer* imguiLayer = Application::Get().GetImGuiLayer();
		if (!imguiLayer)
			return;

		// Suspended during Play so the game, not the editor UI, receives the controller.
		int joystickID = -1;
		if (m_GamepadNavigation && m_SceneState != SceneState::Play)
		{
			const std::string& guid = m_GamepadNavigationDevice.GUID;
			for (const ImGuiGamepadInfo& gamepad : ImGuiLayer::GetConnectedGamepads())
			{
				if (!gamepad.HasMapping || (!guid.empty() && gamepad.GUID != guid))
					continue;

				// First match wins, unless the remembered slot also matches (identical models).
				if (joystickID < 0 || gamepad.JoystickID == m_GamepadNavigationDevice.JoystickID)
					joystickID = gamepad.JoystickID;
			}
		}

		imguiLayer->SetNavGamepad(joystickID);
	}

	void EditorLayer::ApplyEditorPreferences()
	{
		m_TranslationSnapValue = std::max(m_TranslationSnapValue, 0.05f);
		m_RotationSnapValue = std::max(m_RotationSnapValue, 1.0f);
		m_ScaleSnapValue = std::max(m_ScaleSnapValue, 0.01f);
		Application::Get().GetWindow().SetVSync(m_VSync);

		// With VSync on the display already paces the loop, and layering a CPU limiter on
		// top would only fight it, so the limiter is disengaged rather than clamped.
		Application::Get().SetTargetFrameRate(m_VSync ? 0u : (uint32_t)std::max(m_TargetFrameRate, 0));
		Application::Get().GetWindow().SetSwapChainBufferCount((uint32_t)m_SwapChainBufferCount);
		Application::Get().GetWindow().SetPreferImmediatePresentMode(m_PreferImmediatePresentMode);
		if (ImGuiLayer* imguiLayer = Application::Get().GetImGuiLayer())
			imguiLayer->SetGlassBackdrops(m_GlassOverlays);

		if (m_SceneRenderer)
		{
			m_SceneRenderer->GetOptions().ShowPhysicsColliders = m_ShowPhysicsColliders;
			m_SceneRenderer->SetGridSettings(m_GridSettings);
			m_GridSettings = m_SceneRenderer->GetGridSettings(); // clamped
		}
	}

	void EditorLayer::LoadUserPreferences()
	{
		m_UserPreferences = CreateRef<UserPreferences>();
		m_UserPreferencesPath = FileSystem::GetPersistentStoragePath() / "UserPreferences.yaml";

		UserPreferencesSerializer serializer(m_UserPreferences);
		bool loaded = serializer.Deserialize(m_UserPreferencesPath);
		bool dirty = false;

		if (!loaded)
			dirty = true;

		if (m_UserPreferences->RecentProjects.empty())
		{
			const auto legacyProjects = LoadLegacyRecentProjects();
			time_t timestamp = time(nullptr);
			for (const auto& legacyProject : legacyProjects)
			{
				RecentProject entry;
				entry.Name = legacyProject.stem().string();
				entry.FilePath = legacyProject.generic_string();
				entry.LastOpened = timestamp--;
				m_UserPreferences->RecentProjects[entry.LastOpened] = entry;
			}

			dirty = dirty || !legacyProjects.empty();
		}

		for (auto it = m_UserPreferences->RecentProjects.begin(); it != m_UserPreferences->RecentProjects.end();)
		{
			const std::filesystem::path projectPath = NormalizeProjectPath(it->second.FilePath);
			std::error_code ec;
			if (projectPath.empty() || !std::filesystem::exists(projectPath, ec) || ec)
			{
				if (!m_UserPreferences->StartupProject.empty() && NormalizeProjectPath(m_UserPreferences->StartupProject) == projectPath)
					m_UserPreferences->StartupProject.clear();

				it = m_UserPreferences->RecentProjects.erase(it);
				dirty = true;
			}
			else
			{
				it->second.FilePath = projectPath.generic_string();
				++it;
			}
		}

		if (!m_UserPreferences->StartupProject.empty())
		{
			const std::filesystem::path startupProject = NormalizeProjectPath(m_UserPreferences->StartupProject);
			std::error_code ec;
			if (startupProject.empty() || !std::filesystem::exists(startupProject, ec) || ec)
			{
				m_UserPreferences->StartupProject.clear();
				dirty = true;
			}
			else
			{
				m_UserPreferences->StartupProject = startupProject.generic_string();
			}
		}

		if (m_UserPreferences->FilePath.empty())
			m_UserPreferences->FilePath = m_UserPreferencesPath;

		if (dirty)
			serializer.Serialize(m_UserPreferencesPath);
	}

	void EditorLayer::SaveUserPreferences() const
	{
		if (!m_UserPreferences)
			return;

		UserPreferencesSerializer serializer(m_UserPreferences);
		serializer.Serialize(m_UserPreferencesPath.empty() ? (FileSystem::GetPersistentStoragePath() / "UserPreferences.yaml") : m_UserPreferencesPath);
	}

	void EditorLayer::AddRecentProject(const std::filesystem::path& projectPath)
	{
		// Capture fixtures are temporary projects, not user recent-project choices.
		if (!m_UserPreferences || FileSystem::HasEnvironmentVariable("LUX_GOLDEN_DIR"))
			return;

		const std::filesystem::path normalizedPath = NormalizeProjectPath(projectPath);
		if (normalizedPath.empty())
			return;

		for (auto it = m_UserPreferences->RecentProjects.begin(); it != m_UserPreferences->RecentProjects.end();)
		{
			if (NormalizeProjectPath(it->second.FilePath) == normalizedPath)
				it = m_UserPreferences->RecentProjects.erase(it);
			else
				++it;
		}

		RecentProject entry;
		entry.Name = normalizedPath.stem().string();
		if (Ref<Project> activeProject = Project::GetActive())
		{
			if (NormalizeProjectPath(activeProject->GetProjectFilePath()) == normalizedPath && !activeProject->GetConfig().Name.empty())
				entry.Name = activeProject->GetConfig().Name;
		}
		entry.FilePath = normalizedPath.generic_string();
		entry.LastOpened = time(nullptr);
		while (m_UserPreferences->RecentProjects.contains(entry.LastOpened))
			entry.LastOpened--;

		m_UserPreferences->RecentProjects[entry.LastOpened] = entry;

		while (m_UserPreferences->RecentProjects.size() > s_MaxRecentProjects)
		{
			auto last = std::prev(m_UserPreferences->RecentProjects.end());
			m_UserPreferences->RecentProjects.erase(last);
		}

		SaveUserPreferences();
	}

	void EditorLayer::RemoveRecentProject(const std::filesystem::path& projectPath)
	{
		if (!m_UserPreferences)
			return;

		const std::filesystem::path normalizedPath = NormalizeProjectPath(projectPath);
		std::erase_if(m_UserPreferences->RecentProjects, [&normalizedPath](const auto& entry)
		{
			return NormalizeProjectPath(entry.second.FilePath) == normalizedPath;
		});

		SaveUserPreferences();
	}

	std::vector<RecentProject> EditorLayer::GetRecentProjects() const
	{
		std::vector<RecentProject> projects;
		if (!m_UserPreferences)
			return projects;

		projects.reserve((size_t)std::min((int)m_UserPreferences->RecentProjects.size(), s_MaxRecentProjects));
		for (const auto& [_, project] : m_UserPreferences->RecentProjects)
		{
			if ((int)projects.size() >= s_MaxRecentProjects)
				break;

			projects.emplace_back(project);
		}

		return projects;
	}

	std::filesystem::path EditorLayer::GetStartupProjectPath() const
	{
		if (!m_UserPreferences)
			return {};

		if (!m_UserPreferences->StartupProject.empty())
			return NormalizeProjectPath(m_UserPreferences->StartupProject);

		if (!ShouldAutoOpenMostRecentProject())
			return {};

		for (const auto& [_, project] : m_UserPreferences->RecentProjects)
		{
			const std::filesystem::path path = NormalizeProjectPath(project.FilePath);
			std::error_code ec;
			if (!path.empty() && std::filesystem::exists(path, ec) && !ec)
				return path;
		}

		return {};
	}

	void EditorLayer::NewProject()
	{
		// A project is created on disk from the splash's form rather than as an unsaved, folderless
		// project. The current project stays open until the new one is actually created.
		if (m_SplashScreen)
			m_SplashScreen->ShowCreateForm();
	}

	void EditorLayer::OpenProject(const std::filesystem::path& path)
	{
		// A project made by another Lux: refuse a newer one, offer to upgrade an older one (with a backup), before anything is loaded.
		const ProjectUpgradeReport upgrade = ProjectUpgrade::Inspect(path);
		if (upgrade.Result == ProjectUpgradeReport::State::Newer)
		{
			LUX_CORE_ERROR_TAG("Project", "{}", upgrade.Message);
			m_ProjectNotice = upgrade.Message;
			return;
		}
		if (upgrade.Result == ProjectUpgradeReport::State::NeedsUpgrade)
		{
			const ProjectUpgrade::Decision decision = ProjectUpgrade::UnattendedDecision();
			if (decision == ProjectUpgrade::Decision::Ask)
			{
				m_PendingProjectUpgrade = PendingProjectUpgrade{ path, upgrade };
				return; // the dialog calls OpenProject again after Upgrade
			}
			if (decision == ProjectUpgrade::Decision::No)
			{
				LUX_CORE_ERROR_TAG("Project", "'{}' needs an upgrade ({} file(s)) and LUX_PROJECT_UPGRADE=no: not opened", path.filename().string(), upgrade.Files.size());
				return;
			}
			const ProjectUpgrade::Result result = ProjectUpgrade::Upgrade(path, upgrade);
			if (!result.Ok)
			{
				LUX_CORE_ERROR_TAG("Project", "{}", result.Error);
				m_ProjectNotice = result.Error;
				return;
			}
		}

		StartupSplash::Report(0.6f, std::format("Opening {}", path.stem().string()));
		if (Project::Load(path))
		{
			// Imported meshes keep their generated LODs in the project's Cache between launches.
			MeshSource::SetGeometryCacheDirectory(Project::GetActive()->GetCacheDirectory() / "Geometry");
			AddRecentProject(path);
			if (m_SplashScreen)
				m_SplashScreen->Close();
			StartupSplash::Report(0.7f, "Loading the start scene");
			AssetHandle startScene = Project::GetActive()->GetConfig().StartSceneHandle;
			if (startScene)
				OpenScene(startScene);
			else
				NewScene();   // don't carry the previous project's scene (and its asset handles) over
			if (!m_RecoveryOffer)
				OfferRecovery({}); // a never-saved scene from a crashed session
			m_PanelManager->OnProjectChanged(Project::GetActive());
			if (m_SceneRenderer)
				m_SceneRenderer->ApplyProjectSettings(Project::GetActive()->GetConfig().SceneRenderer);
			// A 2D project opens in the XY view; the toggle in the viewport settings overrides it for the session.
			if (m_EditorViewport)
				m_EditorViewport->GetCamera().Set2DMode(Project::GetActive()->GetConfig().Type == ProjectType::Project2D);
		}
	}

	bool EditorLayer::OpenProject()
	{
		std::string filepath = FileDialogs::OpenFile("Lux Project (*.luxproj)\0*.luxproj\0");
		if (filepath.empty())
			return false;

		OpenProject(filepath);
		return true;
	}

	void EditorLayer::CheckForNewRelease()
	{
		m_NewRelease = std::make_shared<Release>();
		std::thread([release = m_NewRelease]()
		{
			std::vector<uint8_t> bytes;
			std::string error;
			TextureLibrary::Json json;
			// Offline, no release yet or a private repository: stay silent.
			if (!TextureLibrary::HttpGet("https://api.github.com/repos/starbounded-dev/LuxEngine/releases/latest", bytes, error))
				return;
			const std::string text(bytes.begin(), bytes.end());
			if (!TextureLibrary::JsonParser(text).Parse(json))
				return;
			if (!UpdateNotice::IsNewer(json.Text("tag_name"), json.Text("published_at"), LUX_VERSION, __DATE__))
				return;
			release->Version = json.Text("tag_name");
			release->Notes = json.Text("body");
			release->Url = json.Text("html_url");
			release->Done = true;
		}).detach();
	}

	void EditorLayer::DrawNewRelease()
	{
		if (!m_NewRelease || !m_NewRelease->Done)
			return;
		bool open = true;
		ImGui::SetNextWindowSize(ImVec2(480.0f, 320.0f), ImGuiCond_Appearing);
		if (ImGui::Begin("A newer version is available", &open, ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings))
		{
			ImGui::Text("%s is out. You have %s.", m_NewRelease->Version.c_str(), LUX_VERSION);
			if (m_NewRelease->Url.starts_with("https://"))
				ImGui::TextLinkOpenURL("Open the release page", m_NewRelease->Url.c_str());
			ImGui::Separator();
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextUnformatted(m_NewRelease->Notes.c_str());
			ImGui::PopTextWrapPos();
		}
		ImGui::End();
		if (!open)
			m_NewRelease.reset();
	}

#ifndef LUX_DIST
	// "Open every panel": each panel is opened and focused, then every default workspace is shown.
	// ImGui mistakes print [imgui-error], which tests/editor/run_panel_smoke.py fails on.
	void EditorLayer::DrivePanelSmoke()
	{
		if (m_PanelSmokeReport.empty() || m_StartupSplash || !Project::GetActive())
			return;
		ImGui::GetCurrentContext()->DebugLogFlags |= ImGuiDebugLogFlags_OutputToTTY;

		std::vector<PanelData*> panels;
		for (PanelCategory category : { PanelCategory::Edit, PanelCategory::View })
			for (auto& [id, panel] : m_PanelManager->GetPanels(category))
				panels.push_back(&panel);

		const uint32_t frame = m_PanelSmokeFrame++;
		constexpr uint32_t framesEach = 3;
		if (frame % framesEach != 0)
			return;
		const size_t step = frame / framesEach;
		if (step < panels.size())
		{
			m_PanelManager->SetOpen(Hash::GenerateFNVHash(panels[step]->ID), true);
			ImGui::SetWindowFocus(panels[step]->GetWindowName());
		}
		else if (!m_Workspaces->RequestShortcut(++m_PanelSmokeLayout))
		{
			const std::string report = m_PanelSmokeLayout > 1 ? "PASS\n" : "FAIL\nno workspace to switch to\n";
			LUX_CORE_INFO_TAG("Editor", "Panel smoke: {} panels, {} workspaces", panels.size(), m_PanelSmokeLayout - 1);
			if (!FileSystem::WriteFileAtomically(m_PanelSmokeReport, report))
				LUX_CORE_ERROR_TAG("Editor", "Cannot publish the panel smoke report");
			m_PanelSmokeReport.clear();
			Application::Get().QueueEvent([]() { Application::Get().DispatchEvent<WindowCloseEvent, true>(); });
		}
	}
#endif

	bool EditorLayer::CreateProject(const std::string& name, const std::filesystem::path& location, const std::string& scriptClass, bool twoD)
	{
		std::string templateText, scriptSource, scriptError;
		if (!ScriptTemplate::Load(FileSystem::GetWorkingDirectory() / "Resources" / "Templates" / "NewClassTemplate.cs", templateText, scriptError)
			|| !ScriptTemplate::Render(templateText, scriptClass, name, scriptSource, scriptError))
		{
			LUX_CORE_ERROR_TAG("Project", "Could not create the starter script: {}", scriptError);
			return false;
		}
		const std::filesystem::path projectDirectory = location / name;
		const std::filesystem::path projectFilePath = projectDirectory / (name + ".luxproj");

		Ref<Project> project = Ref<Project>::Create();
		ProjectConfig& config = project->GetConfig();
		config.Name = name;
		config.DefaultNamespace = name;
		config.ScriptModulePath = std::filesystem::path("Scripts/Binaries") / (name + ".dll");
		if (twoD)
		{
			config.Type = ProjectType::Project2D;
			config.CurrentPhysicsAPI = PhysicsAPIType::Box2D;
		}

		const std::filesystem::path assetDirectory = projectDirectory / config.AssetDirectory;
		for (const std::filesystem::path& folder : { assetDirectory / "Scenes", assetDirectory / "Scripts" / "Source", assetDirectory / "Materials", assetDirectory / config.MeshSourcePath, assetDirectory / "Textures" })
		{
			std::error_code ec;
			std::filesystem::create_directories(folder, ec);
			if (ec)
			{
				LUX_CORE_ERROR_TAG("Project", "Could not create '{}': {}", folder.string(), ec.message());
				return false;
			}
		}

		std::string templateError;
		// A 2D project starts without the 3D primitives; its starter scene needs no assets at all.
		if (!twoD && !ProjectTemplate::CopyDefaultMeshes(FileSystem::GetWorkingDirectory() / "Resources" / "Meshes" / "Default",
			assetDirectory / config.MeshSourcePath / "Default", templateError))
		{
			LUX_CORE_ERROR_TAG("Project", "Could not initialize default meshes: {}", templateError);
			return false;
		}

		const auto scriptPath = assetDirectory / "Scripts" / "Source" / (scriptClass + ".cs");
		if (FileSystem::Exists(scriptPath))
		{
			LUX_CORE_ERROR_TAG("Project", "A starter script already exists at '{}'", scriptPath.string());
			return false;
		}
		if (!FileSystem::WriteFileAtomically(scriptPath, scriptSource))
			return false;

		if (!WriteScriptProject(assetDirectory / "Scripts" / (name + ".csproj"), name))
			return false;

		// What the editor rebuilds. A project made inside an existing folder keeps its own .gitignore.
		if (const auto ignorePath = projectDirectory / ".gitignore"; !FileSystem::Exists(ignorePath)
			&& !FileSystem::WriteFileAtomically(ignorePath, std::string("Cache/\nAssets/Cache/\nAssets/Scripts/Binaries/\nAssets/Scripts/obj/\n*-Windows-x86_64/\n*-Linux-x86_64/\n")))
			LUX_CORE_WARN_TAG("Project", "Could not write '{}'", ignorePath.string());

		ProjectSerializer serializer(project);
		if (!serializer.Serialize(projectFilePath))
		{
			LUX_CORE_ERROR_TAG("Project", "Could not write project file '{}'", projectFilePath.string());
			return false;
		}

		LUX_CORE_INFO_TAG("Project", "Created project '{}' in {}", name, projectDirectory.string());
		OpenProject(projectFilePath);
		if (twoD && Project::GetActive() && !CreateStarterScene2D())
			LUX_CORE_WARN_TAG("Project", "The 2D starter scene could not be saved; the project opens with an empty scene.");
		return Project::GetActive() != nullptr;
	}

	bool EditorLayer::CreateStarterScene2D()
	{
		Ref<Project> project = Project::GetActive();
		if (!project || !m_ActiveScene)
			return false;

		Ref<Scene> scene = m_ActiveScene;
		SceneTemplates::Populate2DStarter(*scene);

		const std::filesystem::path scenePath = std::filesystem::path("Scenes") / "Main.luxscene";
		SerializeScene(scene, scenePath);
		if (!FileSystem::Exists(project->GetAssetFileSystemPath(scenePath)))
			return false;

		Ref<EditorAssetManager> assets = Project::GetEditorAssetManager();
		const AssetHandle handle = assets ? assets->ImportAsset(scenePath) : AssetHandle(0);
		if (!handle)
			return false;

		m_EditorScenePath = scenePath;
		project->GetConfig().StartScene = scenePath.generic_string();
		project->GetConfig().StartSceneHandle = handle;
		SaveProject();
		return true;
	}

	void EditorLayer::CloseProject()
	{
		if (!Project::GetActive())
			return;

		if (m_SceneState != SceneState::Edit)
			OnSceneStop();
		if (m_PrefabEditMode)
			ExitPrefabEditMode(false);

		// Drop the scene's references into this project's assets before its asset manager goes away.
		NewScene();
		Project::SetActive(nullptr);
		MeshSource::SetGeometryCacheDirectory({});
		m_PanelManager->OnProjectChanged(nullptr);
	}

	void EditorLayer::SaveProject()
	{
		if (!Project::GetActive())
			return;

		std::filesystem::path projectFilePath = Project::GetActive()->GetProjectFilePath();
		if (projectFilePath.empty())
		{
			std::string filepath = FileDialogs::SaveFile("Lux Project (*.luxproj)\0*.luxproj\0");
			if (filepath.empty())
				return;

			projectFilePath = filepath;
		}

		if (Project::SaveActive(projectFilePath))
			AddRecentProject(projectFilePath);
	}

	void EditorLayer::SyncRuntimeExportWindowFromProject()
	{
		Ref<Project> project = Project::GetActive();
		if (!project)
			return;

		auto& runtime = project->GetConfig().RuntimeExport;
		const std::string gameName = runtime.GameName.empty() ? project->GetConfig().Name : runtime.GameName;
		std::memset(m_RuntimeExportGameNameBuffer, 0, sizeof(m_RuntimeExportGameNameBuffer));
		std::memcpy(m_RuntimeExportGameNameBuffer, gameName.data(), std::min(gameName.size(), sizeof(m_RuntimeExportGameNameBuffer) - 1));
		std::memset(m_RuntimeExportVersionBuffer, 0, sizeof(m_RuntimeExportVersionBuffer));
		std::memcpy(m_RuntimeExportVersionBuffer, runtime.Version.data(), std::min(runtime.Version.size(), sizeof(m_RuntimeExportVersionBuffer) - 1));
		m_RuntimeExportIcon = runtime.IconHandle;
	}

	void EditorLayer::RenderRuntimeExportWindow()
	{
		if (!m_ShowRuntimeExportWindow)
			return;

		Ref<Project> project = Project::GetActive();
		if (!project)
		{
			m_ShowRuntimeExportWindow = false;
			return;
		}

		ImGui::SetNextWindowSize(ImVec2(560.0f, 0.0f), ImGuiCond_Appearing);
		if (!ImGui::Begin("Export Runtime", &m_ShowRuntimeExportWindow, ImGuiWindowFlags_NoCollapse))
		{
			ImGui::End();
			return;
		}

		auto& config = project->GetConfig();
		auto& runtime = config.RuntimeExport;
		const bool building = m_RuntimeBuildJob.IsRunning();
		auto startBuild = [this, &runtime](bool buildRuntime, bool buildScripts)
		{
			m_RuntimeExportError.clear();
			if (!m_RuntimeBuildJob.Start(runtime.TargetConfig, buildRuntime, buildScripts))
				m_RuntimeExportError = m_RuntimeBuildJob.GetLastError();
		};

		auto syncRuntimeIconPath = [&runtime](AssetHandle iconHandle)
		{
			runtime.IconHandle = iconHandle;
			runtime.IconPath.clear();

			if (!iconHandle)
				return;

			if (Ref<EditorAssetManager> editorAssetManager = Project::GetEditorAssetManager())
			{
				const AssetMetadata metadata = editorAssetManager->GetMetadata(iconHandle);
				if (metadata.IsValid())
					runtime.IconPath = metadata.FilePath.generic_string();
			}
		};

		{
			// Settings stay put while a build runs: a waiting export has already taken them.
			ImGuiEx::ScopedDisable disableWhileBuilding(building);

			ImGuiEx::BeginPropertyGrid();
			if (ImGuiEx::Property("Game Name", m_RuntimeExportGameNameBuffer, sizeof(m_RuntimeExportGameNameBuffer)))
				runtime.GameName = m_RuntimeExportGameNameBuffer;
			if (ImGuiEx::Property("Version", m_RuntimeExportVersionBuffer, sizeof(m_RuntimeExportVersionBuffer)))
				runtime.Version = m_RuntimeExportVersionBuffer;

			int32_t width = static_cast<int32_t>(runtime.WindowWidth);
			if (ImGuiEx::Property("Window Width", width, 320, 16384))
				runtime.WindowWidth = static_cast<uint32_t>(std::max(width, 320));

			int32_t height = static_cast<int32_t>(runtime.WindowHeight);
			if (ImGuiEx::Property("Window Height", height, 240, 16384))
				runtime.WindowHeight = static_cast<uint32_t>(std::max(height, 240));

			ImGuiEx::Property("Fullscreen", runtime.Fullscreen);
			ImGuiEx::Property("VSync", runtime.VSync);
			ImGuiEx::Property("Obfuscate Exported Game", config.Obfuscation.Exports,
							  "Scrambles the asset pack, the shader pack and the project file in an export, so they cannot be opened in a viewer or text editor. Stops casual copying; it is not encryption, because the key travels with the game.");

			AssetHandle icon = runtime.IconHandle;
			ImGuiEx::PropertyAssetReferenceSettings iconSettings;
			iconSettings.ShowFullFilePath = true;
			if (ImGuiEx::PropertyAssetReference<Texture2D>("Icon", icon, "Optional PNG/JPG window icon copied beside exported runtime resources.", nullptr, iconSettings))
			{
				m_RuntimeExportIcon = icon;
				syncRuntimeIconPath(icon);
			}

			// An optional image the game shows while it starts (Windows).
			AssetHandle splash = 0;
			if (Ref<EditorAssetManager> editorAssetManager = Project::GetEditorAssetManager(); editorAssetManager && !runtime.SplashPath.empty())
				splash = editorAssetManager->GetAssetHandleFromFilePath(runtime.SplashPath);
			ImGuiEx::PropertyAssetReferenceSettings splashSettings;
			splashSettings.ShowFullFilePath = true;
			if (ImGuiEx::PropertyAssetReference<Texture2D>("Splash", splash, "Optional PNG/JPG shown in its own window while the game starts (Windows).", nullptr, splashSettings))
			{
				runtime.SplashPath.clear();
				if (Ref<EditorAssetManager> editorAssetManager = Project::GetEditorAssetManager(); editorAssetManager && splash)
				{
					const AssetMetadata metadata = editorAssetManager->GetMetadata(splash);
					if (metadata.IsValid())
						runtime.SplashPath = metadata.FilePath.generic_string();
				}
			}

			// The scene the game opens first: the same setting as Project Settings > General > Startup Scene.
			AssetHandle startScene = config.StartSceneHandle;
			ImGuiEx::PropertyAssetReferenceSettings startSceneSettings;
			startSceneSettings.ShowFullFilePath = true;
			if (ImGuiEx::PropertyAssetReference<Scene>("Start Scene", startScene, "The scene the exported game opens first.", nullptr, startSceneSettings))
			{
				config.StartSceneHandle = startScene;
				config.StartScene.clear();
				if (Ref<EditorAssetManager> editorAssetManager = Project::GetEditorAssetManager(); editorAssetManager && startScene)
				{
					const AssetMetadata metadata = editorAssetManager->GetMetadata(startScene);
					if (metadata.IsValid())
						config.StartScene = metadata.FilePath.generic_string();
				}
			}
			ImGuiEx::EndPropertyGrid();

			if (ImGui::BeginCombo("Target Config", RuntimeExportTargetToString(runtime.TargetConfig)))
			{
				for (RuntimeExportTarget target : s_RuntimeExportTargets)
				{
					const bool selected = runtime.TargetConfig == target;
					if (ImGui::Selectable(RuntimeExportTargetToString(target), selected))
						runtime.TargetConfig = target;
					if (selected)
						ImGui::SetItemDefaultFocus();
				}
				ImGui::EndCombo();
			}
		}

		ImGui::Spacing();
		ImGui::TextUnformatted("Export Preflight");
		ImGui::Separator();

		auto drawStatus = [](const char* label, bool ok, const std::string& okText, const char* failText)
		{
			ImGui::TextColored(ok ? ImGui::ColorConvertU32ToFloat4(Colors::Theme::signal) : ImGui::ColorConvertU32ToFloat4(Colors::Theme::textWarning),
				"%s: %s", label, ok ? okText.c_str() : failText);
		};

		std::error_code ec;
		// An installed editor (the release zip) has no source tree: it cannot build a player, so it exports
		// with the one it ships.
		const bool canBuildRuntime = !FindRepositoryRoot(project->GetProjectDirectory()).empty();
		const RuntimeExportTarget effectiveTarget = ResolveExportTarget(runtime.TargetConfig, project->GetProjectDirectory()).value_or(runtime.TargetConfig);
		const std::filesystem::path runtimeExe = GetRuntimeExecutablePath(effectiveTarget);
		const std::filesystem::path assetPack = Project::GetActiveAssetDirectory() / s_RuntimeAssetPackFile;
		const std::filesystem::path resources = FindEditorDirectory("Resources", project->GetProjectDirectory());
		const std::filesystem::path dotnet = FindEditorDirectory("DotNet", project->GetProjectDirectory());
		const std::filesystem::path scriptModule = Project::GetActiveScriptModuleFilePath();
		const std::filesystem::path scriptProject = ResolveScriptProjectFile(project);
		const bool startupSceneUsesScripts = StartupSceneUsesScripts(project);
		const bool scriptModuleExists = config.ScriptModulePath.empty() || FileExists(scriptModule);
		const bool scriptModuleStale = !config.ScriptModulePath.empty() && scriptModuleExists && IsScriptModuleOutdated(scriptModule, scriptProject);

		drawStatus("Startup Scene", config.StartSceneHandle != 0, "set", "missing");
		drawStatus("Startup Scene Uses Scripts", true, startupSceneUsesScripts ? "yes" : "no", "");
		drawStatus(RuntimeExport::RuntimeExeName, !runtimeExe.empty(), runtimeExe.string(), "missing");
		if (effectiveTarget != runtime.TargetConfig)
			ImGui::TextDisabled("This install ships the %s player, so that is the one this export uses.", RuntimeExportTargetToString(effectiveTarget));
		drawStatus("AssetPack.lap", std::filesystem::exists(assetPack, ec), "created", "will be created during export");
		drawStatus("Resources", !resources.empty(), resources.string(), "missing");
		if (config.ScriptModulePath.empty())
			ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(Colors::Theme::signal), "Script Module: optional");
		else if (!scriptModuleExists)
			ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(Colors::Theme::textWarning), "Script Module: missing");
		else
			ImGui::TextColored(scriptModuleStale ? ImGui::ColorConvertU32ToFloat4(Colors::Theme::textWarning) : ImGui::ColorConvertU32ToFloat4(Colors::Theme::signal),
				"Script Module: %s", scriptModuleStale ? "stale" : "found");
		drawStatus("DotNet", !dotnet.empty(), dotnet.string(), "missing");
		ImGui::TextWrapped("Audio: every Sound, Sound Bank and clip is packed into the asset pack. Export stops on audio validation errors.");

		ImGui::Spacing();
		{
			ImGuiEx::ScopedDisable disableWhileBuilding(building);
			{
				// Needs the engine source; an installed editor ships the player prebuilt.
				ImGuiEx::ScopedDisable noSource(!canBuildRuntime);
				if (ImGui::Button("Build Runtime"))
					startBuild(true, false);
			}
			if (!canBuildRuntime && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("Building the player needs the engine source. This install ships a prebuilt one.");

			ImGui::SameLine();
			if (ImGui::Button("Build Scripts"))
				startBuild(false, true);
		}

		// A Build button's build; an export's build shows in the export overlay instead.
		if (building && !m_PendingRuntimeExport)
		{
			ImGui::TextUnformatted(m_RuntimeBuildJob.GetStatusText().c_str());
			// A negative fraction draws the indeterminate animation.
			ImGui::ProgressBar(-1.0f * static_cast<float>(ImGui::GetTime()), ImVec2(-FLT_MIN, 0.0f), "");
		}

		ImGui::Separator();
		if (!m_RuntimeExportError.empty())
			ImGui::TextWrapped("%s", m_RuntimeExportError.c_str());
		{
			ImGuiEx::ScopedDisable disableWhileBuilding(building);
			if (ImGui::Button("Export..."))
				ExportRuntimeNow();
			ImGui::SameLine();
			if (ImGui::Button("Export and Run"))
				ExportRuntimeNow({}, true);
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("Exports the game, then starts it.");
		}
		ImGui::SameLine();
		if (ImGui::Button("Cancel"))
			m_ShowRuntimeExportWindow = false;

		ImGui::End();
	}

	void EditorLayer::UI_RuntimeExportProgress()
	{
		if (m_PendingRuntimeExport && !ImGui::IsPopupOpen(s_RuntimeExportPopupID))
			ImGui::OpenPopup(s_RuntimeExportPopupID);

		const float scale = ImGui::GetStyle()._MainScale;
		const ImGuiViewport* viewport = ImGui::GetMainViewport();
		ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
		ImGui::SetNextWindowSize(ImVec2(k_ExportOverlayWidth * scale, 0.0f), ImGuiCond_Always);

		// A modal, so every editor window behind it ignores input until the export ends; OnEvent drops
		// the shortcuts and viewport input that do not go through ImGui.
		ImGuiEx::ScopedColour backdrop(ImGuiCol_ModalWindowDimBg, Colors::Theme::backdropDim);
		ImGuiEx::ScopedColour background(ImGuiCol_PopupBg, Colors::Theme::backgroundPopup);
		ImGuiEx::ScopedStyle rounding(ImGuiStyleVar_WindowRounding, k_ExportOverlayRounding * scale);   // modals round with WindowRounding, not PopupRounding
		ImGuiEx::ScopedStyle padding(ImGuiStyleVar_WindowPadding, ImVec2(k_ExportOverlayPadding.x * scale, k_ExportOverlayPadding.y * scale));
		const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings;
		if (!ImGui::BeginPopupModal(s_RuntimeExportPopupID, nullptr, flags))
			return;

		if (!m_PendingRuntimeExport)
		{
			ImGui::CloseCurrentPopup();
			ImGui::EndPopup();
			return;
		}

		const PendingRuntimeExport& pending = *m_PendingRuntimeExport;
		const char* targetName = RuntimeExportTargetToString(pending.Settings.TargetConfig);

		// The Lux mark beside the title, as on the startup splash.
		const float markSize = k_ExportOverlayMarkSize * scale;
		const ImVec2 markPos = ImGui::GetCursorScreenPos();
		ImGuiEx::Draw::LuxMark(ImGui::GetWindowDrawList(), markPos, markSize, Colors::Brand::ink, Colors::Brand::lux);
		ImGui::SetCursorScreenPos(ImVec2(markPos.x + markSize + k_ExportOverlayMarkGap * scale, markPos.y));
		ImGui::BeginGroup();
		{
			ImGuiEx::ScopedFont titleFont(ImGuiEx::Fonts::Get("BoldTitle"));
			ImGui::Text("Exporting %s", pending.Settings.GameName.c_str());
		}
		// PlatformExportLabel is the folder suffix ("-Windows-x86_64"); skip its dash.
		ImGui::TextDisabled("%s build, %s", targetName, RuntimeExport::PlatformExportLabel + 1);
		ImGui::EndGroup();
		ImGui::Dummy(ImVec2(0.0f, 8.0f * scale));

		// Compiling has no measurable progress, so its bar is indeterminate. Writing advances one step
		// per frame, and the label names the step the next frame runs.
		if (!pending.Writing)
		{
			ImGui::TextUnformatted("Compiling");
			ImGui::TextDisabled("%s", m_RuntimeBuildJob.GetStatusText().c_str());
			ImGui::ProgressBar(-1.0f * static_cast<float>(ImGui::GetTime()), ImVec2(-FLT_MIN, 0.0f), "");
		}
		else
		{
			const uint32_t stepCount = static_cast<uint32_t>(RuntimeExportStep::Count);
			const uint32_t step = std::min(pending.NextStep, stepCount - 1);
			ImGui::TextUnformatted("Packaging the game");
			ImGui::TextDisabled("%s...  (%u/%u)", s_RuntimeExportStepLabels[step], step + 1, stepCount);
			ImGui::ProgressBar(static_cast<float>(pending.NextStep) / static_cast<float>(stepCount), ImVec2(-FLT_MIN, 0.0f), "");
		}

		ImGui::Dummy(ImVec2(0.0f, 6.0f * scale));
		ImGui::TextDisabled("The editor is locked until the export finishes.");

		// Only the build can be walked away from: it finishes in the background. Writing is a few frames
		// of main-thread work and stopping it halfway would leave a partial package.
		if (!pending.Writing)
		{
			ImGui::Dummy(ImVec2(0.0f, 4.0f * scale));
			if (ImGui::Button("Cancel Export"))
				CancelPendingRuntimeExport();
		}

		ImGui::EndPopup();
	}

	void EditorLayer::CancelPendingRuntimeExport()
	{
		if (!m_PendingRuntimeExport)
			return;

		m_PendingRuntimeExport.reset();
		m_RuntimeBuildJob.Cancel();
		LUX_CONSOLE_LOG_WARN("Runtime export cancelled. Its script build is stopped; a Lux-Runtime build already running finishes first.");
	}

	void EditorLayer::UpdateRuntimeBuild()
	{
		// An export continues only while its project stays open.
		if (m_PendingRuntimeExport && m_PendingRuntimeExport->ExportedProject != Project::GetActive())
		{
			m_PendingRuntimeExport.reset();
			LUX_CONSOLE_LOG_WARN("Runtime export cancelled: the project changed while it was running.");
		}

		if (std::optional<RuntimeExport::RuntimeBuildResult> result = m_RuntimeBuildJob.Poll())
		{
			if (!m_PendingRuntimeExport)
			{
				// A Build button's build, or one whose export was cancelled.
				if (!result->Error.empty())
					m_RuntimeExportError = result->Error;
			}
			// As before the build moved off the main thread, a failed script build only stops an export
			// whose startup scene runs scripts.
			else if (result->RuntimeFailed || (result->ScriptsFailed && StartupSceneUsesScripts(m_PendingRuntimeExport->ExportedProject)))
			{
				m_PendingRuntimeExport.reset();
				m_RuntimeExportError = "Export stopped. " + result->Error;
			}
			else
			{
				// Writing starts next frame, once the overlay has drawn its first step.
				m_PendingRuntimeExport->Writing = true;
			}
			return;
		}

		if (!m_PendingRuntimeExport || !m_PendingRuntimeExport->Writing)
			return;

		PendingRuntimeExport& pending = *m_PendingRuntimeExport;
		const auto step = static_cast<RuntimeExportStep>(pending.NextStep);
		if (!RunRuntimeExportStep(pending, step))
		{
			m_RuntimeExportError = std::format("Export failed during \"{}\". The Log panel has the reason.", s_RuntimeExportStepLabels[pending.NextStep]);
			m_PendingRuntimeExport.reset();
			return;
		}

		if (++pending.NextStep == static_cast<uint32_t>(RuntimeExportStep::Count))
		{
			m_LastRuntimeExportRoot = pending.ExportRoot;
			m_LastRuntimeExportExecutable = pending.ExportedExe;
			m_PendingRuntimeExport.reset();
			m_ShowRuntimeExportWindow = false;
		}
	}

	void EditorLayer::ExportRuntime()
	{
		if (!Project::GetActive())
		{
			LUX_CONSOLE_LOG_ERROR("No active project to export.");
			return;
		}

		SyncRuntimeExportWindowFromProject();
		m_RuntimeExportError.clear();
		m_ShowRuntimeExportWindow = true;
	}

	void EditorLayer::ExportRuntimeNow(const std::filesystem::path& targetFolder, bool runWhenDone)
	{
		m_RuntimeExportError.clear();
		m_LastRuntimeExportRoot.clear();
		m_LastRuntimeExportExecutable.clear();
		if (!targetFolder.empty())
		{
			std::error_code ec;
			const bool exists = std::filesystem::exists(targetFolder, ec);
			const bool empty = !exists || std::filesystem::is_empty(targetFolder, ec);
			if (ec || !targetFolder.is_absolute() || !empty)
			{
				m_RuntimeExportError = "Automated export requires an absolute, empty destination: " + targetFolder.string();
				LUX_CORE_ERROR_TAG("Editor", "{}", m_RuntimeExportError);
				return;
			}
		}
		Ref<Project> project = Project::GetActive();
		if (!project)
		{
			LUX_CONSOLE_LOG_ERROR("No active project to export.");
			return;
		}

		if (m_SceneState != SceneState::Edit)
			OnSceneStop();

		// The first obfuscated export makes the project's key, and the project keeps it so later exports agree.
		if (auto& obfuscation = project->GetConfig().Obfuscation; obfuscation.Exports && !obfuscation.ParsedKey())
			obfuscation.Key = Obfuscation::Key::Generate().ToHex();

		SaveScene();
		SaveProject();

		const std::filesystem::path selectedFolder = targetFolder.empty()
			? FileSystem::OpenFolderDialog(project->GetProjectDirectory().string().c_str()) : targetFolder;
		if (selectedFolder.empty())
			return;

		ProjectRuntimeExportSettings runtimeSettings = project->GetConfig().RuntimeExport;
		if (runtimeSettings.GameName.empty())
			runtimeSettings.GameName = project->GetConfig().Name;
		runtimeSettings.WindowWidth = std::max<uint32_t>(runtimeSettings.WindowWidth, 320);
		runtimeSettings.WindowHeight = std::max<uint32_t>(runtimeSettings.WindowHeight, 240);

		// Before any build, so a blocked export fails without waiting a minute for one. The overlay
		// locks the editor from here on, so nothing these checks read can change before the export
		// writes.
		if (!ValidateRuntimeExportAudio(project))
			return;

		// An installed editor has no source to build a player from, so it uses the one it ships, whatever
		// configuration the project last picked.
		const std::optional<RuntimeExportTarget> resolvedTarget = ResolveExportTarget(runtimeSettings.TargetConfig, project->GetProjectDirectory());
		if (!resolvedTarget)
		{
			m_RuntimeExportError = std::format("Export stopped. No {} player was found: this install has no Runtime folder and no engine source to build one from.",
				RuntimeExport::RuntimeExeName);
			LUX_CONSOLE_LOG_ERROR("{}", m_RuntimeExportError);
			return;
		}
		if (*resolvedTarget != runtimeSettings.TargetConfig)
			LUX_CONSOLE_LOG_INFO("No {} player available here; exporting with the {} player this install ships.",
				RuntimeExportTargetToString(runtimeSettings.TargetConfig), RuntimeExportTargetToString(*resolvedTarget));
		runtimeSettings.TargetConfig = *resolvedTarget;

		const RuntimeExportTarget targetConfig = runtimeSettings.TargetConfig;
		const std::filesystem::path runtimeExe = GetRuntimeExecutablePath(targetConfig);
		const std::filesystem::path repositoryRoot = FindRepositoryRoot(project->GetProjectDirectory());

		const bool buildRuntime = runtimeExe.empty() || (!repositoryRoot.empty() && IsRuntimeExecutableOutdated(runtimeExe, repositoryRoot));
		if (buildRuntime)
			LUX_CONSOLE_LOG_INFO("Lux-Runtime ({}) is missing or older than runtime sources. Building before export...", RuntimeExportTargetToString(targetConfig));

		const std::filesystem::path scriptModule = Project::GetActiveScriptModuleFilePath();
		const std::filesystem::path scriptProject = ResolveScriptProjectFile(project);
		const bool buildScripts = !project->GetConfig().ScriptModulePath.empty() && FileExists(scriptProject) && IsScriptModuleOutdated(scriptModule, scriptProject);
		if (buildScripts)
			LUX_CONSOLE_LOG_INFO("Script module is missing or stale. Building scripts before asset pack creation...");

		if ((buildRuntime || buildScripts) && !m_RuntimeBuildJob.Start(targetConfig, buildRuntime, buildScripts))
		{
			m_RuntimeExportError = "Export stopped. " + m_RuntimeBuildJob.GetLastError();
			return;
		}

		// UpdateRuntimeBuild writes the export once any build has finished.
		m_PendingRuntimeExport = PendingRuntimeExport{ project, selectedFolder, runtimeSettings };
		m_PendingRuntimeExport->Writing = !buildRuntime && !buildScripts;
		m_PendingRuntimeExport->OpenFolderWhenDone = targetFolder.empty() && !runWhenDone;
		m_PendingRuntimeExport->RunWhenDone = runWhenDone;
	}

	bool EditorLayer::ValidateRuntimeExportAudio(const Ref<Project>& project)
	{
		// Each clip's audio goes into the asset pack (AudioAssetSerializer); nothing else to prepare.
		const auto audioValidation = AudioValidation::ValidateProject(*project, m_EditorScene.Raw());
		audioValidation.Log();
		if (audioValidation.HasErrors())
		{
			// Keep the reason in the export window even when the engine log is not visible.
			m_RuntimeExportError = "Export blocked by audio validation:\n";
			for (const auto& issue : audioValidation.Issues)
				if (issue.Severity == AudioValidationSeverity::Error)
					m_RuntimeExportError += std::format("{}: {}\n", issue.Location, issue.Message);
			m_RuntimeExportError += "All registered scenes and prefabs are checked, including scenes other than the startup scene.";
			return false;
		}

		return true;
	}

	bool EditorLayer::RunRuntimeExportStep(PendingRuntimeExport& pending, RuntimeExportStep step)
	{
		static_assert(std::size(s_RuntimeExportStepLabels) == static_cast<size_t>(RuntimeExportStep::Count), "one label per runtime export step");

		std::error_code ec;
		const Ref<Project>& project = pending.ExportedProject;
		const ProjectRuntimeExportSettings& runtimeSettings = pending.Settings;
		const RuntimeExportTarget targetConfig = runtimeSettings.TargetConfig;
		// Resolved by the Prepare step, used by the steps after it.
		std::filesystem::path& runtimeExe = pending.RuntimeExe;
		std::filesystem::path& resourcesSource = pending.ResourcesSource;
		std::filesystem::path& dotnetSource = pending.DotNetSource;
		std::filesystem::path& scriptModule = pending.ScriptModule;
		std::filesystem::path& exportRoot = pending.ExportRoot;
		std::filesystem::path& exportAssets = pending.ExportAssets;
		std::filesystem::path& exportedExe = pending.ExportedExe;
		std::string& buildName = pending.BuildName;

		switch (step)
		{
		case RuntimeExportStep::Prepare:
		{
			// Every graph in the project, not only the loaded ones, goes into the surface shaders before
			// the asset pack records graph indices; the shaders recompile before the ShaderPack step.
			MaterialGraphRegistry::ScanProject();
			runtimeExe = GetRuntimeExecutablePath(targetConfig);

			scriptModule = Project::GetActiveScriptModuleFilePath();
			const std::filesystem::path scriptProject = ResolveScriptProjectFile(project);
			const bool startupSceneUsesScripts = StartupSceneUsesScripts(project);

			resourcesSource = FindEditorDirectory("Resources", project->GetProjectDirectory());
			dotnetSource = FindEditorDirectory("DotNet", project->GetProjectDirectory());
			const bool hasStartupScene = project->GetConfig().StartSceneHandle != 0;
			const bool hasRuntimeExe = FileExists(runtimeExe);
			const bool hasResources = !resourcesSource.empty();
			const bool hasDotNet = !dotnetSource.empty();
			const bool hasScriptModule = project->GetConfig().ScriptModulePath.empty() || FileExists(scriptModule);
			const bool scriptModuleStale = !project->GetConfig().ScriptModulePath.empty() && hasScriptModule && IsScriptModuleOutdated(scriptModule, scriptProject);

			LUX_CONSOLE_LOG_INFO("Runtime export preflight:");
			LUX_CONSOLE_LOG_INFO("  Startup Scene: {}", hasStartupScene ? "set" : "missing");
			LUX_CONSOLE_LOG_INFO("  Startup Scene Uses Scripts: {}", startupSceneUsesScripts ? "yes" : "no");
			LUX_CONSOLE_LOG_INFO("  {}: {}", RuntimeExport::RuntimeExeName, hasRuntimeExe ? runtimeExe.string() : "missing");
			LUX_CONSOLE_LOG_INFO("  Resources: {}", hasResources ? resourcesSource.string() : "missing");
			if (project->GetConfig().ScriptModulePath.empty())
				LUX_CONSOLE_LOG_INFO("  Script Module: optional");
			else if (!hasScriptModule)
				LUX_CONSOLE_LOG_INFO("  Script Module: missing ({})", scriptModule.string());
			else
				LUX_CONSOLE_LOG_INFO("  Script Module: {} ({})", scriptModuleStale ? "stale" : "found", scriptModule.string());
			LUX_CONSOLE_LOG_INFO("  DotNet: {}", hasDotNet ? dotnetSource.string() : "missing");

			if (!hasStartupScene || !hasRuntimeExe || !hasResources)
			{
				LUX_CONSOLE_LOG_ERROR("Runtime export preflight failed. Set a Startup Scene and make sure Lux-Runtime and Resources are available.");
				return false;
			}

			if (startupSceneUsesScripts && (!hasScriptModule || scriptModuleStale))
			{
				LUX_CONSOLE_LOG_ERROR("Runtime export preflight failed. Startup Scene uses scripts, but the script module is {}.", hasScriptModule ? "stale" : "missing");
				return false;
			}

			if (!hasScriptModule)
				LUX_CONSOLE_LOG_WARN("Script module is missing. Export will continue because the Startup Scene does not use scripts.");
			if (!hasDotNet)
				LUX_CONSOLE_LOG_WARN("DotNet directory (Coral.Managed) is missing. Export will continue, but scripting will not run.");

			buildName = SanitizeBuildName(runtimeSettings.GameName.empty() ? project->GetConfig().Name : runtimeSettings.GameName);
			exportRoot = pending.Folder / (buildName + RuntimeExport::PlatformExportLabel);
			exportAssets = exportRoot / RuntimeExport::DataFolder / "Assets";
#ifdef LUX_PLATFORM_LINUX
			exportedExe = exportRoot / buildName;
#else
			exportedExe = exportRoot / (buildName + ".exe");
#endif

			// Start from an empty folder so files a previous export shipped (deleted shaders, old
			// runtimes' folders, logs from test runs) do not survive into this one. Only a folder a
			// previous export produced is wiped; anything else is left alone and the export stops.
			if (std::filesystem::exists(exportRoot, ec) && !std::filesystem::is_empty(exportRoot, ec))
			{
				// Also the layout before Data/, so re-exporting over an older export still works.
				if (!std::filesystem::exists(exportAssets / RuntimeExport::RuntimeProjectFile, ec)
					&& !std::filesystem::exists(exportRoot / "Assets" / RuntimeExport::RuntimeProjectFile, ec))
				{
					LUX_CONSOLE_LOG_ERROR("Export folder '{}' already exists and is not a previous Lux export. Choose an empty folder, or remove it first.", exportRoot.string());
					return false;
				}

				std::filesystem::remove_all(exportRoot, ec);
				if (ec)
				{
					LUX_CONSOLE_LOG_ERROR("Failed to clear previous export '{}': {}. Close the exported game if it is running.", exportRoot.string(), ec.message());
					return false;
				}
				LUX_CONSOLE_LOG_INFO("Cleared previous export: {}", exportRoot.string());
			}

			std::filesystem::create_directories(exportAssets, ec);
			if (ec)
			{
				LUX_CONSOLE_LOG_ERROR("Failed to create export directory '{}': {}", exportRoot.string(), ec.message());
				return false;
			}
			return true;
		}

		case RuntimeExportStep::AssetPack:
		{
			std::atomic<float> assetPackProgress = 0.0f;
			Ref<AssetPack> assetPack = AssetPack::CreateFromActiveProject(assetPackProgress);
			if (!assetPack)
			{
				LUX_CONSOLE_LOG_ERROR("Runtime export failed while building the asset pack.");
				return false;
			}
			return true;
		}

		case RuntimeExportStep::RuntimeProject:
		{
			ProjectSerializer serializer(project);
			const std::filesystem::path runtimeProjectFile = exportAssets / s_RuntimeProjectFile;
			if (!serializer.SerializeRuntime(runtimeProjectFile, {}))
			{
				LUX_CONSOLE_LOG_ERROR("Runtime export failed while writing '{}'.", runtimeProjectFile.string());
				return false;
			}

			if (!CopyFileIfExists(Project::GetActiveAssetDirectory() / s_RuntimeAssetPackFile, exportAssets / s_RuntimeAssetPackFile, true))
				return false;
			LUX_CONSOLE_LOG_INFO("  AssetPack.lap: created");

			// Baked lightmaps are read by convention from <project directory>/Lightmaps/ at runtime (LightmapData::PathForScene).
			const std::filesystem::path lightmaps = Project::GetActiveAssetDirectory() / "Lightmaps";
			if (std::filesystem::is_directory(lightmaps, ec))
			{
				std::filesystem::copy(lightmaps, exportAssets / "Lightmaps", std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing, ec);
				if (ec)
				{
					LUX_CONSOLE_LOG_ERROR("Runtime export failed while copying the lightmaps: {}", ec.message());
					return false;
				}
				LUX_CONSOLE_LOG_INFO("  Lightmaps: copied");
			}

			// A generated world reads its scanned pictures from <project directory>/World/ (Terrain).
			const std::filesystem::path worldPictures = Project::GetActiveAssetDirectory() / "World";
			if (std::filesystem::is_directory(worldPictures, ec))
			{
				std::filesystem::copy(worldPictures, exportAssets / "World", std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing, ec);
				if (ec)
				{
					LUX_CONSOLE_LOG_ERROR("Runtime export failed while copying the world pictures: {}", ec.message());
					return false;
				}
				LUX_CONSOLE_LOG_INFO("  World pictures: copied");
			}
			return true;
		}

		case RuntimeExportStep::Executable:
		{
			if (!CopyFileIfExists(runtimeExe, exportedExe, true))
			{
				LUX_CONSOLE_LOG_WARN("Build the Lux-Runtime project once before exporting a standalone executable.");
				return false;
			}

			const std::filesystem::path runtimeDirectory = runtimeExe.parent_path();
			if (!runtimeDirectory.empty() && std::filesystem::exists(runtimeDirectory, ec))
			{
#ifdef LUX_PLATFORM_WINDOWS
				const char* watchdog = "Lux-Watchdog.exe";
#else
				const char* watchdog = "Lux-Watchdog";
#endif
				// Crash reports for players. A player built on its own has none beside it; the editor's own is the same program.
				std::filesystem::path watchdogSource = runtimeDirectory / watchdog;
				if (!RuntimeExport::FileExists(watchdogSource))
					watchdogSource = FileSystem::GetExecutablePath().parent_path() / watchdog;
				if (!RuntimeExport::FileExists(watchdogSource))
					LUX_CONSOLE_LOG_WARN("{} was not found: this export writes no crash reports.", watchdog);
				else if (!CopyFileIfExists(watchdogSource, exportRoot / watchdog, true))
					return false;
				if (targetConfig != RuntimeExportTarget::Dist)
				{
					for (const auto* filename : { "NRD-LICENSE.txt", "DLSS-LICENSE.txt" })
					{
						const auto notice = runtimeDirectory / filename;
						if (RuntimeExport::FileExists(notice) && !CopyFileIfExists(notice, exportRoot / filename, true))
							return false;
					}
				}
#ifdef LUX_PLATFORM_LINUX
				const std::filesystem::path libDir = exportRoot / "lib";
				for (const auto& sourceDirectory : { runtimeDirectory, runtimeDirectory / "lib" })
				{
					// A player with no vendored libraries (the Dist player) has no lib/ at all.
					if (!std::filesystem::is_directory(sourceDirectory, ec))
					{
						ec.clear();
						continue;
					}
					for (std::filesystem::directory_iterator it(sourceDirectory, ec), end; !ec && it != end; it.increment(ec))
					{
						const bool regularFile = it->is_regular_file(ec);
						if (ec)
							break;
						if (!regularFile)
							continue;

						const std::string filename = it->path().filename().string();
						if (filename.find(".so") != std::string::npos && RuntimeExport::ShipsLibrary(filename, targetConfig) &&
							!CopyFileIfExists(it->path(), libDir / it->path().filename(), true))
							return false;
					}
					if (ec)
					{
						LUX_CORE_ERROR_TAG("Project", "Cannot enumerate runtime libraries at '{}': {}", sourceDirectory.string(), ec.message());
						return false;
					}
				}
#else
				for (const auto& entry : std::filesystem::directory_iterator(runtimeDirectory, ec))
				{
					if (!entry.is_regular_file(ec))
						continue;

					const std::filesystem::path extension = entry.path().extension();
					if (!RuntimeExport::ShipsLibrary(entry.path().filename().string(), targetConfig))
						continue;
					if (extension == ".dll" || (extension == ".pdb" && targetConfig != RuntimeExportTarget::Dist))
						CopyFileIfExists(entry.path(), exportRoot / entry.path().filename());
				}
#endif
			}
			return true;
		}

		case RuntimeExportStep::Resources:
			// The game reads its own Assets/ShaderPack.lsp, never the editor's engine pack. A Dist player
			// cannot compile, so its export ships no shader sources either; Debug/Release players keep them,
			// because a project setting that differs from Renderer::Init's macro defaults recompiles at startup.
			if (resourcesSource.empty())
			{
				LUX_CONSOLE_LOG_ERROR("Runtime export could not find the editor Resources directory.");
				return false;
			}
			if (targetConfig == RuntimeExportTarget::Dist)
				return CopyDirectoryRecursive(resourcesSource, exportRoot / RuntimeExport::DataFolder / "Resources", true, { "ShaderPack.lsp", "ShaderPack.lsp.stamp", "Shaders", "Docs", "Templates" });
			// Docs (the editor's manual) and Templates (its new-project templates) are never read by a game.
			return CopyDirectoryRecursive(resourcesSource, exportRoot / RuntimeExport::DataFolder / "Resources", false, { "ShaderPack.lsp", "ShaderPack.lsp.stamp", "Docs", "Templates" });

		case RuntimeExportStep::ShaderPack:
			// Judged by the engine version that wrote it (ShaderPack::Evaluate), so nothing else ships with it.
			return WriteRuntimeShaderPack(exportAssets / s_RuntimeShaderPackFile);

		case RuntimeExportStep::Scripts:
			if (!dotnetSource.empty() && !CopyDirectoryRecursive(dotnetSource, exportRoot / RuntimeExport::DataFolder / "DotNet", targetConfig == RuntimeExportTarget::Dist))
				return false;

			if (std::filesystem::exists(scriptModule, ec))
			{
				CopyFileIfExists(scriptModule, exportAssets / project->GetConfig().ScriptModulePath);

				// The game's scripts need .NET 10; ship it so players install nothing.
				const std::filesystem::path dotNetRoot = RuntimeExport::FindDotNetRoot();
				std::string dotNetError = "No .NET installation was found.";
				if (dotNetRoot.empty() || !RuntimeExport::BundleDotNetRuntime(dotNetRoot, exportRoot / RuntimeExport::DataFolder / "DotNet" / RuntimeExport::BundledDotNetFolder, dotNetError))
				{
					LUX_CONSOLE_LOG_ERROR("Runtime export could not bundle the .NET runtime the game's scripts need: {}", dotNetError);
					return false;
				}
			}
			return true;

		case RuntimeExportStep::Finish:
		{
			std::filesystem::path runtimeIconPath;
			if (std::filesystem::path iconSource = ResolveRuntimeIconSource(runtimeSettings); !iconSource.empty())
			{
				if (FileExists(iconSource))
				{
					const std::filesystem::path iconFilename = "Icon" + iconSource.extension().string();
					const std::filesystem::path exportedIconPath = exportRoot / RuntimeExport::DataFolder / "Resources" / "Runtime" / iconFilename;
					if (CopyFileIfExists(iconSource, exportedIconPath))
						runtimeIconPath = std::filesystem::path("..") / "Resources" / "Runtime" / iconFilename;
				}
				else
				{
					LUX_CONSOLE_LOG_WARN("Configured runtime icon is missing: {}", iconSource.string());
				}
			}

			std::filesystem::path runtimeSplashPath;
			if (!runtimeSettings.SplashPath.empty())
			{
				const std::filesystem::path splashSource = Project::GetActiveAssetDirectory() / runtimeSettings.SplashPath;
				const std::filesystem::path splashFilename = "Splash" + splashSource.extension().string();
				if (FileExists(splashSource) && CopyFileIfExists(splashSource, exportRoot / RuntimeExport::DataFolder / "Resources" / "Runtime" / splashFilename))
					runtimeSplashPath = std::filesystem::path("..") / "Resources" / "Runtime" / splashFilename;
				else
					LUX_CONSOLE_LOG_WARN("Configured splash image is missing: {}", splashSource.string());
			}

			if (!WriteRuntimeSettingsFile(exportAssets / "RuntimeSettings.yaml", runtimeSettings, runtimeIconPath, runtimeSplashPath))
				return false;

			// The game's name, version and icon on the executable itself (Windows). A failure leaves a working
			// game that shows as Lux-Runtime, so it is a warning.
			{
				std::string brandingWarning;
				if (!RuntimeExport::BrandExecutable(exportedExe, ResolveRuntimeIconSource(runtimeSettings), runtimeSettings.GameName, runtimeSettings.Version, brandingWarning))
					LUX_CONSOLE_LOG_WARN("Could not set the executable's name and icon: the game still runs, but shows as the default player.");
				if (!brandingWarning.empty())
					LUX_CONSOLE_LOG_WARN("{}", brandingWarning);
			}

			// The key goes in after branding, which rewrites the executable's resource section.
			if (const std::optional<Obfuscation::Key> key = project->GetConfig().Obfuscation.ExportKey())
			{
				std::string patchError;
				if (!Obfuscation::PatchExecutable(exportedExe, *key, patchError))
				{
					LUX_CONSOLE_LOG_ERROR("Runtime export could not place the obfuscation key: {}", patchError);
					return false;
				}
				LUX_CONSOLE_LOG_INFO("  Obfuscation: asset pack, shader pack and runtime project scrambled");
			}

#ifdef LUX_PLATFORM_LINUX
			std::filesystem::permissions(exportedExe,
				std::filesystem::perms::owner_exec | std::filesystem::perms::group_exec | std::filesystem::perms::others_exec,
				std::filesystem::perm_options::add, ec);

			{
				const std::filesystem::path launchScript = exportRoot / ("run-" + buildName + ".sh");
				std::ofstream script(launchScript);
				if (script.is_open())
				{
					script << "#!/bin/sh\n";
					script << "SCRIPT_DIR=\"$(cd \"$(dirname \"$0\")\" && pwd)\"\n";
					script << "export LD_LIBRARY_PATH=\"$SCRIPT_DIR/lib:$LD_LIBRARY_PATH\"\n";
					script << "exec \"$SCRIPT_DIR/" << buildName << "\" \"$@\"\n";
					script.close();
					std::filesystem::permissions(launchScript,
						std::filesystem::perms::owner_exec | std::filesystem::perms::group_exec | std::filesystem::perms::others_exec,
						std::filesystem::perm_options::add, ec);
				}
			}

			{
				const std::filesystem::path desktopFile = exportRoot / (buildName + ".desktop");
				std::ofstream desktop(desktopFile);
				if (desktop.is_open())
				{
					desktop << "[Desktop Entry]\n";
					desktop << "Type=Application\n";
					desktop << "Name=" << runtimeSettings.GameName << "\n";
					desktop << "Exec=run-" << buildName << ".sh\n";
					if (!runtimeIconPath.empty())
						desktop << "Icon=" << (exportAssets / runtimeIconPath).lexically_normal().string() << "\n";
					desktop << "Terminal=false\n";
					desktop << "Categories=Game;\n";
				}
			}
#endif

			LUX_CONSOLE_LOG_INFO("Runtime export complete: {}", exportRoot.string());
			if (pending.OpenFolderWhenDone)
				FileSystem::OpenDirectoryInExplorer(exportRoot);
			if (pending.RunWhenDone)
				LaunchExportedGame(exportedExe);
			return true;
		}

		case RuntimeExportStep::Count:
			break;
		}

		LUX_CORE_VERIFY(false, "Unknown runtime export step");
		return false;
	}

	void EditorLayer::NewScene()
	{
		m_EditorScene = CreateRef<Scene>();
		m_EditorScene->EnsureCloudLayer();
		m_ActiveScene = m_EditorScene;
		m_PanelManager->SetSceneContext(m_ActiveScene);
		m_EditorScenePath = std::filesystem::path();
		ResetUndoHistory();
		m_EntityBookmarks.clear();   // bookmarks are per-scene UUIDs
		OfferRecovery({});

		if (m_EditorViewport)
		{
			m_EditorViewport->SetScene(m_ActiveScene);
			m_EditorViewport->SyncSceneViewport(m_ActiveScene);
			m_Framebuffer = m_EditorViewport->GetFramebuffer();
			m_SceneRenderer = m_EditorViewport->GetSceneRenderer();
		}

		if (m_SceneRendererPanel)
			m_SceneRendererPanel->SetContext(m_SceneRenderer);
		if (m_RendererDebuggerPanel)
			m_RendererDebuggerPanel->SetContext(m_SceneRenderer);
		if (m_ProfilerPanel)
			m_ProfilerPanel->SetContext(m_SceneRenderer);
		if (m_CloudDebugPanel)
			m_CloudDebugPanel->SetContext(m_SceneRenderer);
	}

	void EditorLayer::OpenScene()
	{
	}

	void EditorLayer::OpenScene(AssetHandle handle)
	{
		LUX_CORE_ASSERT(handle);
		Timer openTimer;

		if (m_SceneState != SceneState::Edit)
			OnSceneStop();

		// Saving writes the file, not the cached asset: reload it if the file is newer, or reopening a scene
		// saved this session brings back the version first loaded (and a save would then overwrite the file).
		AssetManager::EnsureCurrent(handle);
		Ref<Scene> readOnlyScene = AssetManager::GetAsset<Scene>(handle);
		if (!readOnlyScene)
		{
			LUX_CORE_ERROR("Failed to open scene asset {0}; scene could not be loaded or uses an incompatible schema.", handle);
			return;
		}

		Ref<Scene> newScene = Scene::Copy(readOnlyScene);
		if (!newScene)
		{
			LUX_CORE_ERROR("Failed to open scene asset {0}; scene copy failed.", handle);
			return;
		}
		// Prefabs edited while this scene was closed: their instances catch up with the hierarchy.
		newScene->SyncAllPrefabInstances();

		ApplyEditorScene(newScene, Project::GetActive()->GetEditorAssetManager()->GetFilePath(handle));
		OfferRecovery(m_EditorScenePath);

		// Scene-open cost is a tracked budget (docs/YAML_MIGRATION_PLAN.md); logged without Tracy.
		LUX_CORE_INFO_TAG("Editor", "Opened scene '{}' in {:.0f} ms", newScene->GetName(), openTimer.ElapsedMillis());
	}

	void EditorLayer::ApplyEditorScene(Ref<Scene> scene, const std::filesystem::path& path)
	{
		m_EditorScene = scene;
		m_EditorScene->EnsureCloudLayer();
		m_ActiveScene = m_EditorScene;
		m_PanelManager->SetSceneContext(m_EditorScene);
		m_EditorScenePath = path;

		if (m_EditorViewport)
		{
			m_EditorViewport->SetScene(m_ActiveScene);
			m_EditorViewport->SyncSceneViewport(m_ActiveScene);
			m_Framebuffer = m_EditorViewport->GetFramebuffer();
			m_SceneRenderer = m_EditorViewport->GetSceneRenderer();
		}

		if (m_SceneRendererPanel)
			m_SceneRendererPanel->SetContext(m_SceneRenderer);
		if (m_RendererDebuggerPanel)
			m_RendererDebuggerPanel->SetContext(m_SceneRenderer);
		if (m_ProfilerPanel)
			m_ProfilerPanel->SetContext(m_SceneRenderer);
		if (m_CloudDebugPanel)
			m_CloudDebugPanel->SetContext(m_SceneRenderer);

		ResetUndoHistory();
		m_EntityBookmarks.clear();   // bookmarks are per-scene UUIDs
	}

	void EditorLayer::EnterPrefabEditMode(AssetHandle prefabHandle)
	{
		if (m_PrefabEditMode)   // no nesting for now
			return;
		if (m_SceneState != SceneState::Edit)
			OnSceneStop();

		Ref<Prefab> prefab = AssetManager::GetAsset<Prefab>(prefabHandle);
		if (!prefab || !prefab->GetScene())
		{
			LUX_CORE_ERROR("Cannot edit prefab {0}: it could not be loaded.", prefabHandle);
			return;
		}

		// Remember where to return, then edit a copy of the prefab's scene (Scene::Copy preserves
		// UUIDs, so the instances' PrefabComponent links survive the save round-trip).
		m_PreFocusScene = m_EditorScene;
		m_PreFocusScenePath = m_EditorScenePath;
		m_PreFocusSceneChanged = m_SceneChangedSinceAutosave;

		m_PrefabEditMode = true;
		m_EditingPrefabHandle = prefabHandle;
		m_EditingPrefabName = Project::GetEditorAssetManager()->GetMetadata(prefabHandle).FilePath.stem().string();
		m_EditingPrefabBaseName = prefab->IsVariant()
			? Project::GetEditorAssetManager()->GetMetadata(prefab->GetBasePrefab()).FilePath.stem().string()
			: std::string{};

		ApplyEditorScene(Scene::Copy(prefab->GetScene()), {});
	}

	void EditorLayer::SavePrefabEdits()
	{
		if (!m_PrefabEditMode)
			return;

		Ref<Prefab> prefab = AssetManager::GetAsset<Prefab>(m_EditingPrefabHandle);
		if (!prefab)
			return;

		// Propagate before reload, while the cached prefab still holds the pre-edit (old) values.
		Ref<Scene> oldPrefabScene = prefab->GetScene();
		if (m_PreFocusScene && oldPrefabScene)
			m_PreFocusScene->PropagatePrefabEdits(m_EditingPrefabHandle, oldPrefabScene, m_EditorScene);

		// Base→variant inheritance: refresh variant assets derived from this prefab.
		if (oldPrefabScene)
			PropagateToVariants(m_EditingPrefabHandle, oldPrefabScene, m_EditorScene);

		const std::filesystem::path path = Project::GetEditorAssetManager()->GetFileSystemPath(m_EditingPrefabHandle);
		PrefabSerializer::WritePrefabFile(path, m_EditorScene, prefab->GetBasePrefab());
		AssetManager::ReloadData(m_EditingPrefabHandle);   // cache now reflects the saved prefab
		LUX_CONSOLE_LOG_INFO("Saved prefab '{}'", m_EditingPrefabName);
	}

	void EditorLayer::PropagateToVariants(AssetHandle baseHandle, Ref<Scene> oldBase, Ref<Scene> newBase)
	{
		if (!oldBase || !newBase)
			return;

		for (AssetHandle handle : AssetManager::GetAllAssetsWithType<Prefab>())
		{
			if (handle == baseHandle)
				continue;

			Ref<Prefab> variant = AssetManager::GetAsset<Prefab>(handle);
			if (!variant || variant->GetBasePrefab() != baseHandle || !variant->GetScene())
				continue;

			// A variant shares the base's entity UUIDs (it was copied from it), so un-overridden
			// entities adopt the base edit; overridden ones are kept.
			Ref<Scene> variantScene = variant->GetScene();
			variantScene->AdoptPrefabBaseEdits(oldBase, newBase);

			const std::filesystem::path variantPath = Project::GetEditorAssetManager()->GetFileSystemPath(handle);
			PrefabSerializer::WritePrefabFile(variantPath, variantScene, variant->GetBasePrefab());
			LUX_CONSOLE_LOG_INFO("Updated variant '{}' from base '{}'", variantPath.stem().string(), m_EditingPrefabName);
		}
	}

	void EditorLayer::ExitPrefabEditMode(bool save)
	{
		if (!m_PrefabEditMode)
			return;

		if (save)
			SavePrefabEdits();
		const bool sceneChanged = m_PreFocusSceneChanged || save; // saving updates the prefab's instances

		Ref<Scene> returnScene = m_PreFocusScene;
		const std::filesystem::path returnPath = m_PreFocusScenePath;

		m_PrefabEditMode = false;
		m_EditingPrefabHandle = 0;
		m_EditingPrefabName.clear();
		m_EditingPrefabBaseName.clear();
		m_PreFocusScene = nullptr;
		m_PreFocusScenePath.clear();

		if (returnScene)
			ApplyEditorScene(returnScene, returnPath);
		if (returnScene && sceneChanged)
			MarkSceneChanged();
	}

	std::map<UUID, std::string> EditorLayer::CaptureSceneEntities(const Ref<Scene>& scene, std::string& outMeta) const
	{
		outMeta.clear();
		if (!scene)
			return {};

		SceneSerializer serializer(scene);
		return serializer.SerializeEntitySnapshots(outMeta);
	}

	void EditorLayer::ResetUndoHistory()
	{
		m_SceneChangedSinceAutosave = false; // a different scene, as it is on disk
		m_UndoStack.clear();
		m_RedoStack.clear();
		m_UndoCommitPending = false;
		m_PendingUndoLabel = "Edit";
		EditorStack::Get().ClearEditScope();
		m_BaselineEntities = CaptureSceneEntities(m_EditorScene, m_BaselineMeta);
		CaptureRendererSettingsBaseline();
	}

	void EditorLayer::CommitSceneSnapshot()
	{
		LUX_PROFILE_FUNCTION("EditorLayer::CommitSceneSnapshot");
		if (!m_EditorScene)
			return;

		// Re-serialize only the entities the pending edits named, unless one was scene-wide (see
		// EditorStack). The baseline stays a complete snapshot either way, because undo restores
		// the whole scene from it.
		const EditorStack& editStack = EditorStack::Get();
		const bool fullSnapshot = editStack.IsFullSnapshotRequired();
		const std::vector<UUID> editedEntities = fullSnapshot ? std::vector<UUID>{}
			: std::vector<UUID>(editStack.GetEditedEntities().begin(), editStack.GetEditedEntities().end());

		std::string meta;
		std::map<UUID, std::string> current = fullSnapshot ? CaptureSceneEntities(m_EditorScene, meta)
			: SceneSerializer(m_EditorScene).SerializeEntitySnapshots(editedEntities, meta);

		// Diff against the committed baseline; the step records only what changed.
		UndoCommand command;
		command.Label = m_PendingUndoLabel;

		if (meta != m_BaselineMeta)
		{
			command.MetaChanged = true;
			command.MetaBefore = m_BaselineMeta;
			command.MetaAfter = meta;
		}

		if (fullSnapshot)
		{
			// Entities present in the baseline: changed value, or removed (absent from current).
			for (const auto& [handle, before] : m_BaselineEntities)
			{
				auto it = current.find(handle);
				const std::string after = (it != current.end()) ? it->second : std::string();
				if (before != after)
					command.Entities.push_back({ handle, before, after });
			}
			// Entities newly created (absent from the baseline).
			for (const auto& [handle, after] : current)
			{
				if (m_BaselineEntities.find(handle) == m_BaselineEntities.end())
					command.Entities.push_back({ handle, std::string(), after });
			}
			m_BaselineEntities = std::move(current);
		}
		else
		{
			for (UUID handle : editedEntities)
			{
				auto baselineIt = m_BaselineEntities.find(handle);
				auto currentIt = current.find(handle);
				const std::string before = baselineIt != m_BaselineEntities.end() ? baselineIt->second : std::string();
				const std::string after = currentIt != current.end() ? currentIt->second : std::string();
				if (before == after)
					continue;

				command.Entities.push_back({ handle, before, after });
				if (after.empty())
					m_BaselineEntities.erase(handle);
				else
					m_BaselineEntities[handle] = after;
			}
		}
		m_BaselineMeta = meta;

#ifdef LUX_DEBUG
		// A partial commit trusts the edit's declared scope. Verify it, so an edit that touched
		// entities it did not name is caught here instead of as a silently wrong undo.
		if (!fullSnapshot)
		{
			std::string fullMeta;
			std::map<UUID, std::string> full = CaptureSceneEntities(m_EditorScene, fullMeta);
			if (full != m_BaselineEntities)
			{
				LUX_CORE_ERROR_TAG("Editor", "Undo: edit '{}' changed entities outside its declared scope; "
					"its call site must use MarkSceneEdited(). Resyncing the undo baseline.", m_PendingUndoLabel);
				m_BaselineEntities = std::move(full);
			}
		}
#endif

		// No-op: an edit signalled from a non-scene panel left the scene YAML unchanged.
		if (!command.MetaChanged && command.Entities.empty())
			return;

		command.ApproxBytes = command.MetaBefore.size() + command.MetaAfter.size();
		for (const EntityDelta& delta : command.Entities)
			command.ApproxBytes += delta.Before.size() + delta.After.size();
		MarkSceneChanged();

		m_UndoStack.push_back(std::move(command));
		TrimUndoStack(m_UndoStack);
		m_RedoStack.clear();
	}

	void EditorLayer::PushUndoCommand(const std::string& label, std::function<void()> undo, std::function<void()> redo, size_t bytes)
	{
		UndoCommand command;
		command.Label = label;
		command.CustomUndo = std::move(undo);
		command.CustomRedo = std::move(redo);
		command.ApproxBytes = std::max(bytes, 2 * sizeof(ProjectSceneRendererSettings));

		m_UndoStack.push_back(std::move(command));
		TrimUndoStack(m_UndoStack);
		m_RedoStack.clear();
	}

	void EditorLayer::TrimUndoStack(std::vector<UndoCommand>& stack)
	{
		size_t totalBytes = 0;
		for (const UndoCommand& command : stack)
			totalBytes += command.ApproxBytes;

		// Evict oldest steps until under both the step count and the byte budget — but never drop the
		// last one, so even a single oversized step stays undoable once.
		while (stack.size() > 1 && (stack.size() > s_MaxUndoDepth || totalBytes > s_MaxUndoBytes))
		{
			totalBytes -= stack.front().ApproxBytes;
			stack.erase(stack.begin());
		}
	}

	ProjectSceneRendererSettings EditorLayer::CaptureRendererSettings() const
	{
		ProjectSceneRendererSettings settings;
		std::memset(&settings, 0, sizeof(settings));   // zero padding so memcmp comparisons are reliable
		if (m_SceneRenderer)
			m_SceneRenderer->WriteProjectSettings(settings);
		return settings;
	}

	void EditorLayer::CaptureRendererSettingsBaseline()
	{
		m_RendererSettingsBaseline = CaptureRendererSettings();
	}

	void EditorLayer::CommitRendererSettings()
	{
		if (!m_SceneRenderer)
			return;

		const ProjectSceneRendererSettings current = CaptureRendererSettings();
		if (std::memcmp(&current, &m_RendererSettingsBaseline, sizeof(ProjectSceneRendererSettings)) == 0)
			return;   // renderer/project settings unchanged (e.g. the edit was a scene edit)

		const ProjectSceneRendererSettings before = m_RendererSettingsBaseline;
		const ProjectSceneRendererSettings after = current;
		PushUndoCommand("Renderer Settings",
			[this, before]() { ApplyRendererSettings(before); },
			[this, after]() { ApplyRendererSettings(after); });

		m_RendererSettingsBaseline = current;
	}

	void EditorLayer::ApplyRendererSettings(const ProjectSceneRendererSettings& settings)
	{
		if (!m_SceneRenderer)
			return;

		m_SceneRenderer->ApplyProjectSettings(settings);   // canonical apply + refresh (same as project load)
		if (Ref<Project> project = Project::GetActive())
			m_SceneRenderer->WriteProjectSettings(project->GetConfig().SceneRenderer);   // keep project config in sync

		m_RendererSettingsBaseline = settings;   // baseline now matches the restored state
	}

	void EditorLayer::PollSceneEditForUndo()
	{
		if (EditorStack::Get().ConsumeSceneEdit())
		{
			m_UndoCommitPending = true;
			m_PendingUndoLabel = EditorStack::Get().ConsumeLabel();
		}

		// Defer the commit until the active edit finishes (mouse released, field deactivated), so a
		// continuous drag collapses into a single undo step. In Edit mode this records the edit-mode
		// history; in Play/Simulate it records the transient runtime history instead.
		if (m_UndoCommitPending && !ImGui::IsAnyItemActive())
		{
			if (m_SceneState == SceneState::Edit)
			{
				CommitSceneSnapshot();       // scene entities / meta
				CommitRendererSettings();    // renderer/project settings (non-scene)
			}
			else
			{
				CommitPlaySnapshot();        // transient runtime-scene history
			}
			EditorStack::Get().ClearEditScope();
			m_UndoCommitPending = false;
		}
	}

	void EditorLayer::UndoSceneEdit()
	{
		std::vector<UndoCommand>& undoStack = ActiveUndoStack();   // edit or play stack, per SceneState
		std::vector<UndoCommand>& redoStack = ActiveRedoStack();
		if (undoStack.empty())
			return;

		UndoCommand command = std::move(undoStack.back());
		undoStack.pop_back();

		if (command.CustomUndo)
		{
			// Non-scene command (renderer settings) or a play-mode step — it restores its own state.
			command.CustomUndo();
		}
		else
		{
			std::vector<UUID> affected;
			affected.reserve(command.Entities.size());
			for (const EntityDelta& delta : command.Entities)
				affected.push_back(delta.Handle);

			// Roll the baseline back to the "before" side of this step, then rebuild the scene from it.
			if (command.MetaChanged)
				m_BaselineMeta = command.MetaBefore;
			for (const EntityDelta& delta : command.Entities)
			{
				if (delta.Before.empty())
					m_BaselineEntities.erase(delta.Handle);        // entity was created by the edit -> remove it
				else
					m_BaselineEntities[delta.Handle] = delta.Before;
			}

			RestoreSceneStep(command, true);
			MarkSceneChanged();
			RestoreSelection(affected);
		}

		m_UndoToastText = "Undo: " + command.Label;
		m_UndoToastTime = ImGui::GetTime();
		redoStack.push_back(std::move(command));
	}

	void EditorLayer::RedoSceneEdit()
	{
		std::vector<UndoCommand>& undoStack = ActiveUndoStack();
		std::vector<UndoCommand>& redoStack = ActiveRedoStack();
		if (redoStack.empty())
			return;

		UndoCommand command = std::move(redoStack.back());
		redoStack.pop_back();

		if (command.CustomRedo)
		{
			command.CustomRedo();
		}
		else
		{
			std::vector<UUID> affected;
			affected.reserve(command.Entities.size());
			for (const EntityDelta& delta : command.Entities)
				affected.push_back(delta.Handle);

			if (command.MetaChanged)
				m_BaselineMeta = command.MetaAfter;
			for (const EntityDelta& delta : command.Entities)
			{
				if (delta.After.empty())
					m_BaselineEntities.erase(delta.Handle);        // entity was deleted by the edit -> remove it
				else
					m_BaselineEntities[delta.Handle] = delta.After;
			}

			RestoreSceneStep(command, false);
			MarkSceneChanged();
			RestoreSelection(affected);
		}

		m_UndoToastText = "Redo: " + command.Label;
		m_UndoToastTime = ImGui::GetTime();
		undoStack.push_back(std::move(command));
	}

	void EditorLayer::RestoreSceneStep(const UndoCommand& command, bool undo)
	{
		LUX_PROFILE_FUNCTION("EditorLayer::RestoreSceneStep");

		// Patch only this step's entities into the live scene: rebuilding the whole scene from the
		// baseline re-deserialized every entity and made the renderer re-sync them all, which took
		// seconds per Ctrl+Z on large scenes. The step is closed over hierarchy edits (any entity
		// whose Parent/Children changed has its own delta), so relationships stay consistent.
		std::vector<std::pair<UUID, std::string>> targets;
		targets.reserve(command.Entities.size());
		for (const EntityDelta& delta : command.Entities)
			targets.emplace_back(delta.Handle, undo ? delta.Before : delta.After);
		const std::string* meta = command.MetaChanged ? &(undo ? command.MetaBefore : command.MetaAfter) : nullptr;
		const auto pathTracing = m_EditorScene ? m_EditorScene->GetPathTracingSettings() : ScenePathTracingSettings{};
		const auto rayTracedGI = m_EditorScene ? m_EditorScene->GetRayTracedGISettings() : SceneRayTracedGISettings{};
		const auto rayTracing = m_EditorScene ? m_EditorScene->GetRayTracingSettings() : SceneRayTracingSettings{};

		if (!m_EditorScene || !SceneSerializer(m_EditorScene).ApplyEntitySnapshots(meta, targets))
		{
			LUX_CORE_WARN_TAG("Editor", "Undo: in-place restore of '{}' failed; rebuilding the scene from the undo baseline.", command.Label);
			RestoreSceneState(m_BaselineMeta, m_BaselineEntities);
			return;
		}
		if (m_SceneRenderer && (pathTracing != m_EditorScene->GetPathTracingSettings() || rayTracedGI != m_EditorScene->GetRayTracedGISettings()
			|| rayTracing != m_EditorScene->GetRayTracingSettings()))
			m_SceneRenderer->ApplySceneRayTracingSettings();

#ifdef LUX_DEBUG
		// The live scene must now equal the (already rolled) baseline; anything else means a step
		// was not closed over the entities it changed.
		std::string fullMeta;
		if (CaptureSceneEntities(m_EditorScene, fullMeta) != m_BaselineEntities || fullMeta != m_BaselineMeta)
		{
			LUX_CORE_ERROR_TAG("Editor", "Undo: in-place restore of '{}' diverged from the undo baseline; rebuilding the scene.", command.Label);
			RestoreSceneState(m_BaselineMeta, m_BaselineEntities);
			return;
		}
#endif

		// The restore itself is not a user edit — clear any signal/pending it might have raised.
		m_UndoCommitPending = false;
		EditorStack::Get().ConsumeSceneEdit();
		EditorStack::Get().ClearEditScope();
	}

	void EditorLayer::RestoreSceneState(const std::string& meta, const std::map<UUID, std::string>& entities)
	{
		std::vector<std::string> blocks;
		blocks.reserve(entities.size());
		for (const auto& [handle, block] : entities)
			blocks.push_back(block);

		Ref<Scene> newScene = CreateRef<Scene>();
		SceneSerializer serializer(newScene);
		if (!serializer.DeserializeFromSnapshots(meta, blocks))
		{
			LUX_CORE_ERROR("Undo: failed to restore scene state; history left unchanged.");
			return;
		}

		AdoptEditorScene(newScene);

		// The restore itself is not a user edit — clear any signal/pending it might have raised.
		m_UndoCommitPending = false;
		EditorStack::Get().ConsumeSceneEdit();
		EditorStack::Get().ClearEditScope();
	}

	void EditorLayer::RestoreSelection(const std::vector<UUID>& handles)
	{
		// Select the entities the undone/redone step touched (that still exist), so the user sees
		// what changed. AdoptEditorScene cleared the selection when it swapped the scene.
		SelectionManager::DeselectAll(SelectionContext::Scene);
		if (!m_EditorScene)
			return;

		for (UUID handle : handles)
		{
			if (m_EditorScene->TryGetEntityWithUUID(handle))
				SelectionManager::Select(SelectionContext::Scene, handle);
		}
	}

	void EditorLayer::UI_UndoToast()
	{
		constexpr double kVisibleSeconds = 1.6;
		constexpr double kFadeSeconds = 0.5;

		const double age = ImGui::GetTime() - m_UndoToastTime;
		if (m_UndoToastText.empty() || age < 0.0 || age > kVisibleSeconds + kFadeSeconds)
			return;

		const float alpha = age <= kVisibleSeconds ? 1.0f : 1.0f - static_cast<float>((age - kVisibleSeconds) / kFadeSeconds);

		const ImGuiViewport* viewport = ImGui::GetMainViewport();
		const ImVec2 position(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f, viewport->WorkPos.y + viewport->WorkSize.y - 48.0f);
		ImGui::SetNextWindowPos(position, ImGuiCond_Always, ImVec2(0.5f, 1.0f));
		ImGui::SetNextWindowBgAlpha(0.9f);

		const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize
			| ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav
			| ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoMove;

		ImGuiEx::ScopedStyle fade(ImGuiStyleVar_Alpha, alpha);   // fades text + background uniformly
		ImGuiEx::ScopedStyle rounding(ImGuiStyleVar_WindowRounding, 6.0f);
		ImGuiEx::ScopedStyle padding(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 4.0f));
		ImGuiEx::ScopedColour text(ImGuiCol_Text, Colors::Theme::textBrighter);
		if (ImGui::Begin("##UndoToast", nullptr, flags))
			ImGui::TextUnformatted(m_UndoToastText.c_str());
		ImGui::End();
	}

	void EditorLayer::OpenHelpTopic(std::string_view topic)
	{
		if (!m_HelpPanel)
			return;

		m_HelpPanel->OpenTopic(topic);
		if (PanelData* panelData = m_PanelManager->GetPanelData(Hash::GenerateFNVHash(HELP_PANEL_ID)))
			panelData->IsOpen = true;
	}

	void EditorLayer::ReloadScriptsWithFeedback()
	{
		if (!Project::GetActive())
			return;

		Project::GetActive()->ReloadScriptEngine();
		if (m_ActiveScene)
			m_ActiveScene->GetScriptStorage().SynchronizeStorage();

		const ScriptEngine::ReloadStatus& status = ScriptEngine::GetInstance().GetLastReloadStatus();
		if (status.Success)
			m_ScriptToastText = std::format("{}  C# reloaded  ·  {} script{}", LUX_ICON_CHECK, status.ScriptCount, status.ScriptCount == 1 ? "" : "s");
		else
			m_ScriptToastText = std::format("{}  C# reload failed: {}", LUX_ICON_TIMES, status.Message);

		m_ScriptToastColor = status.Success ? Colors::Theme::signal : Colors::Theme::textError;
		m_ScriptToastTime = ImGui::GetTime();
	}

	void EditorLayer::UI_ScriptToast()
	{
		constexpr double kVisibleSeconds = 2.6;   // a touch longer than the undo toast so errors register
		constexpr double kFadeSeconds = 0.5;

		const double age = ImGui::GetTime() - m_ScriptToastTime;
		if (m_ScriptToastText.empty() || age < 0.0 || age > kVisibleSeconds + kFadeSeconds)
			return;

		const float alpha = age <= kVisibleSeconds ? 1.0f : 1.0f - static_cast<float>((age - kVisibleSeconds) / kFadeSeconds);

		const ImGuiViewport* viewport = ImGui::GetMainViewport();
		// Sits above the undo toast so the two never overlap.
		const ImVec2 position(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f, viewport->WorkPos.y + viewport->WorkSize.y - 84.0f);
		ImGui::SetNextWindowPos(position, ImGuiCond_Always, ImVec2(0.5f, 1.0f));
		ImGui::SetNextWindowBgAlpha(0.9f);

		const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize
			| ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav
			| ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoMove;

		ImGuiEx::ScopedStyle fade(ImGuiStyleVar_Alpha, alpha);
		ImGuiEx::ScopedStyle rounding(ImGuiStyleVar_WindowRounding, 6.0f);
		ImGuiEx::ScopedStyle padding(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 4.0f));
		ImGuiEx::ScopedColour text(ImGuiCol_Text, m_ScriptToastColor);
		if (ImGui::Begin("##ScriptToast", nullptr, flags))
			ImGui::TextUnformatted(m_ScriptToastText.c_str());
		ImGui::End();
	}

	void EditorLayer::UI_PrefabEditBanner()
	{
		if (!m_PrefabEditMode)
			return;

		const ImGuiViewport* viewport = ImGui::GetMainViewport();
		const ImVec2 position(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f, viewport->WorkPos.y + 8.0f);
		ImGui::SetNextWindowPos(position, ImGuiCond_Always, ImVec2(0.5f, 0.0f));
		ImGui::SetNextWindowBgAlpha(0.95f);

		const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize
			| ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav
			| ImGuiWindowFlags_NoMove;

		ImGuiEx::ScopedStyle rounding(ImGuiStyleVar_WindowRounding, 6.0f);
		ImGuiEx::ScopedStyle padding(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 4.0f));
		if (ImGui::Begin("##PrefabEditBanner", nullptr, flags))
		{
			{
				ImGuiEx::ScopedColour accent(ImGuiCol_Text, Colors::Theme::accent);
				ImGui::TextUnformatted(LUX_ICON_CUBE "  Editing Prefab:");
			}
			ImGui::SameLine();
			ImGui::TextUnformatted(m_EditingPrefabName.c_str());
			if (!m_EditingPrefabBaseName.empty())
			{
				ImGui::SameLine();
				ImGuiEx::ScopedColour dim(ImGuiCol_Text, Colors::Theme::textDarker);
				ImGui::Text("(variant of %s)", m_EditingPrefabBaseName.c_str());
			}
			ImGui::SameLine();
			ImGui::Dummy(ImVec2(12.0f, 0.0f));
			ImGui::SameLine();
			if (ImGui::Button("Save & Return"))
				ExitPrefabEditMode(true);
			ImGui::SameLine();
			if (ImGui::Button("Discard & Return"))
				ExitPrefabEditMode(false);
		}
		ImGui::End();
	}

	void EditorLayer::AdoptEditorScene(const Ref<Scene>& scene)
	{
		m_EditorScene = scene;
		m_EditorScene->EnsureCloudLayer();
		m_ActiveScene = m_EditorScene;
		m_PanelManager->SetSceneContext(m_EditorScene);

		if (m_EditorViewport)
		{
			m_EditorViewport->SetScene(m_ActiveScene);
			m_EditorViewport->SyncSceneViewport(m_ActiveScene);
			m_Framebuffer = m_EditorViewport->GetFramebuffer();
			m_SceneRenderer = m_EditorViewport->GetSceneRenderer();
		}

		if (m_SceneRendererPanel)
			m_SceneRendererPanel->SetContext(m_SceneRenderer);
		if (m_RendererDebuggerPanel)
			m_RendererDebuggerPanel->SetContext(m_SceneRenderer);
		if (m_ProfilerPanel)
			m_ProfilerPanel->SetContext(m_SceneRenderer);
		if (m_CloudDebugPanel)
			m_CloudDebugPanel->SetContext(m_SceneRenderer);

		// Keep the settings baseline aligned with the (unchanged) renderer after a scene restore, so a
		// scene undo/redo never looks like a settings change.
		CaptureRendererSettingsBaseline();
	}

	void EditorLayer::UpdateCloudPanel()
	{
		if (!m_CloudDebugPanel)
			return;

		// F6 shows the cloud panel, in Play as well: the game gets its cursor back when it closes.
		if (ImGui::IsKeyPressed(ImGuiKey_F6, false))
		{
			const uint32_t panel = Hash::GenerateFNVHash("CloudDebugPanel");
			const auto* data = m_PanelManager->GetPanelData(panel);
			const bool open = data && !data->IsOpen;
			m_PanelManager->SetOpen(panel, open);
			if (open)
			{
				ImGui::SetWindowFocus("Clouds");
				m_CursorBeforeCloudPanel = Input::GetCursorMode();
				Input::SetCursorMode(CursorMode::Normal);
			}
			else if (m_SceneState == SceneState::Play)
				Input::SetCursorMode(m_CursorBeforeCloudPanel);
		}

		// The Game View has its own renderer: it takes the cloud settings edited here, and during Play it is the
		// picture being looked at.
		Ref<SceneRenderer> game = m_GameViewPanel ? m_GameViewPanel->GetRenderer() : nullptr;
		if (game && m_SceneRenderer)
			game->GetOptions().Clouds = m_SceneRenderer->GetOptions().Clouds;
		m_CloudDebugPanel->SetViewRenderer(m_SceneState == SceneState::Play && m_GameViewPanel && m_GameViewPanel->IsShown() ? game : nullptr);

		// Not after the game loaded another scene: its clouds do not belong in this one.
		std::function<void()> keep;
		if (m_SceneState == SceneState::Play && m_ActiveScene->Handle == m_EditorScene->Handle)
			keep = [this] { KeepPlayClouds(); };
		m_CloudDebugPanel->SetKeepHandler(std::move(keep));
	}

	// Makes `scene`'s entities with a Component match `kept`'s, by UUID.
	template<typename Component>
	static void KeepComponents(Scene& kept, Scene& scene)
	{
		std::vector<UUID> gone;
		for (auto id : scene.GetAllEntitiesWith<Component>())
		{
			const UUID uuid = Entity{ id, &scene }.GetUUID();
			Entity source = kept.TryGetEntityWithUUID(uuid);
			if (!source || !source.HasComponent<Component>())
				gone.push_back(uuid);
		}
		for (UUID uuid : gone)
		{
			Entity entity = scene.TryGetEntityWithUUID(uuid);
			if (kept.TryGetEntityWithUUID(uuid))
				entity.RemoveComponent<Component>();
			else
				scene.DestroyEntity(entity);
		}

		for (auto id : kept.GetAllEntitiesWith<Component>())
		{
			Entity source{ id, &kept };
			Entity target = scene.TryGetEntityWithUUID(source.GetUUID());
			if (!target)
				target = scene.CreateEntityWithUUID(source.GetUUID(), source.Name());
			target.Name() = source.Name();
			target.GetComponent<TransformComponent>() = source.GetComponent<TransformComponent>();
			target.AddOrReplaceComponent<Component>(source.GetComponent<Component>());
		}
	}

	// Only the cloud entities are copied: copying a running scene would also copy its live physics and audio state.
	void EditorLayer::KeepPlayClouds()
	{
		m_KeptClouds = Ref<Scene>::Create();
		m_KeptClouds->Handle = m_ActiveScene->Handle;
		KeepComponents<VolumetricCloudComponent>(*m_ActiveScene, *m_KeptClouds);
		KeepComponents<CloudLayerComponent>(*m_ActiveScene, *m_KeptClouds);

		// An entity that lost only its cloud must not look deleted when applied.
		auto keepAlive = [this](auto&& ids)
		{
			for (auto id : ids)
			{
				const UUID uuid = Entity{ id, m_EditorScene.Raw() }.GetUUID();
				if (m_ActiveScene->TryGetEntityWithUUID(uuid) && !m_KeptClouds->TryGetEntityWithUUID(uuid))
					m_KeptClouds->CreateEntityWithUUID(uuid);
			}
		};
		keepAlive(m_EditorScene->GetAllEntitiesWith<VolumetricCloudComponent>());
		keepAlive(m_EditorScene->GetAllEntitiesWith<CloudLayerComponent>());
	}

	void EditorLayer::ApplyKeptClouds()
	{
		Ref<Scene> kept = std::exchange(m_KeptClouds, nullptr);
		if (!kept || kept->Handle != m_EditorScene->Handle)
			return;
		KeepComponents<VolumetricCloudComponent>(*kept, *m_EditorScene);
		KeepComponents<CloudLayerComponent>(*kept, *m_EditorScene);
		EditorStack::Get().MarkSceneEdited("Keep Play Clouds");
	}

	void EditorLayer::BeginPlayUndoHistory()
	{
		m_PlayUndoStack.clear();
		m_PlayRedoStack.clear();
		m_UndoCommitPending = false;
		EditorStack::Get().ClearEditScope();
		m_PlayBaselineEntities = CaptureSceneEntities(m_ActiveScene, m_PlayBaselineMeta);
	}

	void EditorLayer::CommitPlaySnapshot()
	{
		if (!m_ActiveScene)
			return;

		std::string meta;
		std::map<UUID, std::string> current = CaptureSceneEntities(m_ActiveScene, meta);

		const bool metaChanged = meta != m_PlayBaselineMeta;
		std::vector<EntityDelta> deltas;
		for (const auto& [handle, before] : m_PlayBaselineEntities)
		{
			auto it = current.find(handle);
			const std::string after = (it != current.end()) ? it->second : std::string();
			if (before != after)
				deltas.push_back({ handle, before, after });
		}
		for (const auto& [handle, after] : current)
		{
			if (m_PlayBaselineEntities.find(handle) == m_PlayBaselineEntities.end())
				deltas.push_back({ handle, std::string(), after });
		}

		if (!metaChanged && deltas.empty())
			return;

		const std::string metaBefore = m_PlayBaselineMeta;
		const std::string metaAfter = meta;
		m_PlayBaselineMeta = meta;
		m_PlayBaselineEntities = current;

		// A play step is a closure command over the play stacks: apply the before/after deltas to the
		// play baseline, then rebuild the runtime scene from it.
		UndoCommand command;
		command.Label = m_PendingUndoLabel;
		command.CustomUndo = [this, deltas, metaChanged, metaBefore]()
		{
			if (metaChanged)
				m_PlayBaselineMeta = metaBefore;
			for (const EntityDelta& delta : deltas)
			{
				if (delta.Before.empty())
					m_PlayBaselineEntities.erase(delta.Handle);
				else
					m_PlayBaselineEntities[delta.Handle] = delta.Before;
			}
			RestoreRuntimeState(m_PlayBaselineMeta, m_PlayBaselineEntities);
		};
		command.CustomRedo = [this, deltas, metaChanged, metaAfter]()
		{
			if (metaChanged)
				m_PlayBaselineMeta = metaAfter;
			for (const EntityDelta& delta : deltas)
			{
				if (delta.After.empty())
					m_PlayBaselineEntities.erase(delta.Handle);
				else
					m_PlayBaselineEntities[delta.Handle] = delta.After;
			}
			RestoreRuntimeState(m_PlayBaselineMeta, m_PlayBaselineEntities);
		};

		command.ApproxBytes = metaBefore.size() + metaAfter.size();
		for (const EntityDelta& delta : deltas)
			command.ApproxBytes += delta.Before.size() + delta.After.size();

		m_PlayUndoStack.push_back(std::move(command));
		TrimUndoStack(m_PlayUndoStack);
		m_PlayRedoStack.clear();
	}

	void EditorLayer::RestoreRuntimeState(const std::string& meta, const std::map<UUID, std::string>& entities)
	{
		std::vector<std::string> blocks;
		blocks.reserve(entities.size());
		for (const auto& [handle, block] : entities)
			blocks.push_back(block);

		Ref<Scene> newScene = CreateRef<Scene>();
		SceneSerializer serializer(newScene);
		if (!serializer.DeserializeFromSnapshots(meta, blocks))
		{
			LUX_CORE_ERROR("Play undo: failed to restore runtime state; history left unchanged.");
			return;
		}

		AdoptRuntimeScene(newScene);

		m_UndoCommitPending = false;
		EditorStack::Get().ConsumeSceneEdit();
		EditorStack::Get().ClearEditScope();
	}

	void EditorLayer::SwitchPlayScene(AssetHandle sceneHandle)
	{
		// Loaded first: on failure (logged) the current scene keeps playing.
		Ref<Scene> next = Scene::LoadForPlay(sceneHandle);
		if (!next)
			return;

		// What outlives the old scene moves before it stops, because stopping destroys the scripts it still owns.
		m_ActiveScene->HandOverTo(*next);
		AdoptRuntimeScene(next);
		BeginPlayUndoHistory();
		LUX_CORE_INFO_TAG("Scene", "Loaded scene {}", static_cast<uint64_t>(sceneHandle));
	}

	void EditorLayer::AdoptRuntimeScene(const Ref<Scene>& scene)
	{
		// Tear down the current runtime, swap in the rebuilt scene, and restart its runtime — so a
		// play-mode undo resets physics/scripts to the snapshot state and continues from there.
		if (m_SceneState == SceneState::Play && m_ActiveScene)
			m_ActiveScene->OnRuntimeStop();
		else if (m_SceneState == SceneState::Simulate && m_ActiveScene)
			m_ActiveScene->OnSimulationStop();

		m_ActiveScene = scene;

		if (m_SceneState == SceneState::Play)
			m_ActiveScene->OnRuntimeStart();
		else if (m_SceneState == SceneState::Simulate)
			m_ActiveScene->OnSimulationStart();

		m_PanelManager->SetSceneContext(m_ActiveScene);

		if (m_EditorViewport)
		{
			m_EditorViewport->SetScene(m_ActiveScene);
			m_EditorViewport->SyncSceneViewport(m_ActiveScene);
			m_Framebuffer = m_EditorViewport->GetFramebuffer();
			m_SceneRenderer = m_EditorViewport->GetSceneRenderer();
		}

		if (m_SceneRendererPanel)
			m_SceneRendererPanel->SetContext(m_SceneRenderer);
		if (m_RendererDebuggerPanel)
			m_RendererDebuggerPanel->SetContext(m_SceneRenderer);
		if (m_ProfilerPanel)
			m_ProfilerPanel->SetContext(m_SceneRenderer);
		if (m_CloudDebugPanel)
			m_CloudDebugPanel->SetContext(m_SceneRenderer);
	}

	std::filesystem::path EditorLayer::RecoveryPath(const std::filesystem::path& scenePath) const
	{
		return SceneRecovery::PathFor(Project::GetActive()->GetCacheDirectory(), Project::GetActiveAssetDirectory(), scenePath);
	}

	void EditorLayer::MarkSceneChanged()
	{
		// The interval runs from the first unsaved change, not from the last save.
		if (!m_SceneChangedSinceAutosave && Project::GetActive())
			m_NextAutosaveTime = ImGui::GetTime() + std::max(Project::GetActive()->GetConfig().AutoSaveIntervalSeconds, 10);
		m_SceneChangedSinceAutosave = true;
	}

	void EditorLayer::UpdateAutosave()
	{
		if (!m_SceneChangedSinceAutosave || !Project::GetActive())
			return;
		const ProjectConfig& config = Project::GetActive()->GetConfig();
		if (!config.EnableAutoSave || config.AutoSaveIntervalSeconds <= 0 || ImGui::GetTime() < m_NextAutosaveTime)
			return;
		// Not mid-edit, and never the runtime scene, a prefab's scene or a golden capture's.
		if (m_SceneState != SceneState::Edit || m_PrefabEditMode || m_UndoCommitPending || m_RecoveryOffer ||
			m_GoldenCapture || ImGui::IsAnyItemActive() || ImGuizmo::IsUsing())
			return;

		const std::filesystem::path recovery = RecoveryPath(m_EditorScenePath);
		if (SceneRecovery::Write(m_EditorScene, recovery))
		{
			m_SceneChangedSinceAutosave = false;
			return;
		}
		LUX_CONSOLE_LOG_ERROR("Autosave could not write '{}'.", recovery.string());
		m_NextAutosaveTime = ImGui::GetTime() + std::max(config.AutoSaveIntervalSeconds, 10);
	}

	void EditorLayer::OfferRecovery(const std::filesystem::path& scenePath)
	{
		m_RecoveryOffer.reset();
		m_RecoveryAccepted = false;
		if (!Project::GetActive() || m_GoldenCapture)
			return;
		const std::filesystem::path sceneFile = scenePath.empty() ? std::filesystem::path{} : Project::GetActiveAssetDirectory() / scenePath;
		if (SceneRecovery::IsNewer(RecoveryPath(scenePath), sceneFile))
			m_RecoveryOffer = scenePath;
	}

	void EditorLayer::ApplyRecovery()
	{
		m_RecoveryAccepted = false;
		if (!m_RecoveryOffer)
			return;
		const std::filesystem::path scenePath = *m_RecoveryOffer;
		m_RecoveryOffer.reset();

		if (m_SceneState != SceneState::Edit)
			OnSceneStop();
		const std::filesystem::path recovery = RecoveryPath(scenePath);
		Ref<Scene> scene = SceneRecovery::Load(recovery);
		if (!scene)
		{
			LUX_CONSOLE_LOG_ERROR("Could not read the autosave '{}'; it is kept.", recovery.string());
			return;
		}
		scene->SyncAllPrefabInstances();
		ApplyEditorScene(scene, scenePath); // saves over the original, not the copy
		MarkSceneChanged();
	}

	void EditorLayer::UI_RecoveryDialog()
	{
		constexpr const char* title = "Recover Unsaved Changes";
		if (m_RecoveryOffer && !m_RecoveryAccepted && !ImGui::IsPopupOpen(title))
			ImGui::OpenPopup(title);
		ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
		if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
			return;

		if (m_RecoveryOffer)
		{
			const std::string name = m_RecoveryOffer->empty() ? std::string("an unsaved scene") : m_RecoveryOffer->filename().string();
			ImGui::Text("There is a newer autosave of %s.", name.c_str());
			if (ImGui::Button("Recover"))
				m_RecoveryAccepted = true;
			ImGui::SameLine();
			if (ImGui::Button("Discard"))
			{
				SceneRecovery::Remove(RecoveryPath(*m_RecoveryOffer));
				m_RecoveryOffer.reset();
			}
		}
		if (!m_RecoveryOffer || m_RecoveryAccepted)
			ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
	}

	void EditorLayer::SceneSaved(const std::filesystem::path& previousPath, const std::filesystem::path& path)
	{
		if (m_SceneState != SceneState::Edit || m_PrefabEditMode)
			return;
		SceneRecovery::Remove(RecoveryPath(previousPath));
		SceneRecovery::Remove(RecoveryPath(path));
		m_SceneChangedSinceAutosave = false;
	}

#ifndef LUX_DIST
	void EditorLayer::RunAutosaveSelfTests(const std::filesystem::path& directory, std::vector<std::string>& failures, std::string& timings)
	{
		EditorShortcuts::RunSelfTests(failures);
		SceneRecovery::RunSelfTests(directory / "recovery-unit", failures);

		// The editor's own path: save, change, autosave, reopen, recover, save.
		const std::filesystem::path scenePath = "Scenes/Auto.luxscene";
		std::error_code error;
		std::filesystem::create_directories(Project::GetActiveAssetDirectory() / "Scenes", error);
		NewScene();
		m_RecoveryOffer.reset();
		if (!SerializeScene(m_ActiveScene, scenePath))
			failures.push_back("Autosave: the test scene did not save");
		m_EditorScenePath = scenePath;
		const std::filesystem::path recovery = RecoveryPath(scenePath);
		const auto autosaveNow = [this]()
		{
			MarkSceneChanged();
			m_NextAutosaveTime = 0.0;
			UpdateAutosave();
		};

		ProjectConfig& config = Project::GetActive()->GetConfig();
		const UUID unsaved = m_EditorScene->CreateEntity("Unsaved").GetUUID();
		config.EnableAutoSave = false;
		autosaveNow();
		config.EnableAutoSave = true;
		config.AutoSaveIntervalSeconds = 0;
		autosaveNow();
		if (std::filesystem::exists(recovery, error))
			failures.push_back("Autosave: wrote while turned off");
		config.AutoSaveIntervalSeconds = 300;
		autosaveNow();
		if (!std::filesystem::exists(recovery, error))
			failures.push_back("Autosave: no recovery copy was written");

		NewScene();
		m_EditorScenePath = scenePath;
		OfferRecovery(scenePath);
		if (!m_RecoveryOffer)
			failures.push_back("Autosave: the newer copy was not offered");
		SaveScene();
		if (!std::filesystem::exists(recovery, error))
			failures.push_back("Autosave: saving before answering deleted the copy");
		m_RecoveryAccepted = true;
		ApplyRecovery();
		if (!m_EditorScene->TryGetEntityWithUUID(unsaved) || m_EditorScenePath != scenePath || !m_SceneChangedSinceAutosave)
			failures.push_back("Autosave: recovery did not restore the change over the original path");
		SaveScene();
		if (std::filesystem::exists(recovery, error))
			failures.push_back("Autosave: saving left the recovery copy behind");

		// The dialog's own buttons, clicked in an isolated ImGui context.
		{
			ImGuiContext* previous = ImGui::GetCurrentContext();
			ImGuiContext* context = ImGui::CreateContext();
			ImGui::SetCurrentContext(context);
			ImGuiIO& io = ImGui::GetIO();
			io.IniFilename = nullptr;
			io.DisplaySize = { 1280.0f, 720.0f };
			io.Fonts->AddFontDefault();
			unsigned char* pixels = nullptr;
			int width = 0, height = 0;
			io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
			const auto frame = [this, &io]
			{
				io.DeltaTime = 1.0f / 60.0f;
				ImGui::NewFrame();
				UI_RecoveryDialog();
				ImGui::Render();
			};
			// Clicks along the button row from the left until `done`; the first button hit is Recover.
			const auto clickRow = [&](float fromFraction, const auto& done)
			{
				frame();
				frame();
				ImGuiWindow* window = ImGui::FindWindowByName("Recover Unsaved Changes");
				if (!window)
					return false;
				const float y = window->Pos.y + window->Size.y - ImGui::GetStyle().WindowPadding.y - ImGui::GetFrameHeight() * 0.5f;
				for (float x = window->Pos.x + window->Size.x * fromFraction; x < window->Pos.x + window->Size.x && !done(); x += 8.0f)
				{
					io.AddMousePosEvent(x, y);
					frame();
					io.AddMouseButtonEvent(0, true);
					frame();
					io.AddMouseButtonEvent(0, false);
					frame();
				}
				return done();
			};

			SceneRecovery::Write(m_EditorScene, recovery);
			m_RecoveryOffer = scenePath;
			m_RecoveryAccepted = false;
			if (!clickRow(0.0f, [this] { return m_RecoveryAccepted; }))
				failures.push_back("Autosave: clicking Recover did nothing");
			m_RecoveryAccepted = false;
			frame();
			// Discard sits right of Recover: walk until the offer is gone without a recovery.
			m_RecoveryOffer = scenePath;
			bool recoverHit = false;
			const auto discarded = [this, &recoverHit]
			{
				recoverHit |= m_RecoveryAccepted;
				m_RecoveryAccepted = false;
				return !m_RecoveryOffer;
			};
			if (!clickRow(0.0f, discarded) || !recoverHit || std::filesystem::exists(recovery, error))
				failures.push_back("Autosave: clicking Discard did not delete the copy");
			m_RecoveryOffer.reset();
			ImGui::DestroyContext(context);
			ImGui::SetCurrentContext(previous);
		}

		// Undo cost on a large scene. Limits chosen before measuring: a normal edit 50 ms, undo/redo 250 ms.
		constexpr int entityCount = 10000;
		NewScene();
		m_RecoveryOffer.reset();
		std::vector<UUID> ids;
		ids.reserve(entityCount);
		for (int i = 0; i < entityCount; i++)
		{
			Entity entity = m_EditorScene->CreateEntity(std::format("Entity {}", i));
			entity.AddComponent<SpriteRendererComponent>();
			entity.AddComponent<BoxColliderComponent>();
			ids.push_back(entity.GetUUID());
		}
		ResetUndoHistory();

		const auto time = [&timings](const char* name, const auto& work)
		{
			Timer timer;
			work();
			timings += std::format("{}: {:.1f} ms\n", name, timer.ElapsedMillis());
		};
		const auto moveOne = [this, &ids](float x)
		{
			m_EditorScene->TryGetEntityWithUUID(ids.front()).GetComponent<TransformComponent>().Translation.x = x;
		};
		EditorStack& edits = EditorStack::Get();

		moveOne(1.0f);
		edits.MarkEntitiesEdited({ ids.front() });
		time("edit of one entity (snapshot)", [this] { CommitSceneSnapshot(); });
		edits.ClearEditScope();
		moveOne(2.0f);
		edits.MarkSceneEdited();
		time("scene-wide edit (snapshot)", [this] { CommitSceneSnapshot(); });
		edits.ClearEditScope();
		edits.ConsumeSceneEdit();
		edits.ConsumeLabel();
		if (m_UndoStack.size() != 2)
			failures.push_back("Undo timing: the two edits did not record two steps");
		time("undo", [this] { UndoSceneEdit(); });
		time("redo", [this] { RedoSceneEdit(); });
		if (m_EditorScene->TryGetEntityWithUUID(ids.front()).GetComponent<TransformComponent>().Translation.x != 2.0f)
			failures.push_back("Undo timing: redo did not restore the edit");
		time("autosave write", [this] { SceneRecovery::Write(m_EditorScene, RecoveryPath({})); });
		SceneRecovery::Remove(RecoveryPath({}));
		NewScene();
	}
#endif

	void EditorLayer::SaveScene()
	{
		// Not while Recover is still unanswered: saving would delete the copy being offered.
		if (m_RecoveryOffer)
			return;

		// While editing a prefab, Ctrl+S writes the prefab asset instead of a scene file.
		if (m_PrefabEditMode)
		{
			SavePrefabEdits();
			return;
		}

		if (m_EditorScenePath.empty())
			SaveSceneAs();
		else if (SerializeScene(m_ActiveScene, m_EditorScenePath))
			SceneSaved(m_EditorScenePath, m_EditorScenePath);
	}

	void EditorLayer::SaveSceneAs()
	{
		if (m_RecoveryOffer)
			return;

		std::string filepath = FileDialogs::SaveFile("Lux Scene (*.luxscene)\0*.luxscene\0");
		if (!filepath.empty())
		{
			if (SerializeScene(m_ActiveScene, filepath))
				SceneSaved(m_EditorScenePath, filepath);
			m_EditorScenePath = filepath;
		}
	}

	bool EditorLayer::SerializeScene(Ref<Scene> scene, const std::filesystem::path& path)
	{
		SceneSerializer serializer(scene);
		if (!serializer.Serialize(Project::GetActiveAssetDirectory() / path))
		{
			LUX_CONSOLE_LOG_ERROR("Could not save scene '{}'; the file on disk is unchanged.", path.string());
			return false;
		}

		// Sculpted and painted terrains save with the scene that uses them.
		for (auto entity : scene->GetAllEntitiesWith<TerrainComponent>())
		{
			const AssetHandle handle = scene->GetAllEntitiesWith<TerrainComponent>().get<TerrainComponent>(entity).Terrain;
			// A generated world's edits are in the scene file.
			if (!handle || AssetManager::GetAssetType(handle) != AssetType::Terrain || AssetManager::IsMemoryAsset(handle))
				continue;
			if (Ref<Terrain> terrain = AssetManager::GetAsset<Terrain>(handle); terrain && terrain->IsDirty())
				AssetImporter::Serialize(terrain.As<Asset>());
		}

		// Their field values are saved back as loaded, so nothing is lost, but they cannot be
		// edited until the assembly has the class; say so, as saving used to drop them silently.
		const ScriptEngine& scriptEngine = ScriptEngine::GetInstance();
		uint32_t unresolvedScripts = 0;
		auto scriptView = scene->GetAllEntitiesWith<ScriptComponent>();
		for (auto entity : scriptView)
		{
			const auto& script = scriptView.get<ScriptComponent>(entity);
			if (!script.ClassName.empty() && !scriptEngine.IsValidScript(script.ScriptID))
				unresolvedScripts++;
		}

		if (unresolvedScripts > 0)
		{
			LUX_CORE_WARN_TAG("Scripting", "Saved '{}' with {} script{} missing from the loaded C# assembly; their field values were kept as loaded.",
				path.filename().string(), unresolvedScripts, unresolvedScripts == 1 ? "" : "s");
		}
		return true;
	}

	void EditorLayer::ResetRendererDebugViews()
	{
		if (m_SceneRenderer)
		{
			ClearSceneRendererDebugOptions(m_SceneRenderer->GetOptions());
			m_SceneRenderer->SetDebugViewMode(SceneRenderer::DebugViewMode::Final);
		}

		m_ShowPhysicsColliders = false;
		m_ShowBoundingBoxes = false;
		m_ShowEntityIcons = false;
		m_CameraFrustumMode = OverlayVolumeMode::Off;
		m_LightVolumeMode = OverlayVolumeMode::Off;

		if (m_EditorViewport)
			m_EditorViewport->SetDisplayMode(Viewport::DisplayMode::Lit);
	}

	void EditorLayer::SyncEditorDebugViewsFromRenderer()
	{
		if (!m_SceneRenderer)
			return;

		const auto& options = m_SceneRenderer->GetOptions();
		m_ShowPhysicsColliders = options.ShowPhysicsColliders;

		if (m_EditorViewport)
			m_EditorViewport->SetDisplayMode(options.ShowSelectedInWireframe ? Viewport::DisplayMode::SelectedWireframe : Viewport::DisplayMode::Lit);
	}

	void EditorLayer::SuspendRendererDebugViewsForPlay()
	{
		if (m_PlayModeDebugViewsSuspended)
			return;

		if (m_SceneRenderer)
		{
			const auto& options = m_SceneRenderer->GetOptions();
			m_PlayModeDebugViewState.ShowGrid = options.ShowGrid;
			m_PlayModeDebugViewState.ShowSelectedInWireframe = options.ShowSelectedInWireframe;
			m_PlayModeDebugViewState.ShowPhysicsColliders = options.ShowPhysicsColliders;
			m_PlayModeDebugViewState.PhysicsColliderMode = options.PhysicsColliderMode;
			m_PlayModeDebugViewState.ShowPhysicsCollidersOnTop = options.ShowPhysicsCollidersOnTop;
			m_PlayModeDebugViewState.ShowShadowCascades = options.ShowShadowCascades;
			m_PlayModeDebugViewState.ShowCascadeFrustums = options.ShowCascadeFrustums;
			m_PlayModeDebugViewState.ShowLightComplexity = options.ShowLightComplexity;
			m_PlayModeDebugViewState.ShowMaterialComplexity = options.ShowMaterialComplexity;
			m_PlayModeDebugViewState.RendererDebugView = m_SceneRenderer->GetDebugViewMode();
		}
		m_PlayModeDebugViewState.ShowBoundingBoxes = m_ShowBoundingBoxes;
		m_PlayModeDebugViewState.ShowEntityIcons = m_ShowEntityIcons;
		m_PlayModeDebugViewState.CameraFrustumMode = m_CameraFrustumMode;
		m_PlayModeDebugViewState.LightVolumeMode = m_LightVolumeMode;
		m_PlayModeDebugViewState.DisplayMode = m_EditorViewport ? m_EditorViewport->GetDisplayMode() : Viewport::DisplayMode::Lit;

		m_PlayModeDebugViewsSuspended = true;
		ResetRendererDebugViews();

		if (m_SceneRendererPanel)
			m_SceneRendererPanel->SetDebugViewsRuntimeSuspended(true);
		if (m_RendererDebuggerPanel)
			m_RendererDebuggerPanel->SetDebugViewsRuntimeSuspended(true);
	}

	void EditorLayer::RestoreRendererDebugViewsAfterPlay()
	{
		if (!m_PlayModeDebugViewsSuspended)
			return;

		if (m_SceneRenderer)
		{
			auto& options = m_SceneRenderer->GetOptions();
			options.ShowGrid = m_PlayModeDebugViewState.ShowGrid;
			options.ShowSelectedInWireframe = m_PlayModeDebugViewState.ShowSelectedInWireframe;
			options.ShowPhysicsColliders = m_PlayModeDebugViewState.ShowPhysicsColliders;
			options.PhysicsColliderMode = m_PlayModeDebugViewState.PhysicsColliderMode;
			options.ShowPhysicsCollidersOnTop = m_PlayModeDebugViewState.ShowPhysicsCollidersOnTop;
			options.ShowShadowCascades = m_PlayModeDebugViewState.ShowShadowCascades;
			options.ShowCascadeFrustums = m_PlayModeDebugViewState.ShowCascadeFrustums;
			options.ShowLightComplexity = m_PlayModeDebugViewState.ShowLightComplexity;
			options.ShowMaterialComplexity = m_PlayModeDebugViewState.ShowMaterialComplexity;
			m_SceneRenderer->SetDebugViewMode(m_PlayModeDebugViewState.RendererDebugView);
		}

		m_ShowPhysicsColliders = m_PlayModeDebugViewState.ShowPhysicsColliders;
		m_ShowBoundingBoxes = m_PlayModeDebugViewState.ShowBoundingBoxes;
		m_ShowEntityIcons = m_PlayModeDebugViewState.ShowEntityIcons;
		m_CameraFrustumMode = m_PlayModeDebugViewState.CameraFrustumMode;
		m_LightVolumeMode = m_PlayModeDebugViewState.LightVolumeMode;

		if (m_EditorViewport)
			m_EditorViewport->SetDisplayMode(m_PlayModeDebugViewState.DisplayMode);

		m_PlayModeDebugViewsSuspended = false;
		if (m_SceneRendererPanel)
			m_SceneRendererPanel->SetDebugViewsRuntimeSuspended(false);
		if (m_RendererDebuggerPanel)
			m_RendererDebuggerPanel->SetDebugViewsRuntimeSuspended(false);
	}

	void EditorLayer::UpdateDiscordPresence()
	{
		if (!DiscordSocial::IsReady())
			return;

		// Driven from OnUpdate rather than the scene-state transitions so that project loads,
		// scene switches and renames are all covered by one path. DiscordSocial::SetPresence
		// drops an unchanged payload, so this costs a struct compare on a steady frame.

		// Image keys reference assets uploaded to the Discord application's Art Assets page
		// (Developer Portal -> your app -> Rich Presence -> Art Assets). Upload:
		//   "lux_logo"        - the large square icon (the only asset that really matters)
		//   "mode_play"       - small badge shown while playing
		//   "mode_simulate"   - small badge shown while simulating
		// A missing key just renders no image, so partial uploads degrade gracefully.
		DiscordSocial::PresenceInfo presence;
		presence.LargeImage = "lux_logo";
		presence.LargeText = LUX_EDITOR_NAME " " LUX_VERSION_DISPLAY;

		const char* verb = "Editing";
		switch (m_SceneState)
		{
			case SceneState::Play:
				verb = "Playing";
				presence.SmallImage = "mode_play";
				presence.SmallText = "Play mode";
				break;
			case SceneState::Simulate:
				verb = "Simulating";
				presence.SmallImage = "mode_simulate";
				presence.SmallText = "Simulate mode";
				break;
			default:
				break;
		}

		if (!Project::GetActive())
		{
			presence.Details = "In the editor";
			presence.State = "No project open";
		}
		else
		{
			presence.Details = std::format("{} {}", verb, Project::GetProjectName());
			presence.State = m_ActiveScene ? m_ActiveScene->GetName() : std::string("No scene");
		}

		DiscordSocial::SetPresence(presence);
	}

	void EditorLayer::OnScenePlay()
	{
		if (m_PrefabEditMode)   // no play while editing a prefab in isolation
			return;
		if (m_SceneState == SceneState::Simulate)
			OnSceneStop();

		// First, so anything logged while starting this session (script errors) stays.
		if (m_ConsolePanel)
			m_ConsolePanel->OnScenePlay();

		m_Workspaces->BeginPlay();
		SuspendRendererDebugViewsForPlay();
		m_SceneState = SceneState::Play;

		m_ActiveScene = Scene::Copy(m_EditorScene);

		m_ActiveScene->OnRuntimeStart();
		m_PanelManager->SetSceneContext(m_ActiveScene);

		if (m_EditorViewport)
		{
			m_EditorViewport->SetScene(m_ActiveScene);
			m_EditorViewport->SyncSceneViewport(m_ActiveScene);
			m_Framebuffer = m_EditorViewport->GetFramebuffer();
			m_SceneRenderer = m_EditorViewport->GetSceneRenderer();
		}

		ResetRendererDebugViews();
		if (m_SceneRendererPanel)
			m_SceneRendererPanel->SetContext(m_SceneRenderer);
		if (m_RendererDebuggerPanel)
			m_RendererDebuggerPanel->SetContext(m_SceneRenderer);
		if (m_ProfilerPanel)
			m_ProfilerPanel->SetContext(m_SceneRenderer);
		if (m_CloudDebugPanel)
			m_CloudDebugPanel->SetContext(m_SceneRenderer);

		// The game is played in the Game View: open it if it was closed and bring it to the front.
		if (PanelData* gameViewData = m_PanelManager->GetPanelData(Hash::GenerateFNVHash(GAME_VIEW_PANEL_ID)))
			gameViewData->IsOpen = true;
		if (m_GameViewPanel)
			m_GameViewPanel->RequestFocus();

		BeginPlayUndoHistory();   // transient play-mode undo, over the runtime scene
	}

	void EditorLayer::OnSceneSimulate()
	{
		if (m_PrefabEditMode)   // no simulate while editing a prefab in isolation
			return;
		if (m_SceneState == SceneState::Play)
			OnSceneStop();

		m_SceneState = SceneState::Simulate;

		m_ActiveScene = Scene::Copy(m_EditorScene);

		m_ActiveScene->OnSimulationStart();
		m_PanelManager->SetSceneContext(m_ActiveScene);

		if (m_EditorViewport)
		{
			m_EditorViewport->SetScene(m_ActiveScene);
			m_EditorViewport->SyncSceneViewport(m_ActiveScene);
			m_Framebuffer = m_EditorViewport->GetFramebuffer();
			m_SceneRenderer = m_EditorViewport->GetSceneRenderer();
		}

		if (m_SceneRendererPanel)
			m_SceneRendererPanel->SetContext(m_SceneRenderer);
		if (m_RendererDebuggerPanel)
			m_RendererDebuggerPanel->SetContext(m_SceneRenderer);
		if (m_ProfilerPanel)
			m_ProfilerPanel->SetContext(m_SceneRenderer);
		if (m_CloudDebugPanel)
			m_CloudDebugPanel->SetContext(m_SceneRenderer);

		BeginPlayUndoHistory();   // transient play-mode undo, over the runtime scene
	}

	void EditorLayer::OnSceneStop()
	{
		LUX_CORE_ASSERT(m_SceneState == SceneState::Play || m_SceneState == SceneState::Simulate);

		const bool restoreDebugViews = m_SceneState == SceneState::Play;
		Localization::ResetLanguage(); // what a script picked while playing
		if (m_SceneState == SceneState::Play)
			m_ActiveScene->OnRuntimeStop();
		else if (m_SceneState == SceneState::Simulate)
			m_ActiveScene->OnSimulationStop();

		m_SceneState = SceneState::Edit;
		m_ActiveScene = m_EditorScene;
		// What the game rebound during Play is not the project's.
		InputActions::Close();

		// The transient play-mode history is meaningless once we're back to the editor scene.
		m_PlayUndoStack.clear();
		m_PlayRedoStack.clear();
		m_UndoCommitPending = false;

		m_PanelManager->SetSceneContext(m_ActiveScene);

		if (m_EditorViewport)
		{
			m_EditorViewport->SetScene(m_ActiveScene);
			m_EditorViewport->SyncSceneViewport(m_ActiveScene);
			m_Framebuffer = m_EditorViewport->GetFramebuffer();
			m_SceneRenderer = m_EditorViewport->GetSceneRenderer();
		}

		if (restoreDebugViews)
		{
			RestoreRendererDebugViewsAfterPlay();
			m_FocusSceneViewRequested = m_Workspaces->EndPlay();
		}

		if (m_SceneRendererPanel)
			m_SceneRendererPanel->SetContext(m_SceneRenderer);
		if (m_RendererDebuggerPanel)
			m_RendererDebuggerPanel->SetContext(m_SceneRenderer);
		if (m_ProfilerPanel)
			m_ProfilerPanel->SetContext(m_SceneRenderer);
		if (m_CloudDebugPanel)
			m_CloudDebugPanel->SetContext(m_SceneRenderer);

		ApplyKeptClouds(); // last: the edit history is the edited scene's again
	}

	void EditorLayer::OnScenePause()
	{
		if (m_SceneState != SceneState::Edit)
			m_ActiveScene->SetPaused(!m_ActiveScene->IsPaused());
	}

	void EditorLayer::OnSceneStepFrame()
	{
		if (m_SceneState != SceneState::Edit && m_ActiveScene->IsPaused())
			m_ActiveScene->Step(1);
	}

	void EditorLayer::OnDuplicateEntity()
	{
		if (m_SceneState != SceneState::Edit)
			return;

		Entity selectedEntity = {};
		if (m_SceneHierarchyPanel)
			selectedEntity = m_SceneHierarchyPanel->GetSelectedEntity();
		if (selectedEntity)
		{
			Entity newEntity = m_EditorScene->DuplicateEntity(selectedEntity);
			if (!newEntity)
				return;
			if (m_SceneHierarchyPanel)
				m_SceneHierarchyPanel->SetSelectedEntity(newEntity);
			EditorStack::Get().MarkSceneEdited("Duplicate Entity");
		}
	}
}

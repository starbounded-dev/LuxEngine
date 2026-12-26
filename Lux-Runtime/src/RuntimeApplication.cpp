// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "RuntimeLayer.h"
#include "RuntimeSplash.h"

#include "Lux/Utilities/FileSystem.h"
#include "Lux/Serialization/Obfuscation.h"

// Every "Resources/..", "DotNet/.." and "Assets/.." load, and the logs folder, are relative to the working
// directory, so an exported game started from a shortcut, a launcher or a terminal elsewhere would find
// nothing. Main calls this before the log starts: work from the executable's folder when it holds the
// export's Assets. A runtime run from the build tree has no Assets beside it and keeps its working
// directory (the project is passed on the command line). A relative project path therefore means a path
// in the export folder.
// The 64-byte block an obfuscated export patches with the game's key (Obfuscation.h). Volatile and with external
// linkage so no optimizer drops it or folds it to its build-time contents.
extern "C" volatile uint8_t g_LuxObfuscationKeyBlock[Lux::Obfuscation::KeyBlockSize] = { LUX_OBFUSCATION_KEY_BLOCK_INIT };

namespace Lux
{
	static void UseExportFolderAsWorkingDirectory()
	{
		std::error_code ec;
		const std::filesystem::path folder = FileSystem::GetExecutablePath().parent_path();
		// Data/ holds an export's files; an export from before that folder existed keeps them beside the executable.
		for (const std::filesystem::path& candidate : { folder / "Data", folder })
		{
			if (!candidate.empty() && std::filesystem::exists(candidate / "Assets" / "Project.luxruntime", ec))
			{
				std::filesystem::current_path(candidate, ec);
				return;
			}
		}
	}
}
#define LUX_ENTRY_PREPARE() ::Lux::UseExportFolderAsWorkingDirectory()
// Crash reports are named after the game: the exported executable carries its name.
#define LUX_CRASH_WATCHDOG ::Lux::FileSystem::GetExecutablePath().stem().wstring()

#include "Lux/EntryPoint.h"
#include "Lux/Renderer/Mesh.h"
#include "Lux/Renderer/RHI/RHIDevice.h"
#include "Lux/Renderer/Renderer.h"
#include "Lux/Renderer/Shader.h"
#include "Lux/Utilities/CommandLineParser.h"
#include "Lux/Utilities/FileSystem.h"
#include "Lux/Core/ApplicationSettings.h"
#include "Lux/Core/PlayerSettings.h"

#include "Lux/Serialization/Yaml.h"

namespace Lux
{
	namespace
	{
		constexpr const char* s_RuntimeProjectFile = "Project.luxruntime";
		constexpr const char* s_RuntimeSettingsFile = "RuntimeSettings.yaml";
		constexpr const char* s_RuntimeShaderPackFile = "ShaderPack.lsp";

		std::filesystem::path ResolveRuntimeProjectFile(const std::filesystem::path& projectPath)
		{
			if (projectPath.empty())
				return std::filesystem::path("Assets") / s_RuntimeProjectFile;

			if (projectPath.extension() == ".luxruntime")
				return projectPath;

			const std::filesystem::path assetDirectoryPath = projectPath / "Assets" / s_RuntimeProjectFile;
			if (std::filesystem::exists(assetDirectoryPath))
				return assetDirectoryPath;

			// The export folder itself (what the tests and launchers pass): its files are in Data/.
			const std::filesystem::path dataDirectoryPath = projectPath / "Data" / "Assets" / s_RuntimeProjectFile;
			if (std::filesystem::exists(dataDirectoryPath))
				return dataDirectoryPath;

			return projectPath / s_RuntimeProjectFile;
		}

		void ApplyRuntimeSettings(ApplicationSpecification& specification, const std::filesystem::path& projectPath, bool& enableVR)
		{
			const std::filesystem::path runtimeProjectFile = ResolveRuntimeProjectFile(projectPath);
			const std::filesystem::path settingsFile = runtimeProjectFile.parent_path() / s_RuntimeSettingsFile;
			if (!std::filesystem::exists(settingsFile))
				return;

			Yaml::Node data;
			try
			{
				data = Yaml::LoadFile(settingsFile.string());
			}
			catch (const Yaml::Exception& e)
			{
				LUX_CORE_WARN("Could not load runtime settings '{}': {}", settingsFile.string(), e.what());
				return;
			}

			Yaml::Node runtimeNode = data["Runtime"];
			if (!runtimeNode)
				runtimeNode = data;

			specification.Name = runtimeNode["GameName"].as<std::string>(specification.Name);
			specification.WindowWidth = runtimeNode["WindowWidth"].as<uint32_t>(specification.WindowWidth);
			specification.WindowHeight = runtimeNode["WindowHeight"].as<uint32_t>(specification.WindowHeight);
			specification.Fullscreen = runtimeNode["Fullscreen"].as<bool>(specification.Fullscreen);
			specification.VSync = runtimeNode["VSync"].as<bool>(specification.VSync);
			// A game made for the LUX OPTIC headset can start in VR without --vr.
			enableVR = runtimeNode["VR"].as<bool>(enableVR);

			// Optional per-game threading override (defaults to whatever CreateApplication resolved).
			const std::string threadingPolicy = runtimeNode["ThreadingPolicy"].as<std::string>("");
			if (!threadingPolicy.empty())
				specification.CoreThreadingPolicy = ThreadingPolicyFromString(threadingPolicy);

			// Optional per-game async transfer-queue override (default off). No-op when
			// the GPU lacks a dedicated transfer queue — see Renderer::UseAsyncTransferQueue.
			// Off by default: the copy path emits transfer-queue-illegal barriers for
			// keepInitialState resources (see Renderer.cpp s_AsyncTransferEnabled).
			Renderer::SetAsyncTransferQueueEnabled(runtimeNode["AsyncTransferQueue"].as<bool>(false));

			std::filesystem::path iconPath = runtimeNode["IconPath"].as<std::string>("");
			if (!iconPath.empty())
			{
				if (iconPath.is_relative())
					iconPath = (settingsFile.parent_path() / iconPath).lexically_normal();
				specification.IconPath = iconPath;
			}

			// What the player chose in the game's options wins over what it was exported with.
			PlayerSettings::Open(PlayerSettings::FilePath(specification.Name));
			specification.WindowWidth = PlayerSettings::Get(PlayerSettings::Width).value_or(specification.WindowWidth);
			specification.WindowHeight = PlayerSettings::Get(PlayerSettings::Height).value_or(specification.WindowHeight);
			specification.Fullscreen = PlayerSettings::Get(PlayerSettings::Fullscreen).value_or(specification.Fullscreen) != 0;
			specification.VSync = PlayerSettings::Get(PlayerSettings::VSync).value_or(specification.VSync) != 0;

			// Shown in its own window while the (long, blocking) startup runs: the optional image, or a card with the
			// game's name. The layer hides it once the game is drawing.
			std::filesystem::path splashPath = runtimeNode["SplashPath"].as<std::string>("");
			if (!splashPath.empty() && splashPath.is_relative())
				splashPath = (settingsFile.parent_path() / splashPath).lexically_normal();
			RuntimeSplash::Show(splashPath, specification.Name);
#ifdef LUX_PLATFORM_WINDOWS
			// The game window stays hidden behind the splash until it has an image (RuntimeLayer::OnUpdate).
			specification.DeferWindowShow = true;
#endif
		}

		void ApplyRuntimeShaderPack(ApplicationSpecification& specification, const std::filesystem::path& projectPath)
		{
			const std::filesystem::path runtimeProjectFile = ResolveRuntimeProjectFile(projectPath);
			const std::filesystem::path exportRoot = runtimeProjectFile.parent_path().parent_path();
			const std::filesystem::path shaderPackPath = exportRoot / "Assets" / s_RuntimeShaderPackFile;
			if (std::filesystem::exists(shaderPackPath))
				specification.RenderConfig.ShaderPackPath = shaderPackPath.string();
		}
	}

	class RuntimeApplication : public Application
	{
	public:
		RuntimeApplication(const ApplicationSpecification& specification, std::filesystem::path projectPath, bool enableVR)
			: Application(specification), m_ProjectPath(std::move(projectPath)), m_EnableVR(enableVR)
		{
			s_IsRuntime = true;

			const bool canTraceRays = Renderer::GetShaderLibrary()->HasRayTracingShaders() && RHIDevice::SupportsRayQuery();
			MeshSource::SetCPUGeometryRetention(canTraceRays
				? MeshSource::CPUGeometryRetention::Packed : MeshSource::CPUGeometryRetention::PositionsOnly);
		}

		void OnInit() override
		{
			PushLayer(new RuntimeLayer(m_ProjectPath, m_EnableVR));
		}

	private:
		std::filesystem::path m_ProjectPath;
		bool m_EnableVR = false;
	};

	Application* CreateApplication(int argc, char** argv)
	{
		// Before any file is read: an obfuscated export's packs open with this key.
		if (const std::optional<Obfuscation::Key> key = Obfuscation::ReadKeyBlock(g_LuxObfuscationKeyBlock))
			Obfuscation::SetActiveKey(*key);

		CommandLineParser cli(argc, argv);

		const std::string_view workingDirectory = cli.GetOpt("C");
		if (!workingDirectory.empty())
			FileSystem::SetWorkingDirectory(workingDirectory);

		std::filesystem::path projectPath = ".";
		if (std::string_view projectOpt = cli.GetOpt("project"); !projectOpt.empty())
			projectPath = projectOpt;
		else
		{
			std::vector<std::string_view> rawArgs = cli.GetRawArgs();
			if (!rawArgs.empty())
				projectPath = rawArgs.front();
		}

		ApplicationSpecification specification;
		specification.Name = LUX_VERSION_LONG;
		specification.WindowWidth = 1920;
		specification.WindowHeight = 1080;
		specification.WindowDecorated = true;
		specification.Fullscreen = false;
		specification.Resizable = false;
		specification.StartMaximized = false;
#ifdef LUX_DIST
		specification.EnableImGui = false; // Shipping builds carry no ImGui overlay.
#else
		specification.EnableImGui = true; // Shared accessibility menu and caption/cue overlay.
#endif
		specification.VSync = true;
		specification.IconPath = "Resources/Editor/LuxIcon.png";
		specification.RenderConfig.FramesInFlight = 3;
		// Base policy from App.lsettings (defaults to multi-threaded); RuntimeSettings.yaml may override per-game.
		{
			ApplicationSettings settings("App.lsettings");
			specification.CoreThreadingPolicy = ThreadingPolicyFromString(settings.Get("Core.ThreadingPolicy", "Multi"));
		}
		bool enableVR = false;
		ApplyRuntimeSettings(specification, projectPath, enableVR);
		// Match the editor's launch-only verification override without saving preferences.
		if (FileSystem::HasEnvironmentVariable("LUX_THREADING_POLICY"))
			specification.CoreThreadingPolicy = ThreadingPolicyFromString(FileSystem::GetEnvironmentVariable("LUX_THREADING_POLICY"));

		// --vr wins over the settings file. It takes no value, so a raw argument right after it was
		// meant as the project path; the parser cannot tell, so say how to write it instead.
		if (cli.HaveOpt("vr"))
		{
			enableVR = true;
			if (const std::string_view value = cli.GetOpt("vr"); !value.empty())
				LUX_CORE_WARN_TAG("VR", "'--vr' takes no value but was given '{}'. Put the project path first, or pass it as --project=<path>.", value);
		}

		ApplyRuntimeShaderPack(specification, projectPath);

		return new RuntimeApplication(specification, projectPath, enableVR);
	}
}

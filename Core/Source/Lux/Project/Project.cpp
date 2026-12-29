// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "Project.h"

#include "ProjectSerializer.h"

#include "Lux/Audio/AudioEngine.h"
#include "Lux/Scripting/ScriptEngine.h"
#include "Lux/Core/Input.h"
#include "Lux/Renderer/Mesh.h"

namespace Lux
{
	const char* RuntimeExportTargetToString(RuntimeExportTarget target)
	{
		switch (target)
		{
			case RuntimeExportTarget::Debug: return "Debug";
			case RuntimeExportTarget::Release: return "Release";
			case RuntimeExportTarget::Dist: return "Dist";
		}

		return "Release";
	}

	RuntimeExportTarget RuntimeExportTargetFromString(std::string_view value)
	{
		if (value == "Debug" || value == "0")
			return RuntimeExportTarget::Debug;
		if (value == "Dist" || value == "2")
			return RuntimeExportTarget::Dist;
		return RuntimeExportTarget::Release;
	}

	std::filesystem::path Project::GetAssetAbsolutePath(const std::filesystem::path& path) const
	{
		return GetAssetDirectory() / path;
	}

	void Project::ReloadScriptEngine()
	{
		ScriptEngine::GetMutable().ReloadAppAssembly();
	}

	namespace {

		// A project can ship its own gamecontrollerdb.txt next to the project file; it is layered on
		// top of GLFW's built-in mappings and Resources/gamecontrollerdb.txt.
		void LoadProjectGamepadMappings(const std::filesystem::path& projectDirectory)
		{
			const std::filesystem::path mappings = projectDirectory / "gamecontrollerdb.txt";
			if (!projectDirectory.empty() && std::filesystem::exists(mappings))
				Input::LoadGamepadMappings(mappings);
		}

	}

	void Project::SetActive(Ref<Project> project)
	{
		MeshSource::SetCompactIndices(project && project->GetConfig().SceneRenderer.CompactMeshIndices); // before any mesh loads
		MeshSource::SetSkinnedLODs(project && project->GetConfig().SceneRenderer.SkinnedMeshLODs);
		if (s_AssetManager)
		{
			s_AssetManager->Shutdown();
			s_AssetManager = nullptr;
		}

		s_ActiveProject = project;
		if (!s_ActiveProject)
			return;

		s_ActiveProject->m_Config.ProjectDirectory = s_ActiveProject->m_ProjectDirectory;
		s_ActiveProject->m_Config.ProjectFileName = s_ActiveProject->m_ProjectFilePath.filename().string();

		if (AudioEngine::HasInitializedEngine())
		{
			AudioEngine::Shutdown();
		}

		LoadProjectGamepadMappings(s_ActiveProject->m_ProjectDirectory);

		s_AssetManager = Ref<EditorAssetManager>::Create();

		if (!s_ActiveProject->m_Config.StartScene.empty())
			s_ActiveProject->m_Config.StartSceneHandle = GetEditorAssetManager()->GetAssetHandleFromFilePath(s_ActiveProject->m_Config.StartScene);
		else if (s_ActiveProject->m_Config.StartSceneHandle)
		{
			AssetMetadata startSceneMetadata = GetEditorAssetManager()->GetMetadata(s_ActiveProject->m_Config.StartSceneHandle);
			if (startSceneMetadata.IsValid())
				s_ActiveProject->m_Config.StartScene = startSceneMetadata.FilePath.generic_string();
		}

		if (!s_ActiveProject->m_Config.RuntimeExport.IconPath.empty())
			s_ActiveProject->m_Config.RuntimeExport.IconHandle = GetEditorAssetManager()->GetAssetHandleFromFilePath(s_ActiveProject->m_Config.RuntimeExport.IconPath);
		else if (s_ActiveProject->m_Config.RuntimeExport.IconHandle)
		{
			AssetMetadata iconMetadata = GetEditorAssetManager()->GetMetadata(s_ActiveProject->m_Config.RuntimeExport.IconHandle);
			if (iconMetadata.IsValid())
				s_ActiveProject->m_Config.RuntimeExport.IconPath = iconMetadata.FilePath.generic_string();
		}

		if (!AudioEngine::HasInitializedEngine())
		{
			AudioEngine::Init();
		}

		// (Re)load scripting assemblies for the newly active project. Shutdown unloads any
		// previous ALC (safe no-op on first activation). The host itself is initialized once by
		// Application. This is the editor path; the runtime loads via RuntimeLayer.
		ScriptEngine& scriptEngine = ScriptEngine::GetMutable();
		scriptEngine.Shutdown();
		scriptEngine.Initialize(s_ActiveProject);
		scriptEngine.LoadProjectAssembly();
	}

	void Project::SetActiveRuntime(Ref<Project> project, Ref<AssetPack> assetPack)
	{
		MeshSource::SetCompactIndices(project && project->GetConfig().SceneRenderer.CompactMeshIndices); // before any mesh loads
		MeshSource::SetSkinnedLODs(project && project->GetConfig().SceneRenderer.SkinnedMeshLODs);
		if (s_AssetManager)
		{
			s_AssetManager->Shutdown();
			s_AssetManager = nullptr;
		}

		s_ActiveProject = project;
		if (AudioEngine::HasInitializedEngine())
		{
			AudioEngine::Shutdown();
		}

		if (!s_ActiveProject)
			return;

		if (s_ActiveProject->m_ProjectDirectory.empty())
			s_ActiveProject->m_ProjectDirectory = s_ActiveProject->m_Config.ProjectDirectory;
		if (s_ActiveProject->m_ProjectFilePath.empty() && !s_ActiveProject->m_ProjectDirectory.empty())
			s_ActiveProject->m_ProjectFilePath = s_ActiveProject->m_ProjectDirectory / s_ActiveProject->m_Config.ProjectFileName;

		s_ActiveProject->m_Config.ProjectDirectory = s_ActiveProject->m_ProjectDirectory;
		s_ActiveProject->m_Config.ProjectFileName = s_ActiveProject->m_ProjectFilePath.filename().string();

		LoadProjectGamepadMappings(s_ActiveProject->m_ProjectDirectory);

		s_AssetManager = Ref<RuntimeAssetManager>::Create();
		GetRuntimeAssetManager()->SetAssetPack(assetPack);

		if (!AudioEngine::HasInitializedEngine())
		{
			AudioEngine::Init();
		}
	}

	Ref<Project> Project::New()
	{
		Ref<Project> project = Ref<Project>::Create();
		project->m_Config.DefaultNamespace = project->m_Config.Name;
		SetActive(project);
		return s_ActiveProject;
	}

	Ref<Project> Project::LoadRuntime(const std::filesystem::path& path, Ref<AssetPack> assetPack)
	{
		Ref<Project> project = Ref<Project>::Create();

		ProjectSerializer serializer(project);
		if (!serializer.DeserializeRuntime(path))
			return nullptr;

		project->m_ProjectFilePath = path.lexically_normal();
		project->m_ProjectDirectory = path.parent_path();
		project->m_Config.ProjectDirectory = project->m_ProjectDirectory;
		project->m_Config.ProjectFileName = project->m_ProjectFilePath.filename().string();

		SetActiveRuntime(project, assetPack);
		if (!AudioEngine::HasInitializedEngine())
		{
			LUX_CORE_ERROR_TAG("Audio", "Cannot start runtime audio: audio initialization failed");
			SetActiveRuntime(nullptr, nullptr);
			return nullptr;
		}
		// Exports made with FMOD list banks; their Sound assets (if any) still play.
		if (!project->GetConfig().Audio.RuntimeBanks.Banks.empty())
			LUX_CORE_WARN_TAG("Audio", "This export carries FMOD banks, which are ignored; re-export to drop them");
		return s_ActiveProject;
	}

	Ref<Project> Project::Load(const std::filesystem::path& path)
	{
		Ref<Project> project = Ref<Project>::Create();

		ProjectSerializer serializer(project);
		if (!serializer.Deserialize(path))
			return nullptr;

		project->m_ProjectFilePath = path.lexically_normal();
		project->m_ProjectDirectory = path.parent_path();
		project->m_Config.ProjectDirectory = project->m_ProjectDirectory;
		project->m_Config.ProjectFileName = project->m_ProjectFilePath.filename().string();
		SetActive(project);
		return s_ActiveProject;
	}

	bool Project::SaveActive(const std::filesystem::path& path)
	{
		LUX_CORE_ASSERT(s_ActiveProject);

		if (!s_ActiveProject->m_Config.StartScene.empty() && GetEditorAssetManager())
			s_ActiveProject->m_Config.StartSceneHandle = GetEditorAssetManager()->GetAssetHandleFromFilePath(s_ActiveProject->m_Config.StartScene);

		if (!s_ActiveProject->m_Config.RuntimeExport.IconPath.empty() && GetEditorAssetManager())
			s_ActiveProject->m_Config.RuntimeExport.IconHandle = GetEditorAssetManager()->GetAssetHandleFromFilePath(s_ActiveProject->m_Config.RuntimeExport.IconPath);

		if (s_ActiveProject->m_Config.DefaultNamespace.empty())
			s_ActiveProject->m_Config.DefaultNamespace = s_ActiveProject->m_Config.Name;

		s_ActiveProject->m_ProjectFilePath = path.lexically_normal();
		s_ActiveProject->m_ProjectDirectory = path.parent_path();
		s_ActiveProject->m_Config.ProjectDirectory = s_ActiveProject->m_ProjectDirectory;
		s_ActiveProject->m_Config.ProjectFileName = s_ActiveProject->m_ProjectFilePath.filename().string();

		ProjectSerializer serializer(s_ActiveProject);
		if (!serializer.Serialize(path))
			return false;

		return true;
	}

	void Project::OnSerialized()
	{
	}

	void Project::OnDeserialized()
	{
		if (m_Config.DefaultNamespace.empty())
			m_Config.DefaultNamespace = m_Config.Name;

		if (m_Config.ScriptModulePath.empty())
			m_Config.ScriptModulePath = std::filesystem::path("Scripts/Binaries") / (m_Config.Name + ".dll");

		if (m_Config.RuntimeExport.GameName.empty())
			m_Config.RuntimeExport.GameName = m_Config.Name;
	}
}

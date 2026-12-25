// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "SceneRecovery.h"

#include "Lux/Scene/Components.h"
#include "Lux/Scene/Entity.h"
#include "Lux/Scene/SceneSerializer.h"
#include "Lux/Utilities/FileSystem.h"

#include <chrono>
#include <fstream>

namespace Lux::SceneRecovery {

	std::filesystem::path PathFor(const std::filesystem::path& cacheDirectory, const std::filesystem::path& assetDirectory,
		const std::filesystem::path& scenePath)
	{
		const std::filesystem::path directory = cacheDirectory / "Autosave";
		if (scenePath.empty())
			return directory / "Untitled.luxscene";

		// scenePath is relative to the assets, or absolute after Save As.
		std::filesystem::path relative = (assetDirectory / scenePath).lexically_normal().lexically_relative(assetDirectory.lexically_normal());
		if (relative.empty() || *relative.begin() == "..")
			relative = scenePath.filename();
		return directory / relative;
	}

	bool Write(const Ref<Scene>& scene, const std::filesystem::path& recoveryPath)
	{
		std::error_code error;
		std::filesystem::create_directories(recoveryPath.parent_path(), error);
		return !error && SceneSerializer(scene).Serialize(recoveryPath);
	}

	bool IsNewer(const std::filesystem::path& recoveryPath, const std::filesystem::path& sceneFile)
	{
		std::error_code error;
		const auto recoveryTime = std::filesystem::last_write_time(recoveryPath, error);
		if (error)
			return false;
		const auto sceneTime = std::filesystem::last_write_time(sceneFile, error);
		return error || recoveryTime > sceneTime;
	}

	Ref<Scene> Load(const std::filesystem::path& recoveryPath)
	{
		Ref<Scene> scene = CreateRef<Scene>();
		if (!SceneSerializer(scene).Deserialize(recoveryPath))
			return nullptr;
		return scene;
	}

	void Remove(const std::filesystem::path& recoveryPath)
	{
		std::error_code error;
		std::filesystem::remove(recoveryPath, error);
		if (error)
			LUX_CORE_WARN_TAG("Editor", "Could not delete the autosave '{}': {}", recoveryPath.string(), error.message());
	}

#ifndef LUX_DIST
	bool RunSelfTests(const std::filesystem::path& directory, std::vector<std::string>& failures)
	{
		const size_t before = failures.size();
		const std::filesystem::path assets = directory / "Assets";
		const std::filesystem::path cache = directory / "Cache";

		if (PathFor(cache, assets, "Scenes/A.luxscene") != cache / "Autosave" / "Scenes/A.luxscene" ||
			PathFor(cache, assets, assets / "Scenes/A.luxscene") != cache / "Autosave" / "Scenes/A.luxscene" ||
			PathFor(cache, assets, {}) != cache / "Autosave" / "Untitled.luxscene")
			failures.push_back("Autosave: wrong recovery path");

		const std::filesystem::path sceneFile = assets / "Scenes/A.luxscene";
		const std::filesystem::path recovery = PathFor(cache, assets, "Scenes/A.luxscene");
		Ref<Scene> scene = CreateRef<Scene>();
		const UUID kept = scene->CreateEntity("Recovered").GetUUID();

		std::error_code error;
		std::filesystem::create_directories(sceneFile.parent_path(), error);
		std::ofstream(sceneFile) << "Scene: old\n";

		if (!Write(scene, recovery))
			failures.push_back("Autosave: the recovery copy was not written");
		std::filesystem::last_write_time(sceneFile, std::filesystem::file_time_type::clock::now() - std::chrono::minutes(1), error);
		if (!IsNewer(recovery, sceneFile))
			failures.push_back("Autosave: a newer copy was not offered");
		std::filesystem::last_write_time(sceneFile, std::filesystem::file_time_type::clock::now() + std::chrono::minutes(1), error);
		if (IsNewer(recovery, sceneFile))
			failures.push_back("Autosave: a copy older than the scene was offered");

		const Ref<Scene> loaded = Load(recovery);
		if (!loaded || !loaded->TryGetEntityWithUUID(kept))
			failures.push_back("Autosave: the recovered scene lost its entity");

		Remove(recovery);
		if (std::filesystem::exists(recovery, error) || IsNewer(recovery, sceneFile))
			failures.push_back("Autosave: the copy was not removed");
		return failures.size() == before;
	}
#endif

}

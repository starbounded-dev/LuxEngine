// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "SkeletalAssetExtraction.h"

#include "Lux/Animation/AnimationEvents.h"
#include "Lux/Asset/AssetExtensions.h"
#include "Lux/Asset/AssetManager.h"
#include "Lux/Asset/AssetManager/EditorAssetManager.h"
#include "Lux/Asset/AssetReference.h"
#include "Lux/Asset/SkeletalImporter.h"
#include "Lux/Project/Project.h"
#include "Lux/Serialization/FileStream.h"
#include "Lux/Utilities/FileSystem.h"

#include <fstream>
#include <set>

namespace Lux
{
	namespace
	{
		std::string FileSafe(const std::string& name)
		{
			std::string safe;
			for (const char c : name)
				safe += (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_') ? c : '_';
			return safe.empty() ? "Animation" : safe;
		}

		// The model a clip was extracted from: the mesh source beside it whose name, plus "_", starts the clip's.
		std::filesystem::path FindClipModel(const std::filesystem::path& clipPath)
		{
			std::filesystem::path found;
			std::error_code error;
			const std::string name = clipPath.stem().string();
			for (const auto& entry : std::filesystem::directory_iterator(clipPath.parent_path(), error))
			{
				const std::filesystem::path& path = entry.path();
				const std::string stem = path.stem().string();
				if (AssetExtensions::GetAssetTypeFromExtension(path.extension().string()) == AssetType::MeshSource && name.starts_with(stem + "_") && stem.size() > found.stem().string().size())
					found = path;
			}
			return found;
		}

		template<typename T>
		bool WriteBlob(const Ref<T>& asset, const std::filesystem::path& path)
		{
			FileStreamWriter writer(path);
			asset->Serialize(&writer);
			return writer.IsStreamGood();
		}
	}

	bool ExtractSkeletalAssets(AssetHandle meshSource, SkeletalExtractionResult& result)
	{
		result = {};
		auto manager = Project::GetEditorAssetManager();
		if (!manager)
			return false;

		const AssetMetadata metadata = manager->GetMetadata(meshSource);
		if (!metadata.IsValid() || metadata.Type != AssetType::MeshSource)
		{
			LUX_CORE_ERROR("ExtractSkeletalAssets: asset is not a mesh source");
			return false;
		}

		const std::filesystem::path source = manager->GetFileSystemPath(metadata);
		Ref<Skeleton> skeleton;
		std::vector<Ref<Animation>> clips;
		if (!ImportSkeletonAndAnimations(source, skeleton, clips, metadata.MeshImport))
			return false;
		if (!skeleton)
		{
			LUX_CORE_WARN("ExtractSkeletalAssets: '{}' has no skeleton", source.filename().string());
			return false;
		}

		const std::filesystem::path stem = source.parent_path() / source.stem();
		const std::filesystem::path skeletonPath = stem.string() + ".lskel";
		if (!WriteBlob(skeleton, skeletonPath))
		{
			LUX_CORE_ERROR("ExtractSkeletalAssets: could not write '{}'", skeletonPath.string());
			return false;
		}
		result.Skeleton = manager->ImportAsset(skeletonPath);

		std::set<std::string> usedNames;
		for (Ref<Animation>& clip : clips)
		{
			std::string name = FileSafe(clip->GetName());
			for (int suffix = 2; !usedNames.insert(name).second; suffix++)
				name = FileSafe(clip->GetName()) + "_" + std::to_string(suffix);

			clip->SetSkeletonHandle(result.Skeleton);
			const std::filesystem::path clipPath = stem.string() + "_" + name + ".lanim";
			if (!WriteBlob(clip, clipPath))
			{
				LUX_CORE_ERROR("ExtractSkeletalAssets: could not write '{}'", clipPath.string());
				continue;
			}
			result.Clips.push_back(manager->ImportAsset(clipPath));
		}

		LUX_CORE_INFO("Extracted skeleton ({} bones) and {} animation(s) from '{}'", skeleton->GetNumBones(), result.Clips.size(), source.filename().string());
		return true;
	}

	bool SaveClipEvents(AssetHandle handle, std::vector<AnimationEvent> events)
	{
		auto manager = Project::GetEditorAssetManager();
		Ref<Animation> clip = AssetManager::GetAsset<Animation>(handle);
		if (!manager || !clip)
			return false;
		std::erase_if(events, [&](const AnimationEvent& event)
		{
			return event.Name.empty() || event.Time < 0.0f || event.Time > clip->GetDuration();
		});

		const std::filesystem::path clipPath = manager->GetFileSystemPath(manager->GetMetadata(handle));
		const std::filesystem::path model = FindClipModel(clipPath);
		if (!model.empty())
		{
			const std::filesystem::path eventsPath = model.parent_path() / (model.stem().string() + ".events.yaml");
			std::string yaml;
			if (std::ifstream file(eventsPath, std::ios::binary); file)
				yaml.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
			const AssetReference::PathModeScope paths;
			if (!SetClipEvents(yaml, clip->GetName(), events))
				return false;
			if (!FileSystem::WriteFileAtomically(eventsPath, yaml, true))
			{
				LUX_CORE_ERROR("SaveClipEvents: could not write '{}'", eventsPath.string());
				return false;
			}
		}

		clip->SetEvents(std::move(events));
		if (!WriteBlob(clip, clipPath))
		{
			LUX_CORE_ERROR("SaveClipEvents: could not write '{}'", clipPath.string());
			return false;
		}
		return true;
	}
}

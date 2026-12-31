// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Core/Assert.h"

namespace Lux {

	enum class AssetFlag : uint16_t
	{
		None = 0,
		Missing = BIT(0),
		Invalid = BIT(1)
	};

	enum class AssetType : uint16_t
	{
		None = 0,
		Scene,
		Prefab,
		Mesh,
		StaticMesh,
		MeshSource,
		Material,
		Texture,
		EnvMap,
		Audio,
		SoundConfig,
		SpatializationConfig,
		Font,
		Script,
		ScriptFile,
		MeshCollider,
		SoundGraphSound,
		Skeleton,
		Animation,
		AnimationGraph,
		// Legacy: FMOD Studio projects (.fspro) and banks (.bank), no longer imported. Kept so numeric
		// values, and registries that still list them, stay valid.
		AudioProject,
		AudioBank,
		AudioSurfaceTable,
		DialogueTable,
		// An editor-authored sound (.lsound) for the native audio backend. Appended, like every type,
		// so existing numeric values are unchanged.
		Sound,
		// A list of Sounds that load and unload together (.lbank).
		SoundBank,
		// A texture cut into sprites with animation clips and tile flags (.lsheet).
		SpriteSheet,
		// Math and noise nodes that drive particles (.lpgraph).
		ParticleGraph,
		// A sculpted heightmap with painted layers (.lterrain).
		Terrain,
		// The text of a game in several languages (.lstrings).
		StringTable,
		// Noise and math nodes that reshape a generated world (.ltrecipe).
		TerrainRecipe,

		// A kind of blade grass (.lgrass).
		GrassType
	};

	namespace Utils {

		inline AssetType AssetTypeFromString(std::string_view assetType)
		{
			if (assetType == "None")                return AssetType::None;
			if (assetType == "StringTable")         return AssetType::StringTable;
			if (assetType == "TerrainRecipe")       return AssetType::TerrainRecipe;
			if (assetType == "GrassType")           return AssetType::GrassType;
			if (assetType == "Scene")               return AssetType::Scene;
			if (assetType == "Prefab")              return AssetType::Prefab;
			if (assetType == "Mesh")                return AssetType::Mesh;
			if (assetType == "StaticMesh")          return AssetType::StaticMesh;
			if (assetType == "MeshAsset")           return AssetType::MeshSource; // DEPRECATED
			if (assetType == "MeshSource")          return AssetType::MeshSource;
			if (assetType == "Material")            return AssetType::Material;
			if (assetType == "Texture")             return AssetType::Texture;
			if (assetType == "EnvMap")              return AssetType::EnvMap;
			if (assetType == "Audio")               return AssetType::Audio;
			if (assetType == "SoundConfig")         return AssetType::SoundConfig;
			if (assetType == "SpatializationConfig") return AssetType::SpatializationConfig;
			if (assetType == "Font")                return AssetType::Font;
			if (assetType == "Script")              return AssetType::Script;
			if (assetType == "ScriptFile")          return AssetType::ScriptFile;
			if (assetType == "MeshCollider")        return AssetType::MeshCollider;
			if (assetType == "SoundGraphSound")     return AssetType::SoundGraphSound;
			if (assetType == "Skeleton")            return AssetType::Skeleton;
			if (assetType == "Animation")           return AssetType::Animation;
			if (assetType == "AnimationGraph")      return AssetType::AnimationGraph;
			if (assetType == "AudioProject")        return AssetType::AudioProject;
			if (assetType == "DialogueTable")       return AssetType::DialogueTable;
			if (assetType == "AudioSurfaceTable")   return AssetType::AudioSurfaceTable;
			if (assetType == "AudioBank")           return AssetType::AudioBank;
			if (assetType == "Sound")               return AssetType::Sound;
			if (assetType == "SoundBank")           return AssetType::SoundBank;
			if (assetType == "SpriteSheet")         return AssetType::SpriteSheet;
			if (assetType == "ParticleGraph")       return AssetType::ParticleGraph;
			if (assetType == "Terrain")             return AssetType::Terrain;

			return AssetType::None;
		}

		inline std::string_view AssetTypeToString(AssetType assetType)
		{
			switch (assetType)
			{
			case AssetType::None:                return "None";
			case AssetType::Scene:               return "Scene";
			case AssetType::Prefab:              return "Prefab";
			case AssetType::Mesh:                return "Mesh";
			case AssetType::StaticMesh:          return "StaticMesh";
			case AssetType::MeshSource:          return "MeshSource";
			case AssetType::Material:            return "Material";
			case AssetType::Texture:             return "Texture";
			case AssetType::EnvMap:              return "EnvMap";
			case AssetType::Audio:               return "Audio";
			case AssetType::SoundConfig:         return "SoundConfig";
			case AssetType::SpatializationConfig:return "SpatializationConfig";
			case AssetType::Font:                return "Font";
			case AssetType::Script:              return "Script";
			case AssetType::ScriptFile:          return "ScriptFile";
			case AssetType::MeshCollider:        return "MeshCollider";
			case AssetType::SoundGraphSound:     return "SoundGraphSound";
			case AssetType::Skeleton:            return "Skeleton";
			case AssetType::Animation:           return "Animation";
			case AssetType::AnimationGraph:      return "AnimationGraph";
			case AssetType::ParticleGraph:       return "ParticleGraph";
			case AssetType::TerrainRecipe:       return "TerrainRecipe";
			case AssetType::AudioProject:        return "AudioProject";
			case AssetType::DialogueTable:      return "DialogueTable";
			case AssetType::AudioSurfaceTable: return "AudioSurfaceTable";
			case AssetType::AudioBank:           return "AudioBank";
			case AssetType::Sound:               return "Sound";
			case AssetType::SoundBank:           return "SoundBank";
			case AssetType::SpriteSheet:         return "SpriteSheet";
			case AssetType::Terrain:             return "Terrain";
			case AssetType::StringTable:         return "StringTable";
			case AssetType::GrassType:           return "GrassType";
			}

			LUX_CORE_ASSERT(false, "Unknown Asset Type");
			return "None";
		}

	} // namespace Utils

	// Public wrappers in the Lux namespace to match declarations in Asset.h.
	// The implementation lives in Utils to keep things organized, but the
	// symbols expected by other translation units are in Lux::.
	inline AssetType AssetTypeFromString(std::string_view assetType)
	{
		return Utils::AssetTypeFromString(assetType);
	}

	inline std::string_view AssetTypeToString(AssetType assetType)
	{
		return Utils::AssetTypeToString(assetType);
	}

}

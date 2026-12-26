// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Asset.h"

#include <filesystem>

namespace Lux
{
	enum class AssetStatus
	{
		None = 0,
		Ready = 1,
		Invalid = 2,
		Loading = 3,
		Missing = 4
	};

	enum class TextureResidency : uint8_t
	{
		Resident,
		StreamedMips,
		VirtualPages
	};

	enum class TextureImportCompression : uint8_t
	{
		Auto,  // material textures are compressed in exported games, nothing is in the editor
		None,
		BC7,
		BC5    // two channels, for tangent-space normal maps
	};

	enum class TextureImportColorSpace : uint8_t
	{
		Auto,  // the material slot decides
		SRGB,
		Linear
	};

	struct TextureImportOptions
	{
		TextureImportCompression Compression = TextureImportCompression::Auto;
		TextureImportColorSpace ColorSpace = TextureImportColorSpace::Auto;
		bool PointFilter = false; // sprites and UI
		uint32_t MaxSize = 0;     // longest side in texels, 0 = the source's

		bool operator==(const TextureImportOptions&) const = default;
	};

	// Static meshes only.
	struct MeshImportOptions
	{
		float Scale = 1.0f;
		bool ZUp = false; // the source's up axis is +Z

		bool operator==(const MeshImportOptions&) const = default;
	};

	struct AssetMetadata
	{
		AssetHandle Handle = 0;
		AssetType Type = AssetType::None;
		std::filesystem::path FilePath;
		AssetStatus Status = AssetStatus::None;
		uint64_t FileLastWriteTime = 0;
		bool IsDataLoaded = false;
		bool GenerateLightmapUVs = false;
		TextureResidency Residency = TextureResidency::Resident;
		TextureImportOptions TextureImport;
		MeshImportOptions MeshImport;

		bool IsValid() const { return Handle != 0; }
		operator bool() const { return IsValid(); }
	};

	struct EditorAssetLoadResponse
	{
		AssetMetadata Metadata;
		Ref<Asset> Asset;
	};

	struct RuntimeAssetLoadRequest
	{
		AssetHandle SceneHandle = 0;
		AssetHandle Handle = 0;
	};

}

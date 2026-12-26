// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "AssetSerializer.h"

#include <unordered_map>

namespace Lux
{
	// How the materials of an export sample a texture, which picks its format when its compression is Auto.
	enum class TexturePackUsage : uint8_t
	{
		Color,
		Normal,
		Data,
		Keep // left as it is: cutout albedo (its mips keep their coverage), or used two different ways
	};

	// Serializes / deserializes Texture2D assets.
	// Editor path: delegates to TextureImporter (stb_image).
	// The serialize direction is a no-op for source-format textures
	// (the source file IS the serialized form).
	class TextureSerializer : public AssetSerializer
	{
	public:
		// Set before an asset pack is written. Textures no material samples (sprites, UI) are not listed.
		static void SetPackUsage(std::unordered_map<AssetHandle, TexturePackUsage> usage);

		virtual void Serialize(const AssetMetadata& metadata, const Ref<Asset>& asset) const override;
		virtual bool TryLoadData(const AssetMetadata& metadata, Ref<Asset>& asset) const override;
		// A resident texture is decoded here and realized on the main thread (Texture2D::CreateDecoded).
		virtual bool TryLoadDataOffThread(const AssetMetadata& metadata, Ref<Asset>& asset) const override;
		virtual bool SerializeToAssetPack(AssetHandle handle, FileStreamWriter& stream, AssetSerializationInfo& outInfo) const override;
		virtual Ref<Asset> DeserializeFromAssetPack(FileStreamReader& stream, const AssetPackFile::AssetInfo& assetInfo) const override;
	};
}

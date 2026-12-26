// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "FileStream.h"

#include "Lux/Renderer/Texture.h"

namespace Lux {

	class TextureRuntimeSerializer
	{
	public:
		// Mips: the low nibble is the number of mips stored (of the streaming mode when k_Streamed is set).
		static constexpr uint8_t k_MipCountMask = 0x0f;
		static constexpr uint8_t k_PointFilter = 0x10;
		static constexpr uint8_t k_ForceLinear = 0x20;
		static constexpr uint8_t k_Streamed = 0x80;

		struct Texture2DMetadata
		{
			uint32_t Width, Height;
			uint16_t Format;
			uint8_t Mips;
		};
	public:
		static uint64_t SerializeToFile(Ref<TextureCube> textureCube, FileStreamWriter& stream);
		static Ref<TextureCube> DeserializeTextureCube(FileStreamReader& stream);

		static uint64_t SerializeTexture2DToFile(const std::filesystem::path& filepath, FileStreamWriter& stream);
		static uint64_t SerializeTexture2DToFile(Ref<Texture2D> texture, FileStreamWriter& stream);
		// A texture from Texture2D::CreateDecoded, with every mip it holds.
		static uint64_t SerializeDecodedTexture2DToFile(const Ref<Texture2D>& texture, FileStreamWriter& stream);
		static uint64_t SerializeTexture2DToFile(Buffer imageBuffer, const Texture2DMetadata& metadata, FileStreamWriter& stream);
		static Ref<Texture2D> DeserializeTexture2D(FileStreamReader& stream);
	};

}

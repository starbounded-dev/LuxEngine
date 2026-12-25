// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "TextureRuntimeSerializer.h"
#include "Lux/Renderer/TextureStreamSource.h"

#include "Lux/Asset/TextureImporter.h"

namespace Lux {

	uint64_t TextureRuntimeSerializer::SerializeToFile(Ref<TextureCube> textureCube, FileStreamWriter& stream)
	{
		struct TextureCubeMetadata
		{
			uint32_t Width, Height;
			uint16_t Format;
			uint8_t Mips;
		};

		uint64_t startPosition = stream.GetStreamPosition();

		// CopyToHostBuffer waits for the GPU copy itself; no settle delay is needed.
		Buffer buffer;
		textureCube->CopyToHostBuffer(buffer);

		TextureCubeMetadata metadata;
		metadata.Width = textureCube->GetWidth();
		metadata.Height = textureCube->GetHeight();
		metadata.Format = (uint16_t)textureCube->GetFormat();
		// The image's real mip count, which is what the buffer holds. GetMipLevelCount() is the
		// full chain even for a cube created without mips.
		metadata.Mips = (uint8_t)textureCube->GetImage()->GetSpecification().Mips;

		stream.WriteRaw(metadata);
		stream.WriteBuffer(buffer);

		buffer.Release();

		return stream.GetStreamPosition() - startPosition;
	}

	Ref<TextureCube> TextureRuntimeSerializer::DeserializeTextureCube(FileStreamReader& stream)
	{
		struct TextureCubeMetadata
		{
			uint32_t Width, Height;
			uint16_t Format;
			uint8_t Mips;
		};

		uint64_t startPosition = stream.GetStreamPosition();
		TextureCubeMetadata metadata;
		stream.ReadRaw<TextureCubeMetadata>(metadata);

		Buffer buffer;
		stream.ReadBuffer(buffer);

		TextureSpecification spec;
		spec.Width = metadata.Width;
		spec.Height = metadata.Height;
		spec.Format = (ImageFormat)metadata.Format;
		// A single stored mip means the source had no chain; match it instead of leaving the
		// rest of a full chain undefined.
		spec.GenerateMips = metadata.Mips > 1;

		Ref<TextureCube> textureCube = TextureCube::Create(spec);
		textureCube->CopyFromBuffer(buffer, metadata.Mips);
		buffer.Release();
		return textureCube;
	}

	uint64_t TextureRuntimeSerializer::SerializeTexture2DToFile(const std::filesystem::path& filepath, FileStreamWriter& stream)
	{
		// NOTE(Yan): serializing/deserializing mips is not support atm
		Texture2DMetadata metadata;
		metadata.Mips = 1;
		Buffer imageBuffer = TextureImporter::ToBufferFromFile(filepath, (ImageFormat&)metadata.Format, metadata.Width, metadata.Height);

		uint64_t writtenSize = SerializeTexture2DToFile(imageBuffer, metadata, stream);
		imageBuffer.Release();
		return writtenSize;
	}

	uint64_t TextureRuntimeSerializer::SerializeTexture2DToFile(Ref<Texture2D> texture, FileStreamWriter& stream)
	{
		// NOTE(Yan): serializing/deserializing mips is not support atm
		Texture2DMetadata metadata;
		if (const auto& source = texture->GetStreamSource())
		{
			const auto& full = source->GetLevel(0, false);
			metadata.Width = full.Width;
			metadata.Height = full.Height;
			metadata.Format = static_cast<uint16_t>(ImageFormat::RGBA);
			metadata.Mips = 0x80u | static_cast<uint8_t>(source->GetMode());
			return SerializeTexture2DToFile(full.View(), metadata, stream);
		}
		metadata.Width = texture->GetWidth();
		metadata.Height = texture->GetHeight();
		metadata.Format = (uint16_t)texture->GetFormat();
		metadata.Mips = 1;
		Buffer imageBuffer;
		texture->CopyToHostBuffer(imageBuffer);

		uint64_t writtenSize = SerializeTexture2DToFile(imageBuffer, metadata, stream);
		imageBuffer.Release();
		return writtenSize;
	}

	uint64_t TextureRuntimeSerializer::SerializeDecodedTexture2DToFile(const Ref<Texture2D>& texture, FileStreamWriter& stream)
	{
		const TextureSpecification& spec = texture->GetSpecification();
		Buffer data = texture->GetDecodedData();
		if (!data)
			return 0;

		Texture2DMetadata metadata;
		metadata.Width = spec.Width;
		metadata.Height = spec.Height;
		metadata.Format = static_cast<uint16_t>(spec.Format);
		metadata.Mips = static_cast<uint8_t>(spec.StoredMips & k_MipCountMask);
		if (spec.SamplerFilter == TextureFilter::Nearest)
			metadata.Mips |= k_PointFilter;
		if (spec.ForceLinear)
			metadata.Mips |= k_ForceLinear;
		return SerializeTexture2DToFile(data, metadata, stream);
	}

	uint64_t TextureRuntimeSerializer::SerializeTexture2DToFile(Buffer imageBuffer, const Texture2DMetadata& metadata, FileStreamWriter& stream)
	{
		uint64_t startPosition = stream.GetStreamPosition();

		stream.WriteRaw(metadata);
		stream.WriteBuffer(imageBuffer);


		return stream.GetStreamPosition() - startPosition;
	}

	Ref<Texture2D> TextureRuntimeSerializer::DeserializeTexture2D(FileStreamReader& stream)
	{
		Texture2DMetadata metadata;
		Buffer buffer;
		if (!stream.ReadData(reinterpret_cast<char*>(&metadata), sizeof(metadata)) || !stream.ReadBuffer(buffer))
		{
			LUX_CORE_ERROR_TAG("Asset Pack", "Packed texture is truncated");
			return nullptr;
		}

		// The pixels go straight to the GPU upload, which trusts the size: they must be exactly one
		// mip of a colour format at these dimensions.
		const ImageFormat format = (ImageFormat)metadata.Format;
		constexpr uint32_t k_MaxDimension = 16384;
		const bool validFormat = format >= ImageFormat::RED8UN && format <= ImageFormat::BC7_SRGB;
		const bool streamedSource = (metadata.Mips & k_Streamed) != 0;
		const uint32_t storedMips = streamedSource ? 1u : metadata.Mips & k_MipCountMask;
		if (!validFormat || metadata.Width == 0 || metadata.Height == 0 || metadata.Width > k_MaxDimension || metadata.Height > k_MaxDimension
			|| storedMips == 0 || storedMips > Utils::CalculateMipCount(metadata.Width, metadata.Height)
			|| buffer.Size != Utils::GetImageMemorySize(format, metadata.Width, metadata.Height, storedMips, 1))
		{
			LUX_CORE_ERROR_TAG("Asset Pack", "Packed texture is damaged ({}x{}, format {}, {} bytes)", metadata.Width, metadata.Height, metadata.Format, buffer.Size);
			buffer.Release();
			return nullptr;
		}

		TextureSpecification spec;
		spec.Width = metadata.Width;
		spec.Height = metadata.Height;
		spec.Format = (ImageFormat)metadata.Format;
		spec.GenerateMips = storedMips == 1;
		spec.StoredMips = storedMips;
		spec.SamplerFilter = metadata.Mips & k_PointFilter ? TextureFilter::Nearest : TextureFilter::Linear;
		spec.ForceLinear = (metadata.Mips & k_ForceLinear) != 0;

		const uint8_t mode = metadata.Mips & k_MipCountMask;
		const bool streamed = streamedSource && (mode == static_cast<uint8_t>(TextureResidency::StreamedMips) ||
			mode == static_cast<uint8_t>(TextureResidency::VirtualPages));
		Ref<Texture2D> texture = streamed ? Texture2D::CreateStreamed(static_cast<TextureResidency>(mode), spec, buffer) : Texture2D::Create(spec, buffer);
		buffer.Release();
		return texture;
	}

}

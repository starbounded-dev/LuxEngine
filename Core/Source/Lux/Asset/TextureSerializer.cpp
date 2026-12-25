// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "TextureSerializer.h"

#include "Lux/Asset/AssetManager.h"
#include "Lux/Asset/TextureImporter.h"
#include "Lux/Renderer/Renderer.h"
#include "Lux/Renderer/SceneEnvironment.h"
#include "Lux/Serialization/TextureRuntimeSerializer.h"
#include "Lux/Project/Project.h"
#include "Lux/Utilities/FileSystem.h"

#include <filesystem>

namespace Lux
{
	namespace
	{
		bool PathStartsWith(const std::filesystem::path& path, const std::filesystem::path& directory)
		{
			const std::filesystem::path normalizedPath = path.lexically_normal();
			const std::filesystem::path normalizedDirectory = directory.lexically_normal();

			auto pathIt = normalizedPath.begin();
			for (auto directoryIt = normalizedDirectory.begin(); directoryIt != normalizedDirectory.end(); ++directoryIt, ++pathIt)
			{
				if (pathIt == normalizedPath.end() || *pathIt != *directoryIt)
					return false;
			}

			return true;
		}

		bool IsMeshSourceTexture(const std::filesystem::path& assetPath)
		{
			Ref<Project> project = Project::GetActive();
			if (!project)
				return false;

			const std::filesystem::path meshSourcePath = project->GetConfig().MeshSourcePath;
			if (meshSourcePath.empty())
				return false;

			return PathStartsWith(assetPath, meshSourcePath);
		}

		std::unordered_map<AssetHandle, TexturePackUsage> s_PackUsage;

		// The specification a resident texture file is decoded with: the one place its import settings are applied.
		TextureSpecification MakeTextureSpecification(const AssetMetadata& metadata, const TexturePackUsage* usage = nullptr)
		{
			TextureSpecification spec;
			if (IsMeshSourceTexture(metadata.FilePath))
			{
				spec.FlipVertically = false;
				spec.MaxAnisotropy = 16.0f;
			}

			const TextureImportOptions& options = metadata.TextureImport;
			spec.SamplerFilter = options.PointFilter ? TextureFilter::Nearest : TextureFilter::Linear;
			spec.MaxSize = options.MaxSize;
			spec.ForceLinear = options.ColorSpace == TextureImportColorSpace::Linear;
			if (options.ColorSpace == TextureImportColorSpace::SRGB)
				spec.Format = ImageFormat::SRGBA;
			spec.SourceIsColor = options.ColorSpace != TextureImportColorSpace::Linear
				&& (options.ColorSpace == TextureImportColorSpace::SRGB || !usage || *usage == TexturePackUsage::Color);

			switch (options.Compression)
			{
				case TextureImportCompression::BC7: spec.Compression = TextureCompressionFormat::BC7; break;
				case TextureImportCompression::BC5: spec.Compression = TextureCompressionFormat::BC5; break;
				case TextureImportCompression::Auto:
					if (usage && *usage != TexturePackUsage::Keep)
						spec.Compression = *usage == TexturePackUsage::Normal ? TextureCompressionFormat::BC5 : TextureCompressionFormat::BC7;
					break;
				case TextureImportCompression::None: break;
			}
			return spec;
		}
	}

	void TextureSerializer::SetPackUsage(std::unordered_map<AssetHandle, TexturePackUsage> usage)
	{
		s_PackUsage = std::move(usage);
	}
	void TextureSerializer::Serialize(const AssetMetadata& metadata, const Ref<Asset>& asset) const
	{
		// Source-format textures (.png/.jpg/…) are their own serialized form – nothing to write back.
	}

	bool TextureSerializer::TryLoadData(const AssetMetadata& metadata, Ref<Asset>& asset) const
	{
		const std::filesystem::path filepath = Project::GetEditorAssetManager()
			? Project::GetEditorAssetManager()->GetFileSystemPath(metadata)
			: (Project::GetActiveAssetDirectory() / metadata.FilePath);

		if (metadata.Type == AssetType::EnvMap)
		{
			if (!std::filesystem::exists(filepath))
				return false;

			auto [radianceMap, irradianceMap] = Renderer::CreateEnvironmentMap(filepath.string());
			if (!radianceMap || !irradianceMap)
				return false;

			asset = Ref<Environment>::Create(radianceMap, irradianceMap);
			if (asset)
				asset->Handle = metadata.Handle;
			return asset != nullptr;
		}

		TextureSpecification spec = MakeTextureSpecification(metadata);
		Ref<Texture2D> texture;
		if (metadata.Residency == TextureResidency::Resident)
			texture = Texture2D::Create(spec, filepath);
		else
		{
			spec.DebugName = filepath.filename().string();
			Buffer source = TextureImporter::ToBufferFromFile(filepath, spec.Format, spec.Width, spec.Height, spec.FlipVertically);
			if (!source)
				return false;
			texture = Texture2D::CreateStreamed(metadata.Residency, spec, source);
			source.Release();
		}
		if (!texture || !texture->Loaded())
			return false;

		texture->Handle = metadata.Handle;
		asset = texture;
		return true;
	}

	bool TextureSerializer::TryLoadDataOffThread(const AssetMetadata& metadata, Ref<Asset>& asset) const
	{
		// Environment maps and streamed textures keep their path: they build GPU objects of their own.
		if (metadata.Type == AssetType::EnvMap || metadata.Residency != TextureResidency::Resident)
			return TryLoadData(metadata, asset);

		const std::filesystem::path filepath = Project::GetEditorAssetManager()
			? Project::GetEditorAssetManager()->GetFileSystemPath(metadata)
			: (Project::GetActiveAssetDirectory() / metadata.FilePath);

		Ref<Texture2D> texture = Texture2D::CreateDecoded(MakeTextureSpecification(metadata), filepath);
		if (!texture)
			return false;

		texture->Handle = metadata.Handle;
		asset = texture;
		return true;
	}

	bool TextureSerializer::SerializeToAssetPack(AssetHandle handle, FileStreamWriter& stream, AssetSerializationInfo& outInfo) const
	{
		outInfo.Offset = stream.GetStreamPosition();

		if (AssetManager::GetAssetType(handle) == AssetType::EnvMap)
		{
			auto assetManager = Project::GetEditorAssetManager();
			if (!assetManager)
				return false;

			const AssetMetadata metadata = assetManager->GetMetadata(handle);
			Buffer sourceBuffer = FileSystem::ReadBytes(assetManager->GetFileSystemPath(metadata));
			if (!sourceBuffer)
				return false;

			stream.WriteBuffer(sourceBuffer);
			sourceBuffer.Release();
			outInfo.Size = stream.GetStreamPosition() - outInfo.Offset;
			return true;
		}

		// A resident texture file is decoded again from its source, on the CPU: the compressed mip chain is built
		// for the export, and nothing is read back from the GPU.
		if (auto assetManager = Project::GetEditorAssetManager(); assetManager && !assetManager->IsMemoryAsset(handle))
		{
			const AssetMetadata metadata = assetManager->GetMetadata(handle);
			if (metadata.IsValid() && metadata.Residency == TextureResidency::Resident
				&& std::filesystem::exists(assetManager->GetFileSystemPath(metadata)))
			{
				const auto usage = s_PackUsage.find(handle);
				Ref<Texture2D> decoded = Texture2D::CreateDecoded(
					MakeTextureSpecification(metadata, usage != s_PackUsage.end() ? &usage->second : nullptr), assetManager->GetFileSystemPath(metadata));
				if (!decoded)
					return false;

				outInfo.Size = TextureRuntimeSerializer::SerializeDecodedTexture2DToFile(decoded, stream);
				return outInfo.Size > 0;
			}
		}

		Ref<Texture2D> texture = AssetManager::GetAsset<Texture2D>(handle);
		if (!texture)
			return false;

		outInfo.Size = TextureRuntimeSerializer::SerializeTexture2DToFile(texture, stream);
		return true;
	}

	Ref<Asset> TextureSerializer::DeserializeFromAssetPack(FileStreamReader& stream, const AssetPackFile::AssetInfo& assetInfo) const
	{
		stream.SetStreamPosition(assetInfo.PackedOffset);

		const AssetType assetType = (AssetType)assetInfo.Type;
		if (assetType == AssetType::EnvMap)
		{
			Buffer sourceBuffer;
			stream.ReadBuffer(sourceBuffer);
			if (!sourceBuffer)
				return nullptr;

			TextureSpecification equirectSpec;
			equirectSpec.DebugName = "PackedEnvEquirect";
			equirectSpec.FlipVertically = false;
			equirectSpec.Width = (uint32_t)sourceBuffer.Size;
			equirectSpec.Height = 0;

			Ref<Texture2D> equirectTexture = Texture2D::Create(equirectSpec, sourceBuffer);
			sourceBuffer.Release();

			if (!equirectTexture || !equirectTexture->Loaded())
				return nullptr;

			auto [radiance, irradiance] = Renderer::CreateEnvironmentMap(equirectTexture);
			if (!radiance || !irradiance)
				return nullptr;

			return Ref<Environment>::Create(radiance, irradiance);
		}

		return TextureRuntimeSerializer::DeserializeTexture2D(stream);
	}
}

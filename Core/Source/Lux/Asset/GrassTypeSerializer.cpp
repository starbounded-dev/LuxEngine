// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "GrassTypeSerializer.h"

#include "AssetManager.h"
#include "AssetReference.h"
#include "Lux/Project/Project.h"
#include "Lux/Serialization/Yaml.h"
#include "Lux/Utilities/FileSystem.h"

#include <cmath>
#include <fstream>

namespace Lux
{
	namespace
	{
		constexpr uint64_t c_MaxBytes = 64 * 1024;

		// Every value of the file: its name, where it lives, and its range.
		struct Field
		{
			const char* Name;
			glm::vec4 GrassTypeData::* Vector;
			int First, Count;
			float Min, Max;
		};

		constexpr Field c_Fields[] = {
			{ "Height", &GrassTypeData::Size, 0, 1, 0.02f, 3.0f },
			{ "HeightRandomness", &GrassTypeData::Size, 1, 1, 0.0f, 0.9f },
			{ "Width", &GrassTypeData::Size, 2, 1, 0.002f, 0.2f },
			{ "SideCurve", &GrassTypeData::Size, 3, 1, -1.0f, 1.0f },
			{ "Tilt", &GrassTypeData::Lean, 0, 2, 0.0f, 1.55f },
			{ "Bend", &GrassTypeData::Lean, 2, 2, -1.0f, 1.0f },
			{ "ClumpSize", &GrassTypeData::Clump, 0, 1, 0.1f, 4.0f },
			{ "ClumpPull", &GrassTypeData::Clump, 1, 1, 0.0f, 1.0f },
			{ "ClumpFacing", &GrassTypeData::Clump, 2, 1, 0.0f, 2.0f },
			{ "ClumpOutward", &GrassTypeData::Clump, 3, 1, -2.0f, 2.0f },
			{ "ClumpHeightRandomness", &GrassTypeData::Shape, 0, 1, 0.0f, 0.9f },
			{ "FacingRandomness", &GrassTypeData::Shape, 1, 1, 0.0f, 2.0f },
			{ "VertexBias", &GrassTypeData::Shape, 2, 1, 0.3f, 3.0f },
			{ "MeshDensity", &GrassTypeData::Shape, 3, 1, 0.0f, 8.0f },
			{ "RootColor", &GrassTypeData::RootColor, 0, 3, 0.0f, 1.0f },
			{ "Roughness", &GrassTypeData::RootColor, 3, 1, 0.1f, 1.0f },
			{ "TipColor", &GrassTypeData::TipColor, 0, 3, 0.0f, 1.0f },
			{ "Translucency", &GrassTypeData::TipColor, 3, 1, 0.0f, 1.0f },
			{ "ClumpColor", &GrassTypeData::ClumpColor, 0, 3, 0.0f, 1.0f },
			{ "VeinStrength", &GrassTypeData::ClumpColor, 3, 1, 0.0f, 1.0f },
			{ "Specular", &GrassTypeData::Surface, 0, 1, 0.0f, 1.0f },
			{ "RootOcclusion", &GrassTypeData::Surface, 1, 1, 0.0f, 1.0f },
		};
	}

	std::string GrassTypeSerializer::ToText(const GrassTypeData& data, AssetHandle mesh, AssetHandle detail)
	{
		Yaml::Writer out;
		out << Yaml::BeginMap << Yaml::Key << "GrassType" << Yaml::Value << Yaml::BeginMap;
		for (const Field& field : c_Fields)
		{
			const glm::vec4& value = data.*field.Vector;
			out << Yaml::Key << field.Name << Yaml::Value;
			if (field.Count == 1)
			{
				out << value[field.First];
				continue;
			}
			out << Yaml::Flow << Yaml::BeginSeq;
			for (int i = 0; i < field.Count; i++)
				out << value[field.First + i];
			out << Yaml::EndSeq;
		}
		if (detail)
		{
			out << Yaml::Key << "BladeDetail" << Yaml::Value;
			AssetReference::WriteValue(out, detail);
		}
		if (mesh)
		{
			out << Yaml::Key << "Mesh" << Yaml::Value;
			AssetReference::WriteValue(out, mesh);
		}
		out << Yaml::EndMap << Yaml::EndMap;
		return std::string(out.c_str()) + "\n";
	}

	bool GrassTypeSerializer::FromText(const std::string& text, GrassTypeData& data, AssetHandle* mesh, AssetHandle* detail)
	{
		try
		{
			const Yaml::Node root = Yaml::Load(text);
			const Yaml::Node grass = root.IsMap() ? root["GrassType"] : Yaml::Node{};
			if (!grass.IsMap())
				return false;
			data = {};
			if (detail)
				*detail = AssetReference::ReadValue(grass["BladeDetail"]);
			if (mesh)
				*mesh = AssetReference::ReadValue(grass["Mesh"]);
			for (const Field& field : c_Fields)
			{
				const Yaml::Node node = grass[field.Name];
				if (!node || (field.Count == 1 ? !node.IsScalar() : !node.IsSequence() || node.size() != (size_t)field.Count))
					continue;
				for (int i = 0; i < field.Count; i++)
				{
					const float value = (field.Count == 1 ? node : node[i]).as<float>(NAN);
					if (std::isfinite(value))
						(data.*field.Vector)[field.First + i] = glm::clamp(value, field.Min, field.Max);
				}
			}
			return true;
		}
		catch (const Yaml::Exception&)
		{
			return false;
		}
	}

	AssetHandle GrassTypeSerializer::CreateFile(const std::filesystem::path& directory)
	{
		std::error_code error;
		std::filesystem::create_directories(directory, error);
		const std::filesystem::path path = FileSystem::GetUniqueFileName(directory / "New Grass.lgrass");
		std::ofstream file(path, std::ios::binary);
		file << ToText({});
		file.close();
		if (!file)
		{
			LUX_CORE_ERROR_TAG("Grass", "Failed to create '{}'", path.string());
			return 0;
		}
		return Project::GetEditorAssetManager()->ImportAsset(path);
	}

	void GrassTypeSerializer::Serialize(const AssetMetadata& metadata, const Ref<Asset>& asset) const
	{
		TrySerialize(metadata, asset);
	}

	bool GrassTypeSerializer::TrySerialize(const AssetMetadata& metadata, const Ref<Asset>& asset) const
	{
		const Ref<GrassType> grass = asset.As<GrassType>();
		if (!grass)
			return false;
		AssetReference::PathModeScope pathMode; // the file stores the mesh's path; the pack copy stays numeric
		std::ofstream file(Project::GetActiveAssetDirectory() / metadata.FilePath, std::ios::binary);
		file << ToText(grass->Data, grass->Mesh, grass->BladeDetail);
		file.flush();
		if (!file)
			LUX_CORE_ERROR_TAG("Grass", "Failed to save grass type '{}'", metadata.FilePath.string());
		return static_cast<bool>(file);
	}

	bool GrassTypeSerializer::TryLoadData(const AssetMetadata& metadata, Ref<Asset>& asset) const
	{
		std::ifstream file(Project::GetActiveAssetDirectory() / metadata.FilePath, std::ios::binary | std::ios::ate);
		if (!file || file.tellg() < 0 || static_cast<uint64_t>(file.tellg()) > c_MaxBytes)
		{
			LUX_CORE_ERROR_TAG("Grass", "Cannot read grass type '{}' (missing or over 64 KiB)", metadata.FilePath.string());
			return false;
		}
		std::string text(static_cast<size_t>(file.tellg()), '\0');
		file.seekg(0);
		Ref<GrassType> grass = Ref<GrassType>::Create();
		if (!file.read(text.data(), text.size()) || !FromText(text, grass->Data, &grass->Mesh, &grass->BladeDetail))
		{
			LUX_CORE_ERROR_TAG("Grass", "'{}' is not a grass type", metadata.FilePath.string());
			return false;
		}
		grass->Handle = metadata.Handle;
		asset = grass;
		return true;
	}

	bool GrassTypeSerializer::SerializeToAssetPack(AssetHandle handle, FileStreamWriter& stream, AssetSerializationInfo& outInfo) const
	{
		const Ref<GrassType> grass = AssetManager::GetAsset<GrassType>(handle);
		if (!grass)
			return false;
		const std::string text = ToText(grass->Data, grass->Mesh, grass->BladeDetail);
		outInfo.Offset = stream.GetStreamPosition();
		stream.WriteRaw<uint64_t>(text.size());
		stream.WriteData(text.data(), text.size());
		outInfo.Size = stream.GetStreamPosition() - outInfo.Offset;
		return stream.IsStreamGood();
	}

	Ref<Asset> GrassTypeSerializer::DeserializeFromAssetPack(FileStreamReader& stream, const AssetPackFile::AssetInfo& info) const
	{
		stream.SetStreamPosition(info.PackedOffset);
		uint64_t size = 0;
		if (info.PackedSize < sizeof(size) || !stream.ReadData(reinterpret_cast<char*>(&size), sizeof(size))
			|| size > c_MaxBytes || size != info.PackedSize - sizeof(size))
		{
			LUX_CORE_ERROR_TAG("Grass", "Invalid packed grass type size");
			return nullptr;
		}
		std::string text(static_cast<size_t>(size), '\0');
		Ref<GrassType> grass = Ref<GrassType>::Create();
		if (!stream.ReadData(text.data(), text.size()) || !FromText(text, grass->Data, &grass->Mesh, &grass->BladeDetail))
			return nullptr;
		return grass;
	}
}

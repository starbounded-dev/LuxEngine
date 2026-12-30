// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "Lightmap.h"

#include "Lux/Project/Project.h"

#include <array>
#include <fstream>

namespace Lux {

	namespace {

		constexpr char k_Magic[4] = { 'L', 'X', 'L', 'M' };
		constexpr uint32_t k_Version = 2; // 1: the fourth channel was 1.0, not a light direction
		constexpr size_t k_EntryBatchSize = 256;

		struct FileHeader
		{
			char Magic[4];
			uint32_t Version;
			uint32_t Width;
			uint32_t Height;
			uint32_t EntryCount;
		};

		struct FileEntry
		{
			uint64_t EntityID;
			uint32_t Submesh;
			float Rect[4];
		};

	}

	uint16_t LightmapData::EncodeDirection(const glm::vec3& direction)
	{
		const float length = glm::length(direction);
		const uint32_t strength = static_cast<uint32_t>(std::min(length, 1.0f) * 15.0f + 0.5f);
		if (strength == 0)
			return 0;
		const glm::vec3 n = direction / (std::abs(direction.x) + std::abs(direction.y) + std::abs(direction.z));
		glm::vec2 e(n.x, n.y);
		if (n.z < 0.0f)
			e = glm::vec2((1.0f - std::abs(n.y)) * (n.x >= 0.0f ? 1.0f : -1.0f), (1.0f - std::abs(n.x)) * (n.y >= 0.0f ? 1.0f : -1.0f));
		const glm::uvec2 q(glm::clamp(e * 0.5f + 0.5f, 0.0f, 1.0f) * 63.0f + 0.5f);
		return static_cast<uint16_t>((strength << 12) | (q.x << 6) | q.y);
	}

	std::vector<uint32_t> LightmapData::PackedForGPU() const
	{
		std::vector<uint32_t> packed(static_cast<size_t>(Width) * Height * 2, 0u);
		for (size_t texel = 0; texel < static_cast<size_t>(Width) * Height; texel++)
		{
			packed[texel * 2 + 0] = static_cast<uint32_t>(Texels[texel * 4 + 0]) | (static_cast<uint32_t>(Texels[texel * 4 + 1]) << 16);
			packed[texel * 2 + 1] = static_cast<uint32_t>(Texels[texel * 4 + 2]) | (static_cast<uint32_t>(Texels[texel * 4 + 3]) << 16);
		}
		return packed;
	}

	bool LightmapData::Save(const std::filesystem::path& path) const
	{
		std::error_code error;
		std::filesystem::create_directories(path.parent_path(), error);
		std::ofstream file(path, std::ios::binary | std::ios::trunc);
		if (!file)
			return false;

		FileHeader header = {};
		std::copy(std::begin(k_Magic), std::end(k_Magic), header.Magic);
		header.Version = k_Version;
		header.Width = Width;
		header.Height = Height;
		header.EntryCount = static_cast<uint32_t>(Entries.size());
		file.write(reinterpret_cast<const char*>(&header), sizeof(header));
		std::array<FileEntry, k_EntryBatchSize> records;
		std::memset(records.data(), 0, sizeof(records));
		for (size_t offset = 0; offset < Entries.size(); offset += records.size())
		{
			const size_t count = std::min(records.size(), Entries.size() - offset);
			for (size_t i = 0; i < count; i++)
			{
				const Entry& entry = Entries[offset + i];
				FileEntry& record = records[i];
				record.EntityID = entry.EntityID;
				record.Submesh = entry.Submesh;
				record.Rect[0] = entry.Rect.x;
				record.Rect[1] = entry.Rect.y;
				record.Rect[2] = entry.Rect.z;
				record.Rect[3] = entry.Rect.w;
			}
			if (!file.write(reinterpret_cast<const char*>(records.data()), static_cast<std::streamsize>(count * sizeof(FileEntry))))
				return false;
		}
		file.write(reinterpret_cast<const char*>(Texels.data()), static_cast<std::streamsize>(Texels.size() * sizeof(uint16_t)));
		return static_cast<bool>(file);
	}

	Ref<LightmapData> LightmapData::Load(const std::filesystem::path& path)
	{
		std::ifstream file(path, std::ios::binary);
		if (!file)
			return nullptr;

		FileHeader header = {};
		file.read(reinterpret_cast<char*>(&header), sizeof(header));
		if (!file || std::memcmp(header.Magic, k_Magic, 4) != 0 || (header.Version != 1 && header.Version != k_Version) || header.Width == 0 || header.Height == 0
			|| header.Width > 8192 || header.Height > 8192 || header.EntryCount > 1000000)
			return nullptr;

		Ref<LightmapData> result = Ref<LightmapData>::Create();
		result->Width = header.Width;
		result->Height = header.Height;
		result->Entries.reserve(header.EntryCount);
		std::array<FileEntry, k_EntryBatchSize> records;
		for (size_t offset = 0; offset < header.EntryCount; offset += records.size())
		{
			const size_t count = std::min(records.size(), header.EntryCount - offset);
			if (!file.read(reinterpret_cast<char*>(records.data()), static_cast<std::streamsize>(count * sizeof(FileEntry))))
				return nullptr;
			for (size_t i = 0; i < count; i++)
			{
				const FileEntry& record = records[i];
				result->Entries.push_back({ record.EntityID, record.Submesh, glm::vec4(record.Rect[0], record.Rect[1], record.Rect[2], record.Rect[3]) });
			}
		}
		result->Texels.resize(static_cast<size_t>(header.Width) * header.Height * 4);
		file.read(reinterpret_cast<char*>(result->Texels.data()), static_cast<std::streamsize>(result->Texels.size() * sizeof(uint16_t)));
		if (!file)
			return nullptr;
		if (header.Version == 1)
		{
			for (size_t i = 3; i < result->Texels.size(); i += 4)
				result->Texels[i] = 0; // no direction
		}
		return result;
	}

	std::filesystem::path LightmapData::SavePathForScene(const std::string& sceneName)
	{
		Ref<Project> project = Project::GetActive();
		if (!project || sceneName.empty())
			return {};
		return project->GetAssetDirectory() / "Lightmaps" / (sceneName + ".lxlm");
	}

	std::filesystem::path LightmapData::PathForScene(const std::string& sceneName)
	{
		Ref<Project> project = Project::GetActive();
		if (!project || sceneName.empty())
			return {};
		std::error_code error;
		for (const std::filesystem::path& root : { project->GetAssetDirectory(), project->GetProjectDirectory() })
		{
			const std::filesystem::path candidate = root / "Lightmaps" / (sceneName + ".lxlm");
			if (std::filesystem::exists(candidate, error))
				return candidate;
		}
		return {};
	}

}

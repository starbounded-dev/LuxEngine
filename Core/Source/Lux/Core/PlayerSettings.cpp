// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "PlayerSettings.h"

#include "Lux/Serialization/Yaml.h"
#include "Lux/Utilities/FileSystem.h"

#include <array>

namespace Lux::PlayerSettings {

	namespace
	{
		constexpr std::array<const char*, Count> s_Keys = {
			"Fullscreen", "Width", "Height", "VSync", "FrameRateLimit",
			"ShadowQuality", "AmbientOcclusionQuality", "ReflectionQuality", "AntiAliasingQuality",
			"TextureQuality", "ResolutionScaleQuality", "PostProcessingQuality", "AtmosphereQuality"
		};

		std::array<std::optional<uint32_t>, Count> s_Values;
		std::filesystem::path s_File;
		uint32_t s_Revision = 0;

		bool IsValid(int32_t option, uint32_t value)
		{
			switch (option)
			{
				case Fullscreen:
				case VSync:          return value <= 1;
				case Width:          return value >= 320 && value <= 16384;
				case Height:         return value >= 240 && value <= 16384;
				case FrameRateLimit: return value == 0 || (value >= 10 && value <= 1000);
				default:             return option >= FirstQuality && option < Count && value <= 4;
			}
		}
	}

	std::filesystem::path FilePath(const std::string& gameName)
	{
		std::string name = gameName;
		for (char& c : name)
		{
			if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-'))
				c = '_';
		}
		if (name.empty())
			name = "Game";
		return FileSystem::GetPersistentStoragePath() / "PlayerSettings" / (name + ".yaml");
	}

	void Open(const std::filesystem::path& file)
	{
		Close();
		s_File = file;
		if (!FileSystem::Exists(file))
			return;

		try
		{
			const Yaml::Node data = Yaml::LoadFile(file.string());
			for (int32_t option = 0; option < Count; option++)
			{
				const Yaml::Node node = data[s_Keys[option]];
				if (!node)
					continue;
				const uint32_t value = node.as<uint32_t>(UINT32_MAX);
				if (IsValid(option, value))
					s_Values[option] = value;
				else
					LUX_CORE_WARN_TAG("Core", "Ignoring the invalid player setting '{}' in '{}'", s_Keys[option], file.string());
			}
		}
		catch (const std::exception& e)
		{
			LUX_CORE_WARN_TAG("Core", "Cannot read the player settings '{}': {}", file.string(), e.what());
			s_Values = {};
		}
	}

	void Close()
	{
		s_Values = {};
		s_File.clear();
		s_Revision++;
	}

	std::optional<uint32_t> Get(int32_t option)
	{
		return option >= 0 && option < Count ? s_Values[option] : std::nullopt;
	}

	bool Set(int32_t option, uint32_t value)
	{
		if (option < 0 || option >= Count || !IsValid(option, value))
			return false;
		if (s_Values[option] != value)
		{
			s_Values[option] = value;
			s_Revision++;
		}
		return true;
	}

	bool Save()
	{
		if (s_File.empty())
			return true;

		Yaml::Writer out;
		out << Yaml::BeginMap;
		for (int32_t option = 0; option < Count; option++)
		{
			if (s_Values[option])
				out << Yaml::Key << s_Keys[option] << Yaml::Value << *s_Values[option];
		}
		out << Yaml::EndMap;

		std::error_code error;
		std::filesystem::create_directories(s_File.parent_path(), error);
		if (error || !FileSystem::WriteFileAtomically(s_File, out.c_str()))
		{
			LUX_CORE_ERROR_TAG("Core", "Cannot save the player settings '{}'", s_File.string());
			return false;
		}
		return true;
	}

	uint32_t Revision() { return s_Revision; }

}

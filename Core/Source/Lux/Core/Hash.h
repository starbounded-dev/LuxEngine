// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace Lux {

	class Hash
	{
	public:
		static constexpr uint32_t GenerateFNVHash(std::string_view str)
		{
			constexpr uint32_t FNV_PRIME = 16777619u;
			constexpr uint32_t OFFSET_BASIS = 2166136261u;

			const size_t length = str.length();
			const char* data = str.data();

			uint32_t hash = OFFSET_BASIS;
			for (size_t i = 0; i < length; ++i)
			{
				hash ^= *data++;
				hash *= FNV_PRIME;
			}
			hash ^= '\0';
			hash *= FNV_PRIME;

			return hash;
		}

		static uint32_t CRC32(const char* str);
		static uint32_t CRC32(const std::string& string);
	};

	// Word-at-a-time FNV-style hashing. Each Add mixes its length, so call boundaries matter.
	class WordHasher64
	{
	public:
		void Add(const void* data, size_t size)
		{
			const auto* bytes = static_cast<const uint8_t*>(data);
			size_t offset = 0;
			for (; size - offset >= sizeof(uint64_t); offset += sizeof(uint64_t))
			{
				uint64_t word;
				std::memcpy(&word, bytes + offset, sizeof(word));
				Mix(word);
			}
			uint64_t tail = 0;
			if (offset < size)
				std::memcpy(&tail, bytes + offset, size - offset);
			Mix(tail ^ (static_cast<uint64_t>(size) << 56));
		}

		template<typename T>
		void AddValue(const T& value)
		{
			Add(&value, sizeof(T));
		}

		uint64_t Get() const { return m_Hash; }

	private:
		void Mix(uint64_t word)
		{
			m_Hash = (m_Hash ^ (word * 0x9E3779B97F4A7C15ull)) * 0x100000001B3ull;
			m_Hash ^= m_Hash >> 29;
		}

		uint64_t m_Hash = 14695981039346656037ull;
	};

}

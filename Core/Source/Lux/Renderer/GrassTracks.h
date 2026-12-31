#pragma once

#include "Lux/Core/Ref.h"

#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_map>

namespace Lux {

	// Where grass has been pushed over, in a terrain's local XZ. Bodies stamp it as they move; blades that a
	// passing body pushed spring back (the shader works that out from the stamp's time, so nothing is simulated
	// here), and tracks stay. Read by GrassTerrain.glslh, which must match the layout.
	class GrassTracks : public RefCounted
	{
	public:
		static constexpr float CellSize = 0.125f;
		static constexpr int32_t TileCells = 64;   // 8 m
		static constexpr int32_t WindowTiles = 16; // held by the GPU around the camera: 128 m

		struct Texel
		{
			uint32_t Bits = 0; // low 16 bits what stays, high 16 what springs back: direction, then amount
			float Time = 0.0f; // of the last passing stamp
		};
		using Tile = std::array<Texel, TileCells * TileCells>;

		struct Entry
		{
			Tile Cells{};
			uint64_t Revision = 0;
		};

		// The capsule from `from` to `to`: grass in it leans out of the way and along the travel.
		void Stamp(glm::vec2 from, glm::vec2 to, float radius, float strength, bool stays, float time)
		{
			const glm::vec2 travel = to - from;
			const float length2 = glm::dot(travel, travel);
			const glm::ivec2 low = glm::ivec2(glm::floor((glm::min(from, to) - radius) / CellSize));
			const glm::ivec2 high = glm::ivec2(glm::floor((glm::max(from, to) + radius) / CellSize));
			for (int32_t z = low.y; z <= high.y; z++)
			{
				for (int32_t x = low.x; x <= high.x; x++)
				{
					const glm::vec2 point = (glm::vec2(x, z) + 0.5f) * CellSize;
					const float along = length2 > 1e-8f ? glm::clamp(glm::dot(point - from, travel) / length2, 0.0f, 1.0f) : 0.0f;
					glm::vec2 out = point - (from + travel * along);
					const float distance = glm::length(out);
					if (distance >= radius)
						continue;
					const uint32_t amount = (uint32_t)std::lround(glm::clamp((1.0f - distance / radius) * 4.0f, 0.0f, 1.0f) * glm::clamp(strength, 0.0f, 1.0f) * 255.0f);
					if (amount == 0)
						continue;
					out = distance > 1e-4f ? out / distance : glm::vec2(1.0f, 0.0f);
					if (length2 > 1e-8f)
						out += travel / std::sqrt(length2);
					const float angle = glm::dot(out, out) > 1e-6f ? std::atan2(out.y, out.x) : 0.0f;
					const uint32_t packed = ((uint32_t)std::lround(angle / glm::two_pi<float>() * 256.0f) & 255u) | amount << 8;
					Write({ x, z }, packed, stays, time);
				}
			}
		}

		const Entry* Find(glm::ivec2 tile) const
		{
			const auto it = m_Tiles.find(Key(tile));
			return it == m_Tiles.end() ? nullptr : &it->second;
		}

		// Changes when a track that stays does.
		uint64_t TrackRevision() const { return m_TrackRevision; }

	private:
		static uint64_t Key(glm::ivec2 tile) { return (uint64_t)(uint32_t)tile.x << 32 | (uint32_t)tile.y; }

		void Write(glm::ivec2 cell, uint32_t packed, bool stays, float time)
		{
			const glm::ivec2 tile = cell >> 6; // TileCells
			auto it = m_Tiles.find(Key(tile));
			if (it == m_Tiles.end())
			{
				// shortcut: 16 MB of tiles, then an arbitrary one is forgotten; age them if maps outgrow it.
				if (m_Tiles.size() >= 512)
					m_Tiles.erase(m_Tiles.begin());
				it = m_Tiles.try_emplace(Key(tile)).first;
			}
			Texel& texel = it->second.Cells[(cell.y & (TileCells - 1)) * TileCells + (cell.x & (TileCells - 1))];
			if (stays)
			{
				if ((packed >> 8) < ((texel.Bits >> 8) & 255u) || packed == (texel.Bits & 0xFFFFu))
					return;
				texel.Bits = (texel.Bits & 0xFFFF0000u) | packed;
				m_TrackRevision++;
			}
			else
			{
				// A body at rest stamps every frame: only a tenth of a second on is worth uploading again.
				const bool fresh = std::abs(time - texel.Time) < 0.1f;
				if (fresh && (packed >> 8) <= (texel.Bits >> 24))
					return;
				texel.Bits = (texel.Bits & 0xFFFFu) | packed << 16;
				texel.Time = time;
			}
			it->second.Revision = ++m_Revision;
		}

		std::unordered_map<uint64_t, Entry> m_Tiles;
		uint64_t m_Revision = 0, m_TrackRevision = 0;
	};

}

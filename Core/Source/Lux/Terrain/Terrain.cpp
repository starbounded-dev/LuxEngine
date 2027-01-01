// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "Terrain.h"

#include "WorldMap.h"
#include "Lux/Asset/AssetManager.h"
#include "Lux/Project/Project.h"

#include "Lux/Asset/AssetReference.h"
#include "Lux/Asset/TextureImporter.h"
#include "Lux/Serialization/StreamReader.h"
#include "Lux/Serialization/StreamWriter.h"

#include <glm/gtc/packing.hpp>

#include <cstring>

namespace Lux {

	namespace
	{
		constexpr uint32_t k_Magic = 0x5252544C; // "LTRR"
		constexpr uint32_t k_Version = 3;
		constexpr float k_RaisePerSecond = 20.0f; // metres at full strength, at the brush centre

		uint32_t RoundResolution(uint32_t resolution)
		{
			const uint32_t chunks = std::clamp((resolution + Terrain::ChunkQuads / 2) / Terrain::ChunkQuads,
				1u, (Terrain::MaxResolution - 1) / Terrain::ChunkQuads);
			return chunks * Terrain::ChunkQuads + 1;
		}

		constexpr uint32_t k_MaxReferenceLength = 4096;

		// An asset path inside a PathModeScope (the .lterrain file), else the handle's number (packs).
		void WriteReference(StreamWriter& stream, AssetHandle handle)
		{
			std::string text = AssetReference::PathModeFlag() ? AssetReference::PathFor(handle) : std::string();
			if (text.empty())
				text = std::to_string((uint64_t)handle);
			stream.WriteRaw<uint32_t>((uint32_t)text.size());
			stream.WriteData(text.data(), text.size());
		}

		bool ReadReference(StreamReader& stream, uint64_t& remaining, AssetHandle& handle)
		{
			uint32_t length = 0;
			if (remaining < sizeof(length))
				return false;
			stream.ReadRaw(length);
			remaining -= sizeof(length);
			if (length == 0 || length > k_MaxReferenceLength || length > remaining)
				return false;
			std::string text(length, '\0');
			if (!stream.ReadData(text.data(), length))
				return false;
			remaining -= length;
			uint64_t number = 0;
			handle = AssetReference::TryParseHandle(text, number) ? AssetHandle(number) : AssetReference::ResolvePath(text);
			return true;
		}

		uint16_t EncodeHeight(float localHeight, float maxHeight)
		{
			return (uint16_t)std::lround(std::clamp(localHeight / maxHeight + 0.25f, 0.0f, 1.0f) * 65535.0f);
		}
	}

	void TerrainRect::Include(const TerrainRect& other)
	{
		if (other.IsEmpty())
			return;
		if (IsEmpty())
		{
			*this = other;
			return;
		}
		Min = glm::min(Min, other.Min);
		Max = glm::max(Max, other.Max);
	}

	Terrain::Terrain(uint32_t resolution, float size, float maxHeight)
		: m_Resolution(RoundResolution(resolution)), m_Size(std::clamp(size, 16.0f, 16384.0f)), m_MaxHeight(std::clamp(maxHeight, 1.0f, 8000.0f))
	{
		const size_t samples = (size_t)m_Resolution * m_Resolution;
		m_Heights.assign(samples, EncodeHeight(0.0f, m_MaxHeight));
		m_Weights.assign(samples, 0x000000FFu); // all layer 0
		m_Layers[0].Tint = { 0.33f, 0.45f, 0.19f }; // grass
		m_Layers[1].Tint = { 0.45f, 0.43f, 0.40f }; // rock
		m_Layers[2].Tint = { 0.42f, 0.31f, 0.21f }; // dirt
		m_Layers[3].Tint = { 0.90f, 0.91f, 0.93f }; // snow
	}

	size_t Terrain::Index(int32_t x, int32_t z) const
	{
		const int32_t last = (int32_t)m_Resolution - 1;
		return (size_t)std::clamp(z, 0, last) * m_Resolution + (size_t)std::clamp(x, 0, last);
	}

	float Terrain::GetSampleHeight(int32_t x, int32_t z) const
	{
		return (m_Heights[Index(x, z)] / 65535.0f - 0.25f) * m_MaxHeight;
	}

	glm::vec3 Terrain::GetSampleNormal(int32_t x, int32_t z) const
	{
		const float dx = GetSampleHeight(x + 1, z) - GetSampleHeight(x - 1, z);
		const float dz = GetSampleHeight(x, z + 1) - GetSampleHeight(x, z - 1);
		return glm::normalize(glm::vec3(-dx, 2.0f * GetSpacing(), -dz));
	}

	uint32_t Terrain::GetSampleWeights(int32_t x, int32_t z) const
	{
		return m_Weights[Index(x, z)];
	}

	bool Terrain::GetHeight(float x, float z, float& outHeight) const
	{
		const float gridX = (x + 0.5f * m_Size) / GetSpacing();
		const float gridZ = (z + 0.5f * m_Size) / GetSpacing();
		const float last = float(m_Resolution - 1);
		if (!(gridX >= 0.0f && gridZ >= 0.0f && gridX <= last && gridZ <= last))
			return false;

		const int32_t cellX = std::min((int32_t)gridX, (int32_t)m_Resolution - 2);
		const int32_t cellZ = std::min((int32_t)gridZ, (int32_t)m_Resolution - 2);
		const float fx = gridX - cellX;
		const float fz = gridZ - cellZ;
		// Each quad splits along its (0,0)-(1,1) diagonal, like the chunk meshes and Jolt's height field.
		const float h00 = GetSampleHeight(cellX, cellZ);
		const float h11 = GetSampleHeight(cellX + 1, cellZ + 1);
		if (fz >= fx)
		{
			const float h01 = GetSampleHeight(cellX, cellZ + 1);
			outHeight = h00 + (h11 - h01) * fx + (h01 - h00) * fz;
		}
		else
		{
			const float h10 = GetSampleHeight(cellX + 1, cellZ);
			outHeight = h00 + (h10 - h00) * fx + (h11 - h10) * fz;
		}
		return true;
	}

	bool Terrain::Raycast(const glm::vec3& origin, const glm::vec3& direction, float& outDistance) const
	{
		const float length = glm::length(direction);
		if (length < 1e-8f)
			return false;
		const glm::vec3 dir = direction / length;

		// Clip to the terrain's box, then march it in half-quad steps and bisect the crossing.
		const glm::vec3 boxMin(-0.5f * m_Size, GetMinLocalHeight() - 0.01f, -0.5f * m_Size);
		const glm::vec3 boxMax(0.5f * m_Size, GetMinLocalHeight() + m_MaxHeight + 0.01f, 0.5f * m_Size);
		float nearT = 0.0f, farT = FLT_MAX;
		for (int axis = 0; axis < 3; axis++)
		{
			if (std::abs(dir[axis]) < 1e-8f)
			{
				if (origin[axis] < boxMin[axis] || origin[axis] > boxMax[axis])
					return false;
				continue;
			}
			float t0 = (boxMin[axis] - origin[axis]) / dir[axis];
			float t1 = (boxMax[axis] - origin[axis]) / dir[axis];
			if (t0 > t1)
				std::swap(t0, t1);
			nearT = std::max(nearT, t0);
			farT = std::min(farT, t1);
		}
		if (nearT > farT)
			return false;

		// Signed height above the surface; positions outside in X/Z (rounding at the box edge) clamp in.
		const auto above = [&](float t)
		{
			glm::vec3 p = origin + dir * t;
			const float half = 0.5f * m_Size;
			float height = 0.0f;
			GetHeight(std::clamp(p.x, -half, half), std::clamp(p.z, -half, half), height);
			return p.y - height;
		};

		const float step = 0.5f * GetSpacing();
		float previousT = nearT;
		if (above(nearT) < 0.0f)
			return false; // from below the ground
		for (float t = nearT + step; previousT < farT; t += step)
		{
			const float current = std::min(t, farT);
			if (above(current) <= 0.0f)
			{
				float lo = previousT, hi = current;
				for (int i = 0; i < 24; i++)
				{
					const float mid = 0.5f * (lo + hi);
					(above(mid) > 0.0f ? lo : hi) = mid;
				}
				outDistance = hi / length;
				return true;
			}
			previousT = current;
		}
		return false;
	}

	TerrainRect Terrain::ApplyBrush(const TerrainBrush& brush, float x, float z, float deltaTime)
	{
		FinishPlanting();
		const float spacing = GetSpacing();
		const float radius = std::max(brush.Radius, spacing);
		const float gridX = (x + 0.5f * m_Size) / spacing;
		const float gridZ = (z + 0.5f * m_Size) / spacing;
		const float gridRadius = radius / spacing;

		TerrainRect rect;
		rect.Min = glm::max(glm::ivec2(glm::floor(glm::vec2(gridX, gridZ) - gridRadius)), glm::ivec2(0));
		rect.Max = glm::min(glm::ivec2(glm::ceil(glm::vec2(gridX, gridZ) + gridRadius)) + 1, glm::ivec2((int32_t)m_Resolution));
		if (rect.IsEmpty() || deltaTime <= 0.0f)
			return {};

		const float strength = std::clamp(brush.Strength, 0.0f, 1.0f);
		// Smoothing reads neighbours as they were before this step.
		std::vector<float> smoothed;
		const int32_t width = rect.Max.x - rect.Min.x;
		if (brush.Mode == TerrainBrushMode::Smooth)
		{
			smoothed.resize((size_t)width * (rect.Max.y - rect.Min.y));
			for (int32_t j = rect.Min.y; j < rect.Max.y; j++)
			{
				for (int32_t i = rect.Min.x; i < rect.Max.x; i++)
				{
					float sum = 0.0f;
					for (int32_t dz = -2; dz <= 2; dz++)
						for (int32_t dx = -2; dx <= 2; dx++)
							sum += GetSampleHeight(i + dx, j + dz);
					smoothed[(size_t)(j - rect.Min.y) * width + (i - rect.Min.x)] = sum / 25.0f;
				}
			}
		}

		bool changed = false;
		for (int32_t j = rect.Min.y; j < rect.Max.y; j++)
		{
			for (int32_t i = rect.Min.x; i < rect.Max.x; i++)
			{
				const float distance = glm::length(glm::vec2(i - gridX, j - gridZ)) / gridRadius;
				if (distance >= 1.0f)
					continue;
				const float falloff = 1.0f - distance * distance * (3.0f - 2.0f * distance); // smoothstep
				const size_t index = Index(i, j);

				if (brush.Mode == TerrainBrushMode::Paint)
				{
					const uint32_t layer = std::min(brush.Layer, LayerCount - 1);
					glm::vec4 weights = glm::unpackUnorm4x8(m_Weights[index]);
					glm::vec4 target(0.0f);
					target[layer] = 1.0f;
					weights = glm::mix(weights, target, std::min(falloff * strength * deltaTime * 10.0f, 1.0f));
					weights /= std::max(weights.x + weights.y + weights.z + weights.w, 1e-5f);
					uint32_t packed = glm::packUnorm4x8(weights);
					// Rounding must not stop a layer just short of full.
					if (packed == m_Weights[index] && weights[layer] < 1.0f && falloff * strength > 0.0f)
					{
						glm::uvec4 bytes(packed & 255u, (packed >> 8) & 255u, (packed >> 16) & 255u, packed >> 24);
						if (bytes[layer] < 255u)
						{
							bytes[layer]++;
							for (uint32_t other = 0; other < LayerCount; other++)
							{
								if (other != layer && bytes[other] > 0u)
								{
									bytes[other]--;
									break;
								}
							}
						}
						packed = bytes.x | (bytes.y << 8) | (bytes.z << 16) | (bytes.w << 24);
					}
					changed |= packed != m_Weights[index];
					m_Weights[index] = packed;
					continue;
				}

				float height = GetSampleHeight(i, j);
				const float blend = std::min(falloff * strength * deltaTime * 8.0f, 1.0f);
				switch (brush.Mode)
				{
					case TerrainBrushMode::Raise: height += k_RaisePerSecond * falloff * strength * deltaTime; break;
					case TerrainBrushMode::Lower: height -= k_RaisePerSecond * falloff * strength * deltaTime; break;
					case TerrainBrushMode::Smooth: height = glm::mix(height, smoothed[(size_t)(j - rect.Min.y) * width + (i - rect.Min.x)], blend); break;
					case TerrainBrushMode::Flatten: height = glm::mix(height, brush.FlattenHeight, blend); break;
					case TerrainBrushMode::Paint: break;
				}
				const uint16_t encoded = EncodeHeight(height, m_MaxHeight);
				changed |= encoded != m_Heights[index];
				m_Heights[index] = encoded;
			}
		}

		if (!changed)
			return {};
		MarkRect(rect, brush.Mode != TerrainBrushMode::Paint, brush.Mode == TerrainBrushMode::Paint);
		return rect;
	}

	void Terrain::MarkRect(const TerrainRect& rect, bool heights, bool weights)
	{
		m_Dirty = true;
		m_WeightsDirty |= weights;
		m_WeightRevision += weights ? 1 : 0;
		if (!heights)
			return;
		m_HeightRevision++;
		if (m_Nodes.empty())
			return;
		// A sample also sets the normals of its neighbours, and border samples belong to two chunks.
		const int32_t chunks = (int32_t)GetChunksPerSide();
		const glm::ivec2 first = glm::max((rect.Min - 2) / (int32_t)ChunkQuads, glm::ivec2(0));
		const glm::ivec2 last = glm::min((rect.Max + 1) / (int32_t)ChunkQuads, glm::ivec2(chunks - 1));
		for (Node& node : m_Nodes)
		{
			const glm::ivec2 low = glm::ivec2(node.X, node.Z) << (int32_t)node.Level, high = low + ((1 << node.Level) - 1);
			if (glm::all(glm::lessThanEqual(low, last)) && glm::all(glm::greaterThanEqual(high, first)))
				node.Dirty = 1;
		}
	}

	TerrainPatch Terrain::CopyPatch(const TerrainRect& rect) const
	{
		TerrainPatch patch;
		patch.Rect = rect;
		if (rect.IsEmpty())
			return patch;
		for (int32_t j = rect.Min.y; j < rect.Max.y; j++)
		{
			const size_t row = Index(rect.Min.x, j);
			const size_t width = (size_t)(rect.Max.x - rect.Min.x);
			patch.Heights.insert(patch.Heights.end(), m_Heights.begin() + row, m_Heights.begin() + row + width);
			patch.Weights.insert(patch.Weights.end(), m_Weights.begin() + row, m_Weights.begin() + row + width);
		}
		return patch;
	}

	TerrainPatch Terrain::CropPatch(const TerrainPatch& source, const TerrainRect& rect) const
	{
		TerrainPatch patch;
		patch.Rect = rect;
		const int32_t sourceWidth = source.Rect.Max.x - source.Rect.Min.x;
		for (int32_t j = rect.Min.y; j < rect.Max.y; j++)
		{
			const size_t row = (size_t)(j - source.Rect.Min.y) * sourceWidth + (rect.Min.x - source.Rect.Min.x);
			const size_t width = (size_t)(rect.Max.x - rect.Min.x);
			patch.Heights.insert(patch.Heights.end(), source.Heights.begin() + row, source.Heights.begin() + row + width);
			patch.Weights.insert(patch.Weights.end(), source.Weights.begin() + row, source.Weights.begin() + row + width);
		}
		return patch;
	}

	namespace {

		// Is `at` within `beside` metres of a river's edge and less than `above` over its surface?
		bool NearRiver(const WorldMap& map, const glm::vec3& at, float beside, float above)
		{
			for (const WorldRiver& river : map.Rivers)
			{
				for (size_t i = 0; i + 1 < river.Points.size(); i++)
				{
					if (InRiverPiece(river.Points[i], river.Points[i + 1], 0.5f * std::max(river.Widths[i], river.Widths[i + 1]), at, beside, above))
						return true;
				}
			}
			return false;
		}

	}

	void Terrain::ImportWorldMap(const WorldMap& map, float heightScale, float terrace)
	{
		FinishPlanting();
		// Sculpting done on the world that was here stays on the new one.
		const std::string edits = EncodeEdits();
		const uint32_t from = map.Resolution;
		auto sample = [&](const std::vector<float>& values, float x, float z)
		{
			const uint32_t ix = std::min((uint32_t)x, from - 2), iz = std::min((uint32_t)z, from - 2);
			const float u = x - float(ix), v = z - float(iz);
			const size_t i = (size_t)iz * from + ix;
			return glm::mix(glm::mix(values[i], values[i + 1], u), glm::mix(values[i + from], values[i + from + 1], u), v);
		};
		const float scale = float(from - 1) / float(m_Resolution - 1);
		// The full-size world gets real water in its biggest lakes: their beds stay under the surface, and
		// low ground that the water's rectangle would also cover is raised just above it. A scaled model,
		// and every smaller lake, shows the surface as flat ground.
		const bool realWater = heightScale == 1.0f && terrace == 0.0f;
		std::vector<float> ground = map.Water;
		if (realWater)
		{
			const float spacing = map.Size / float(from - 1);
			for (size_t i = 0; i < ground.size(); i++)
			{
				if (map.LakeOf[i])
					ground[i] = std::min(map.Heights[i], map.Water[i] - 2.0f);
			}
			for (const WorldLake& lake : map.Lakes)
			{
				for (uint32_t z = (uint32_t)(lake.MinZ / spacing); z <= (uint32_t)(lake.MaxZ / spacing); z++)
				{
					for (uint32_t x = (uint32_t)(lake.MinX / spacing); x <= (uint32_t)(lake.MaxX / spacing); x++)
					{
						const size_t i = (size_t)z * from + x;
						if (!map.LakeOf[i])
							ground[i] = std::max(ground[i], lake.Level + 0.5f);
					}
				}
			}
		}
		for (uint32_t z = 0; z < m_Resolution; z++)
		{
			for (uint32_t x = 0; x < m_Resolution; x++)
			{
				float height = sample(ground, x * scale, z * scale) * heightScale;
				if (terrace > 0.0f)
					height = std::round(height / terrace) * terrace;
				m_Heights[Index(x, z)] = EncodeHeight(height, m_MaxHeight);
			}
		}
		// Samples within 40 m or so of a lake's water, where its shore is muddy.
		std::vector<uint8_t> shore(map.LakeOf.size(), 0);
		for (size_t i = 0; i < shore.size(); i++)
			shore[i] = map.LakeOf[i] && map.LakeOf[i] != WorldMap::RiverSample;
		for (int pass = 0; pass < 5; pass++)
		{
			const std::vector<uint8_t> before = shore;
			for (size_t i = from; i + from < shore.size(); i++)
				shore[i] = before[i] | before[i - 1] | before[i + 1] | before[i - from] | before[i + from];
		}
		for (int32_t z = 0; z < (int32_t)m_Resolution; z++)
		{
			for (int32_t x = 0; x < (int32_t)m_Resolution; x++)
			{
				// From the world's own heights and slopes, so a model is painted like the world.
				const float wx = x * scale, wz = z * scale, step = map.Size / float(from - 1);
				const float height = sample(map.Heights, wx, wz);
				const float dx = (sample(map.Heights, std::min(wx + 1.0f, float(from - 1)), wz) - sample(map.Heights, std::max(wx - 1.0f, 0.0f), wz)) / (2.0f * step);
				const float dz = (sample(map.Heights, wx, std::min(wz + 1.0f, float(from - 1))) - sample(map.Heights, wx, std::max(wz - 1.0f, 0.0f))) / (2.0f * step);
				const float up = 1.0f / std::sqrt(dx * dx + dz * dz + 1.0f);
				const float rock = 1.0f - glm::smoothstep(0.62f, 0.78f, up);
				// Snow lies by the slope of the whole face, or every ledge across a cliff is a white stripe.
				const float bx = (sample(map.Heights, std::min(wx + 6.0f, float(from - 1)), wz) - sample(map.Heights, std::max(wx - 6.0f, 0.0f), wz)) / (12.0f * step);
				const float bz = (sample(map.Heights, wx, std::min(wz + 6.0f, float(from - 1))) - sample(map.Heights, wx, std::max(wz - 6.0f, 0.0f))) / (12.0f * step);
				const float broadUp = 1.0f / std::sqrt(bx * bx + bz * bz + 1.0f);
				// Wind, its way fixed by the seed, strips snow from the faces it hits and drifts it behind ridges and into
				// hollows.
				const float blowing = float(map.Seed % 360) * 0.01745329f;
				const float lee = -(bx * std::cos(blowing) + bz * std::sin(blowing)) * broadUp;
				const float around = 0.25f * (sample(map.Heights, std::min(wx + 4.0f, float(from - 1)), wz) + sample(map.Heights, std::max(wx - 4.0f, 0.0f), wz)
					+ sample(map.Heights, wx, std::min(wz + 4.0f, float(from - 1))) + sample(map.Heights, wx, std::max(wz - 4.0f, 0.0f)));
				const float drifted = height + lee * 260.0f + glm::clamp(around - height, -12.0f, 12.0f) * 14.0f;
				const float snow = glm::smoothstep(1850.0f, 2250.0f, drifted) * glm::smoothstep(0.4f, 0.6f, broadUp);
				glm::vec4 weights((1.0f - rock) * (1.0f - snow), rock * (1.0f - snow), 0.0f, snow);
				const uint32_t nearest = (uint32_t)(wz + 0.5f) * from + (uint32_t)(wx + 0.5f);
				if (sample(map.Water, wx, wz) - height > 0.5f)
					weights = realWater && map.LakeOf[std::min<size_t>(nearest, map.LakeOf.size() - 1)]
						? glm::vec4(0.0f, 1.0f, 0.0f, 0.0f) : glm::vec4(0.0f, 0.0f, 1.0f, 0.0f);
				else if (realWater)
				{
					if (!map.Rubble.empty() && map.Rubble[std::min<size_t>(nearest, map.Rubble.size() - 1)])
						weights = glm::vec4(0.15f, 0.85f, 0.0f, 0.0f);
					const float half = 0.5f * m_Size;
					const float forest = ForestDensity(map.Seed, x * GetSpacing() - half, z * GetSpacing() - half, height, up) * weights.x;
					weights.x -= forest;
					weights.z += forest;
					// Stony mud along the river banks and lake shores.
					const glm::vec3 bank(x * GetSpacing(), height, z * GetSpacing());
					if (NearRiver(map, bank, 6.0f, 1.6f))
						weights = glm::vec4(0.0f, 0.65f, 0.35f, 0.0f) * 0.68f; // short of one: wet ground is darker and shines more
					const glm::vec2 at(x * GetSpacing(), z * GetSpacing());
					for (const WorldLake& lake : map.Lakes)
					{
						if (!shore.empty() && shore[std::min<size_t>(nearest, shore.size() - 1)] && at.x > lake.MinX - 30.0f && at.x < lake.MaxX + 30.0f && at.y > lake.MinZ - 30.0f && at.y < lake.MaxZ + 30.0f)
						{
							const float mud = 1.0f - glm::smoothstep(lake.Level + 0.5f, lake.Level + 1.8f, height);
							weights = glm::mix(weights, glm::vec4(0.0f, 0.7f, 0.3f, 0.0f), mud);
							weights *= 1.0f - 0.35f * (1.0f - glm::smoothstep(lake.Level + 0.2f, lake.Level + 1.3f, height));
						}
					}
				}
				m_Weights[Index(x, z)] = glm::packUnorm4x8(weights);
			}
		}
		// Bare rock over and in front of a cave: grass would grow through its mouth.
		for (const WorldCave& cave : map.Caves)
		{
			const float spacing = GetSpacing();
			for (size_t k = 0; k < cave.Points.size(); k++)
			{
				const glm::vec3& point = cave.Points[k];
				const float reach = WorldCave::HalfWidth * WorldCave::WideAt(k, cave.Points.size()) + 3.0f;
				const int32_t x0 = std::max((int32_t)((point.x - reach) / spacing), 0), x1 = std::min((int32_t)((point.x + reach) / spacing) + 1, (int32_t)m_Resolution - 1);
				const int32_t z0 = std::max((int32_t)((point.z - reach) / spacing), 0), z1 = std::min((int32_t)((point.z + reach) / spacing) + 1, (int32_t)m_Resolution - 1);
				for (int32_t z = z0; z <= z1; z++)
					for (int32_t x = x0; x <= x1; x++)
						if (std::hypot(x * spacing - point.x, z * spacing - point.z) < reach)
							m_Weights[Index(x, z)] = glm::packUnorm4x8(glm::vec4(0.0f, 1.0f, 0.0f, 0.0f));
			}
		}
		// Layer 2 is forest floor on the real world, so woods show from far away, and water on a model.
		m_Layers[2].Tint = realWater ? glm::vec3(0.10f, 0.19f, 0.10f) : glm::vec3(0.20f, 0.36f, 0.48f);
		m_Layers[2].Roughness = realWater ? 0.95f : 0.15f;

		m_HasPlants = realWater;
		m_PlantSeed = map.Seed;
		m_PlantCentre = glm::vec3(1.0e9f);
		m_Plants.clear();
		m_LakeRects.clear();
		for (const WorldLake& lake : map.Lakes)
		{
			const float half = 0.5f * m_Size;
			m_LakeRects.push_back({ lake.MinX - half, lake.Level, lake.MinZ - half });
			m_LakeRects.push_back({ lake.MaxX - half, lake.Level, lake.MaxZ - half });
		}

		m_RiverPieces.clear();
		m_RiverHalves.clear();
		for (const WorldRiver& river : map.Rivers)
		{
			const glm::vec3 shift(0.5f * m_Size, 0.0f, 0.5f * m_Size);
			for (size_t i = 0; i + 1 < river.Points.size(); i++)
			{
				m_RiverPieces.insert(m_RiverPieces.end(), { river.Points[i] - shift, river.Points[i + 1] - shift });
				m_RiverHalves.push_back(0.5f * std::max(river.Widths[i], river.Widths[i + 1]));
			}
		}

		m_Falls.clear();
		m_Arches.clear();
		if (realWater)
		{
			const glm::vec3 shift(0.5f * m_Size, 0.0f, 0.5f * m_Size);
			// Beside every other rock tower, a natural arch: what is left of a wall of the same rock.
			for (size_t i = 0; i < map.Landmarks.size(); i += 2)
			{
				const glm::vec3 at = map.Landmarks[i] - shift + glm::vec3(48.0f, 0.0f, 14.0f);
				float ground = 0.0f;
				if (GetHeight(at.x, at.z, ground))
					m_Arches.push_back({ at.x, ground, at.z });
			}
			for (const WorldFall& fall : map.Falls)
				m_Falls.insert(m_Falls.end(), { glm::vec4(fall.Top - shift, fall.Width), glm::vec4(fall.Bottom - shift, fall.Width) });
		}
		m_RoadAt = map.RoadAt;
		m_RoadSide = map.Resolution;
		m_Roads.clear();
		m_RoadWidths.clear();
		for (const WorldRoad& road : map.Roads)
		{
			if (!realWater)
			{
				// A model shows its roads as pale lines in the ground.
				const float toVertex = float(m_Resolution - 1) / map.Size;
				for (const glm::vec3& point : road.Points)
					m_Weights[Index((uint32_t)(point.x * toVertex + 0.5f), (uint32_t)(point.z * toVertex + 0.5f))] = glm::packUnorm4x8({ 0.0f, 0.0f, 0.0f, 1.0f });
				continue;
			}
			const float half = 0.5f * m_Size;
			std::vector<glm::vec3>& line = m_Roads.emplace_back();
			for (const glm::vec3& point : road.Points)
				line.push_back({ point.x - half, point.y * heightScale, point.z - half });
			m_RoadWidths.push_back(road.Width);
		}
		m_Tunnels.clear();
		m_TunnelHalves.clear();
		for (const WorldRoad& road : map.Roads)
		{
			if (!realWater)
				break;
			const glm::vec3 shift(0.5f * m_Size, 0.0f, 0.5f * m_Size);
			for (const auto& [first, last] : road.Tunnels)
			{
				// A little out from the hill, so the mouths stand against it.
				const size_t from = first > 2 ? first - 2 : 0, to = std::min<size_t>(last + 2, road.Points.size() - 1);
				const glm::vec3 middle = road.Points[(from + to) / 2] - shift;
				// Two roads that share a stretch share its tunnel.
				if (std::any_of(m_Tunnels.begin(), m_Tunnels.end(), [&](const std::vector<glm::vec3>& other)
					{ return std::any_of(other.begin(), other.end(), [&](const glm::vec3& p) { return glm::distance(p, middle) < 8.0f; }); }))
					continue;
				std::vector<glm::vec3>& tunnel = m_Tunnels.emplace_back();
				for (size_t k = from; k < to; k += 2)
					tunnel.push_back(road.Points[k] - shift);
				tunnel.push_back(road.Points[to] - shift);
				m_TunnelHalves.push_back(0.5f * road.Width + 1.5f);
			}
		}
		// The hill is cut back to road level for the first 20 m at each mouth, or its foot would hang across the
		// opening. Higher ground past that is left open where it meets the passage (IsHole).
		for (size_t t = 0; t < m_Tunnels.size(); t++)
		{
			const std::vector<glm::vec3>& line = m_Tunnels[t];
			const float half = 0.5f * m_Size, reach = m_TunnelHalves[t] + 3.5f;
			const int32_t around = (int32_t)(reach / GetSpacing()) + 1;
			// The ten metres in front of each mouth too.
			std::vector<glm::vec3> cut;
			for (size_t k = 0; k < line.size(); k++)
			{
				if (k <= 4 || k + 5 >= line.size())
					cut.push_back(line[k]);
			}
			for (const auto& [mouth, inner] : { std::pair{ line.front(), line[1] }, std::pair{ line.back(), line[line.size() - 2] } })
			{
				const glm::vec3 out = glm::normalize(mouth - inner);
				cut.insert(cut.end(), { mouth + out * 5.0f, mouth + out * 10.0f });
			}
			for (const glm::vec3& point : cut)
			{
				const int32_t cx = (int32_t)((point.x + half) / GetSpacing()), cz = (int32_t)((point.z + half) / GetSpacing());
				for (int32_t z = std::max(cz - around, 0); z <= std::min(cz + around + 1, (int32_t)m_Resolution - 1); z++)
				{
					for (int32_t x = std::max(cx - around, 0); x <= std::min(cx + around + 1, (int32_t)m_Resolution - 1); x++)
					{
						if (std::hypot(x * GetSpacing() - half - point.x, z * GetSpacing() - half - point.z) < reach && GetSampleHeight(x, z) > point.y - 0.1f)
							m_Heights[Index(x, z)] = EncodeHeight(point.y - 0.3f, m_MaxHeight);
					}
				}
			}
		}
		m_Caves.clear();
		m_CaveBounds.clear();
		for (const WorldCave& cave : map.Caves)
		{
			if (!realWater)
				break;
			std::vector<glm::vec3>& line = m_Caves.emplace_back();
			for (const glm::vec3& point : cave.Points)
				line.push_back(point - glm::vec3(0.5f * m_Size, 0.0f, 0.5f * m_Size));
			glm::vec4& bounds = m_CaveBounds.emplace_back(line[0].x, line[0].z, line[0].x, line[0].z);
			for (const glm::vec3& point : line)
				bounds = { std::min(bounds.x, point.x), std::min(bounds.y, point.z), std::max(bounds.z, point.x), std::max(bounds.w, point.z) };

			// Cut the hillside down to the floor where it would cross the passage, and a step in front of the
			// mouth. Higher ground stays, to roof it.
			std::vector<glm::vec3> cut = line;
			cut.push_back(line[0] - glm::normalize(line[1] - line[0]) * 4.0f);
			const float half = 0.5f * m_Size;
			for (size_t k = 0; k < cut.size(); k++)
			{
				const glm::vec3& point = cut[k];
				const float wide = k < line.size() ? WorldCave::WideAt(k, line.size()) : 1.0f;
				const float reach = WorldCave::HalfWidth * wide + 1.0f, high = WorldCave::Height * WorldCave::HighAt(wide);
				const int32_t around = (int32_t)(reach / GetSpacing()) + 1;
				const int32_t cx = (int32_t)((point.x + half) / GetSpacing()), cz = (int32_t)((point.z + half) / GetSpacing());
				for (int32_t z = cz - around; z <= cz + around + 1; z++)
				{
					for (int32_t x = cx - around; x <= cx + around + 1; x++)
					{
						const float height = GetSampleHeight(x, z);
						if (std::hypot(x * GetSpacing() - half - point.x, z * GetSpacing() - half - point.z) < reach
							&& x >= 0 && z >= 0 && x < (int32_t)m_Resolution && z < (int32_t)m_Resolution
							&& height > point.y - 0.1f && height < point.y + high + 1.0f)
							m_Heights[Index(x, z)] = EncodeHeight(point.y - 0.1f, m_MaxHeight);
					}
				}
			}
		}
		// Old road and cave meshes belong to the old world.
		for (AssetHandle handle : m_FeatureAssets)
		{
			if (Project::GetActive())
				Project::GetAssetManager()->RemoveAsset(handle);
		}
		m_FeatureAssets.clear();
		m_FeatureMeshes.clear();
		m_FarTiles.clear();
		m_CutTrees.clear();
		m_Tracks.clear();
		m_LayersDirty = true;
		if (realWater)
		{
			m_BuiltHeights = m_Heights;
			m_BuiltWeights = m_Weights;
			ApplyEdits(edits);
		}
		else
			m_BuiltHeights.clear(), m_BuiltWeights.clear();
		MarkRect(GetFullRect(), true, true);
	}

	// Runs of changed samples: where one starts and how many, then for each the height's change and the new
	// weights, or all ones for weights left as built.
	namespace {
		constexpr const char* k_Base64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
		constexpr uint32_t k_KeptWeights = 0xffffffffu;
	}

	std::string Terrain::EncodeEdits() const
	{
		if (m_BuiltHeights.size() != m_Heights.size())
			return {};
		std::vector<uint8_t> bytes;
		auto put = [&](uint32_t value, int size) { for (int i = 0; i < size; i++) bytes.push_back(uint8_t(value >> (8 * i))); };
		auto changed = [&](size_t i) { return m_Heights[i] != m_BuiltHeights[i] || m_Weights[i] != m_BuiltWeights[i]; };
		for (size_t i = 0; i < m_Heights.size();)
		{
			if (!changed(i))
			{
				i++;
				continue;
			}
			size_t end = i;
			while (end < m_Heights.size() && changed(end))
				end++;
			put((uint32_t)i, 4);
			put((uint32_t)(end - i), 4);
			for (; i < end; i++)
			{
				put(uint16_t(m_Heights[i] - m_BuiltHeights[i]), 2);
				put(m_Weights[i] != m_BuiltWeights[i] ? m_Weights[i] : k_KeptWeights, 4);
			}
		}
		std::string text;
		for (size_t i = 0; i < bytes.size(); i += 3)
		{
			const uint32_t three = bytes[i] << 16 | (i + 1 < bytes.size() ? bytes[i + 1] << 8 : 0) | (i + 2 < bytes.size() ? bytes[i + 2] : 0);
			const size_t have = std::min<size_t>(bytes.size() - i, 3);
			for (size_t k = 0; k < 4; k++)
				text += k <= have ? k_Base64[(three >> (18 - 6 * k)) & 63] : '=';
		}
		return text;
	}

	void Terrain::ApplyEdits(const std::string& edits)
	{
		std::vector<uint8_t> bytes;
		uint32_t held = 0, bits = 0;
		for (const char c : edits)
		{
			const char* found = c ? std::strchr(k_Base64, c) : nullptr;
			if (!found)
				continue;
			held = held << 6 | uint32_t(found - k_Base64);
			if ((bits += 6) >= 8)
				bytes.push_back(uint8_t(held >> (bits -= 8)));
		}
		size_t at = 0;
		auto get = [&](int size) { uint32_t value = 0; for (int i = 0; i < size; i++) value |= uint32_t(bytes[at++]) << (8 * i); return value; };
		while (at + 8 <= bytes.size())
		{
			const uint32_t first = get(4), count = get(4);
			// A damaged file changes nothing past where it stops making sense.
			if (first >= m_Heights.size() || count > m_Heights.size() - first || bytes.size() - at < size_t(count) * 6)
				break;
			for (uint32_t i = first; i < first + count; i++)
			{
				m_Heights[i] = (uint16_t)std::clamp(int(m_Heights[i]) + int16_t(get(2)), 0, 65535);
				if (const uint32_t weights = get(4); weights != k_KeptWeights)
					m_Weights[i] = weights;
			}
		}
		if (!edits.empty())
			MarkRect(GetFullRect(), true, true);
	}

	void Terrain::ApplyPatch(const TerrainPatch& patch)
	{
		FinishPlanting();
		if (patch.Rect.IsEmpty())
			return;
		const size_t width = (size_t)(patch.Rect.Max.x - patch.Rect.Min.x);
		size_t source = 0;
		for (int32_t j = patch.Rect.Min.y; j < patch.Rect.Max.y; j++, source += width)
		{
			const size_t row = Index(patch.Rect.Min.x, j);
			std::copy_n(patch.Heights.begin() + source, width, m_Heights.begin() + row);
			std::copy_n(patch.Weights.begin() + source, width, m_Weights.begin() + row);
		}
		MarkRect(patch.Rect, true, true);
	}

	void Terrain::SetLayer(uint32_t index, const TerrainLayer& layer)
	{
		if (index >= LayerCount)
			return;
		if (m_Layers[index].SurfaceMap != layer.SurfaceMap)
			m_Relief[index].clear();
		m_ReliefDirty = true;
		m_Layers[index] = layer;
		m_Dirty = true;
		m_LayersDirty = true;
	}

	// A filtered green channel for centimetre-scale vertices. Keep source pixels off the render thread.
	void Terrain::BakeDisplacement(uint32_t index, const std::filesystem::path& path)
	{
		if (index >= LayerCount)
			return;
		auto& map = m_Relief[index];
		map.clear();
		m_ReliefDirty = true;
		if (!m_Layers[index].SurfaceMap)
			return;
		ImageFormat format = ImageFormat::None;
		uint32_t width = 0, height = 0;
		Buffer image = TextureImporter::ToBufferFromFile(path, format, width, height, true);
		if (!image || format != ImageFormat::RGBA || !width || !height)
		{
			image.Release();
			LUX_CORE_ERROR_TAG("Terrain", "Cannot bake displacement from '{}'. Use an RGB or RGBA PNG.", path.string());
			return;
		}
		const auto* pixels = image.As<uint8_t>();
		map.resize(ReliefSide * ReliefSide);
		for (uint32_t y = 0; y < ReliefSide; y++)
		{
			const uint32_t top = y * height / ReliefSide;
			const uint32_t bottom = std::max(top + 1, (y + 1) * height / ReliefSide);
			for (uint32_t x = 0; x < ReliefSide; x++)
			{
				const uint32_t left = x * width / ReliefSide;
				const uint32_t right = std::max(left + 1, (x + 1) * width / ReliefSide);
				uint64_t sum = 0;
				for (uint32_t row = top; row < bottom; row++)
					for (uint32_t col = left; col < right; col++)
						sum += pixels[4 * (size_t(row) * width + col) + 1];
				map[y * ReliefSide + x] = uint8_t(sum / ((bottom - top) * (right - left)));
			}
		}
		image.Release();
	}

	void Terrain::Serialize(StreamWriter& stream) const
	{
		stream.WriteRaw<uint32_t>(k_Magic);
		// Keep unextended terrains readable by older editors.
		const bool hasSurfaceMaps = std::any_of(m_Layers.begin(), m_Layers.end(),
			[](const TerrainLayer& layer) { return layer.SurfaceMap != 0; });
		stream.WriteRaw<uint32_t>(hasSurfaceMaps ? k_Version : 1u);
		stream.WriteRaw<uint32_t>(m_Resolution);
		stream.WriteRaw<float>(m_Size);
		stream.WriteRaw<float>(m_MaxHeight);
		for (const TerrainLayer& layer : m_Layers)
		{
			WriteReference(stream, layer.Albedo);
			WriteReference(stream, layer.Normal);
			if (hasSurfaceMaps)
				WriteReference(stream, layer.SurfaceMap);
			stream.WriteRaw<glm::vec3>(layer.Tint);
			stream.WriteRaw<float>(layer.Roughness);
			stream.WriteRaw<float>(layer.TileSize);
		}
		if (hasSurfaceMaps)
		{
			for (const auto& map : m_Relief)
			{
				stream.WriteRaw<uint32_t>(uint32_t(map.size()));
				if (!map.empty())
					stream.WriteData(reinterpret_cast<const char*>(map.data()), map.size());
			}
		}
		stream.WriteData(reinterpret_cast<const char*>(m_Heights.data()), m_Heights.size() * sizeof(uint16_t));
		stream.WriteData(reinterpret_cast<const char*>(m_Weights.data()), m_Weights.size() * sizeof(uint32_t));
	}

	bool Terrain::Deserialize(StreamReader& stream, uint64_t size)
	{
		FinishPlanting();
		constexpr uint64_t headerBytes = 5 * sizeof(uint32_t);
		constexpr uint64_t layerFloatBytes = 5 * sizeof(float);
		uint32_t magic = 0, version = 0, resolution = 0;
		float terrainSize = 0.0f, maxHeight = 0.0f;
		if (size < headerBytes)
			return false;
		stream.ReadRaw(magic);
		stream.ReadRaw(version);
		stream.ReadRaw(resolution);
		stream.ReadRaw(terrainSize);
		stream.ReadRaw(maxHeight);
		if (magic != k_Magic || (version < 1 || version > k_Version) || resolution < ChunkQuads + 1 || resolution > MaxResolution
			|| RoundResolution(resolution) != resolution || !(terrainSize >= 16.0f && terrainSize <= 16384.0f)
			|| !(maxHeight >= 1.0f && maxHeight <= 8000.0f))
			return false;
		const size_t samples = (size_t)resolution * resolution;
		uint64_t remaining = size - headerBytes;
		std::array<TerrainLayer, LayerCount> layers;
		for (TerrainLayer& layer : layers)
		{
			if (!ReadReference(stream, remaining, layer.Albedo) || !ReadReference(stream, remaining, layer.Normal)
				|| (version >= 2 && !ReadReference(stream, remaining, layer.SurfaceMap)) || remaining < layerFloatBytes)
				return false;
			remaining -= layerFloatBytes;
			stream.ReadRaw(layer.Tint);
			stream.ReadRaw(layer.Roughness);
			stream.ReadRaw(layer.TileSize);
		}
		decltype(m_Relief) relief;
		if (version >= 3)
		{
			for (auto& map : relief)
			{
				if (remaining < sizeof(uint32_t))
					return false;
				uint32_t count = 0;
				stream.ReadRaw(count);
				remaining -= sizeof(uint32_t);
				if (!count)
					continue;
				if (count != ReliefSide * ReliefSide || count > remaining)
					return false;
				map.resize(count);
				if (!stream.ReadData(reinterpret_cast<char*>(map.data()), count))
					return false;
				remaining -= count;
			}
		}
		if (remaining != samples * (sizeof(uint16_t) + sizeof(uint32_t)))
			return false;
		std::vector<uint16_t> heights(samples);
		std::vector<uint32_t> weights(samples);
		if (!stream.ReadData(reinterpret_cast<char*>(heights.data()), samples * sizeof(uint16_t))
			|| !stream.ReadData(reinterpret_cast<char*>(weights.data()), samples * sizeof(uint32_t)))
			return false;

		ReleaseRenderData();
		m_Resolution = resolution;
		m_Size = terrainSize;
		m_MaxHeight = maxHeight;
		m_Layers = layers;
		m_Relief = std::move(relief);
		m_ReliefDirty = true;
		m_Heights = std::move(heights);
		m_Weights = std::move(weights);
		m_Dirty = false;
		m_HeightRevision++;
		return true;
	}


	std::pair<Ref<Terrain>, std::shared_ptr<const WorldMap>> BuildGeneratedTerrain(uint32_t seed, const std::function<float(float, float, float)>& shape, const WorldTuning& tuning)
	{
		auto map = std::make_shared<const WorldMap>(GenerateWorldMap(seed, 1281, 10000.0f, 30, shape, tuning));
		Ref<Terrain> world = Ref<Terrain>::Create(2049u, 10000.0f, 6000.0f);
		world->ImportWorldMap(*map);
		world->SetSourceWorld(map);
		return { world, map };
	}

}

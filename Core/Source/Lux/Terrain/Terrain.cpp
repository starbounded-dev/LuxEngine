// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "Terrain.h"

#include "Lux/Asset/AssetReference.h"
#include "Lux/Asset/TextureImporter.h"
#include "Lux/Serialization/StreamReader.h"
#include "Lux/Serialization/StreamWriter.h"

#include <glm/gtc/packing.hpp>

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
		: m_Resolution(RoundResolution(resolution)), m_Size(std::clamp(size, 16.0f, 8192.0f)), m_MaxHeight(std::clamp(maxHeight, 1.0f, 4000.0f))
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
		if (m_ChunkDirty.empty())
			return;
		// A sample also sets the normals of its neighbours, and border samples belong to two chunks.
		const int32_t chunks = (int32_t)GetChunksPerSide();
		const glm::ivec2 first = glm::max((rect.Min - 2) / (int32_t)ChunkQuads, glm::ivec2(0));
		const glm::ivec2 last = glm::min((rect.Max + 1) / (int32_t)ChunkQuads, glm::ivec2(chunks - 1));
		for (int32_t z = first.y; z <= last.y; z++)
			for (int32_t x = first.x; x <= last.x; x++)
				m_ChunkDirty[(size_t)z * chunks + x] = 1;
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

	void Terrain::ApplyPatch(const TerrainPatch& patch)
	{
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
			|| RoundResolution(resolution) != resolution || !(terrainSize >= 16.0f && terrainSize <= 8192.0f)
			|| !(maxHeight >= 1.0f && maxHeight <= 4000.0f))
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

}

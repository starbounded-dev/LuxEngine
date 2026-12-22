// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Core/Hash.h"
#include "Lux/Renderer/SceneRenderer.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace Lux {

	inline constexpr size_t k_PathTraceLightElementsPerEntry = 5;

	struct PackedPathTraceLights final : RefCounted
	{
		explicit PackedPathTraceLights(std::vector<glm::vec4> rows, bool powerSampling, const PackedPathTraceLights* reusedSuffixSource = nullptr)
			: Rows(std::move(rows)), PowerSampling(powerSampling),
			ReusedSuffixSourceID(reusedSuffixSource ? reusedSuffixSource->ContentID : 0),
			UploadPrefixRows(reusedSuffixSource ? reusedSuffixSource->GetAnalyticRowCount() : 0),
			m_SuffixHash(reusedSuffixSource ? reusedSuffixSource->m_SuffixHash : std::nullopt)
		{
		}

		uint32_t GetLightCount() const { return static_cast<uint32_t>(Rows.size() / k_PathTraceLightElementsPerEntry); }

		std::span<const glm::vec4> GetMeshRows() const
		{
			const size_t aliasBase = GetLightCount() * size_t{4};
			if (aliasBase == 0)
				return {};
			const size_t firstMeshRow = GetAnalyticRowCount();
			return std::span(Rows).subspan(firstMeshRow, aliasBase - firstMeshRow);
		}

		// Scene submission only. Render commands read the immutable rows.
		void AddToSignature(WordHasher64& signature)
		{
			if (Rows.empty())
				return;
			if (!m_ContentHash)
			{
				// Fresh and reused tables use the same split from the packed layout.
				const size_t prefixRows = GetAnalyticRowCount();
				if (!m_SuffixHash)
				{
					WordHasher64 suffix;
					suffix.Add(Rows.data() + prefixRows, (Rows.size() - prefixRows) * sizeof(glm::vec4));
					m_SuffixHash = suffix.Get();
				}
				WordHasher64 hasher;
				hasher.Add(Rows.data(), prefixRows * sizeof(glm::vec4));
				hasher.AddValue(*m_SuffixHash);
				m_ContentHash = hasher.Get();
			}
			signature.AddValue(*m_ContentHash);
		}

		const std::vector<glm::vec4> Rows;
		const bool PowerSampling;
		const uint64_t ContentID = s_NextContentID.fetch_add(1, std::memory_order_relaxed);
		// The rows after UploadPrefixRows were copied from the identified table.
		const uint64_t ReusedSuffixSourceID;
		const size_t UploadPrefixRows;
	private:
		// The first alias row records the analytic prefix length.
		size_t GetAnalyticRowCount() const
		{
			const size_t aliasBase = GetLightCount() * size_t{4};
			return std::bit_cast<uint32_t>(Rows[aliasBase].z) * size_t{4};
		}

		inline static std::atomic<uint64_t> s_NextContentID{ 1 };
		std::optional<uint64_t> m_SuffixHash;
		std::optional<uint64_t> m_ContentHash;
	};

	class PathTraceLightBuffer final : public StorageBuffer
	{
	public:
		explicit PathTraceLightBuffer(const StorageBufferSpecification& spec)
			: StorageBuffer(256, spec)
		{
		}

		bool RT_Upload(RenderCommandBuffer& cb, const Ref<PackedPathTraceLights>& lights)
		{
			if (lights->Rows.empty() || m_RecordedLights == lights)
				return true;

			const size_t bytes = lights->Rows.size() * sizeof(glm::vec4);
			if (bytes > std::numeric_limits<uint32_t>::max())
			{
				LUX_CORE_ERROR_TAG("Renderer", "[RTLights] Light table exceeds the storage buffer size limit");
				return false;
			}
			if (GetSize() < bytes || !GetBuffer())
			{
				m_RecordedLights = nullptr;
				Resize(static_cast<uint32_t>(bytes));
			}
			size_t uploadBytes = bytes;
			if (m_RecordedLights && m_RecordedLights->Rows.size() == lights->Rows.size())
			{
				if (m_RecordedLights->ContentID == lights->ReusedSuffixSourceID)
					uploadBytes = lights->UploadPrefixRows * sizeof(glm::vec4);
				if (std::memcmp(m_RecordedLights->Rows.data(), lights->Rows.data(), uploadBytes) == 0)
				{
					m_RecordedLights = lights;
					return true;
				}
			}
			if (!cb.RT_WriteBuffer(GetBuffer(), lights->Rows.data(), uploadBytes))
			{
				LUX_CORE_ERROR_TAG("Renderer", "[RTLights] Failed to record the light table upload");
				return false;
			}

			m_RecordedLights = lights;
			return true;
		}
	private:
		// Render thread only. All writers share this snapshot and record on the graphics queue.
		Ref<PackedPathTraceLights> m_RecordedLights;
	};

	// Compare the inputs used by PackLights. Raster shadow metadata can vary independently.
	inline bool EqualAnalyticRayTracingLights(const LightEnvironment& previous, const LightEnvironment& current)
	{
		const auto sameFloat = [](float a, float b) { return std::bit_cast<uint32_t>(a) == std::bit_cast<uint32_t>(b); };
		const auto sameVec3 = [](const glm::vec3& a, const glm::vec3& b) { return std::memcmp(&a.x, &b.x, 3 * sizeof(float)) == 0; };
		const auto equalLights = [&](const auto& oldLights, const auto& newLights, auto sameShape)
		{
			return std::ranges::equal(oldLights, newLights, [&](const auto& a, const auto& b)
			{
				if (!(a.Intensity > 0.0f) && !(b.Intensity > 0.0f))
					return true;
				return sameFloat(a.Intensity, b.Intensity) && sameVec3(a.Radiance, b.Radiance) && sameShape(a, b);
			});
		};

		return equalLights(previous.DirectionalLights, current.DirectionalLights, [&](const DirectionalLight& a, const DirectionalLight& b)
		{
			return sameVec3(a.Direction, b.Direction);
		}) && equalLights(previous.PointLights, current.PointLights, [&](const PointLight& a, const PointLight& b)
		{
			return sameVec3(a.Position, b.Position) && sameFloat(a.Radius, b.Radius);
		}) && equalLights(previous.SpotLights, current.SpotLights, [&](const SpotLight& a, const SpotLight& b)
		{
			return sameVec3(a.Position, b.Position) && sameVec3(a.Direction, b.Direction) &&
				sameFloat(a.Range, b.Range) && sameFloat(a.Angle, b.Angle);
		}) && equalLights(previous.AreaLights, current.AreaLights, [&](const AreaLight& a, const AreaLight& b)
		{
			return a.Shape == b.Shape && sameFloat(a.Range, b.Range) && sameVec3(a.Position, b.Position) &&
				sameVec3(a.HalfRight, b.HalfRight) && sameVec3(a.HalfUp, b.HalfUp);
		});
	}

	inline std::array<glm::vec4, 2> PackMeshLight(const RayTracingScene::InstanceInput& input, uint32_t instanceIndex)
	{
		const Submesh& submesh = input.Source->GetSubmeshes()[input.Submesh];
		const glm::vec3 extent = submesh.BoundingBox.Max - submesh.BoundingBox.Min;
		const glm::vec3 scale(glm::length(glm::vec3(input.ObjectToWorld[0])), glm::length(glm::vec3(input.ObjectToWorld[1])),
			glm::length(glm::vec3(input.ObjectToWorld[2])));
		const glm::vec3 span = extent * scale;
		const float area = std::max(2.0f * (span.x * span.y + span.x * span.z + span.y * span.z), 1e-4f);
		return { glm::vec4(input.Emission, area),
			glm::vec4(std::bit_cast<float>(instanceIndex), std::bit_cast<float>(submesh.IndexCount / 3u), 0.0f, 0.0f) };
	}

	struct MeshLightRowMatch
	{
		std::span<const glm::vec4> Rows;
		std::optional<size_t> ChangedEmitter;
		bool Exact = false;
	};

	inline MeshLightRowMatch MatchMeshLightRows(const PackedPathTraceLights& packed,
		std::span<const RayTracingScene::InstanceInput> instances, std::span<const uint32_t> emitters,
		std::optional<size_t> lastChangedEmitter)
	{
		const auto meshRows = packed.GetMeshRows();
		const size_t previousMeshCount = meshRows.size() / 4;
		// Repeated animation can invalidate the same row each frame.
		if (lastChangedEmitter && *lastChangedEmitter < previousMeshCount && previousMeshCount == emitters.size())
		{
			const size_t ordinal = *lastChangedEmitter;
			const uint32_t instanceIndex = emitters[ordinal];
			const auto current = PackMeshLight(instances[instanceIndex], instanceIndex);
			if (std::memcmp(meshRows.data() + ordinal * 4 + 1, current.data(), current.size() * sizeof(glm::vec4)) != 0)
				return { {}, lastChangedEmitter, false };
		}

		const size_t candidates = std::min(previousMeshCount, emitters.size());
		size_t matched = 0;
		for (; matched < candidates; ++matched)
		{
			const uint32_t instanceIndex = emitters[matched];
			const auto current = PackMeshLight(instances[instanceIndex], instanceIndex);
			if (std::memcmp(meshRows.data() + matched * 4 + 1, current.data(), current.size() * sizeof(glm::vec4)) != 0)
				break;
		}
		return { meshRows.first(matched * 4), matched < candidates ? std::optional{matched} : std::nullopt,
			matched == emitters.size() && matched == previousMeshCount };
	}

	inline float GetPackedLightPower(const glm::vec4* rows)
	{
		// Expected irradiance at a reference distance of 4 m: directional lum, point / spot lum / d^2, area lum * area / d^2.
		auto luminance = [](const glm::vec4& v) { return 0.2126f * v.x + 0.7152f * v.y + 0.0722f * v.z; };
		constexpr float referenceDistance2 = 16.0f;
		const int type = static_cast<int>(rows[0].w + 0.5f);
		const float lum = std::max(luminance(rows[1]), 0.0f);
		float area = 1.0f;
		if (type == 7)
			area = rows[1].w;
		else if (type >= 3)
		{
			const glm::vec3 c = glm::vec3(rows[2]), d = glm::vec3(rows[3]);
			const float crossLength = glm::length(glm::cross(c, d));
			if (type == 3)
				area = 4.0f * crossLength;
			else if (type == 4)
				area = 3.14159265f * crossLength;
			else if (type == 5)
				area = 4.0f * 3.14159265f * glm::dot(c, c);
			else
				area = 4.0f * 3.14159265f * glm::length(c) * glm::length(d);
		}
		const float power = type == 0 ? lum : lum * area / referenceDistance2;
		return std::max(power, 0.0f);
	}

	// Four consecutive vec4 per light, followed by one alias-table vec4 per light:
	//   directional: A = (toward light, 0)  B = (radiance * intensity)
	//   point:       A = (position, 1)      B = (radiance * intensity, range)
	//   spot:        A = (position, 2)      B = (radiance * intensity, range)   C = (direction, cos half angle)
	//   area:        A = (centre, 3 + shape: rect 3, disk 4, sphere 5, tube 6)        B = (radiance * intensity, range)   C = half right   D = half up
	//   mesh:        A.w = 7                B = (emissive radiance, approximate area)   C.xy = instance and triangle count (as bits)
	// Mesh emitter indices follow instance order so the table matches the TLAS emitter ordinals.
	// D.w stores the light's probability mass. In the alias table, x is the probability of keeping the selected
	// column and y is the alternative light index (as bits). powerSampling weights the choice by expected irradiance.
	inline Ref<PackedPathTraceLights> PackLights(const LightEnvironment& environment, bool powerSampling = true,
		std::span<const RayTracingScene::InstanceInput> meshInstances = {}, std::span<const uint32_t> meshEmitterIndices = {},
		std::span<const glm::vec4> matchingMeshRows = {}, const PackedPathTraceLights* matchingMeshTable = nullptr)
	{
		const auto enabled = [](const auto& light) { return light.Intensity > 0.0f; };
		const size_t analyticCount = std::ranges::count_if(environment.DirectionalLights, enabled)
			+ std::ranges::count_if(environment.PointLights, enabled)
			+ std::ranges::count_if(environment.SpotLights, enabled)
			+ std::ranges::count_if(environment.AreaLights, enabled);
		const size_t count = analyticCount + meshEmitterIndices.size();
		if (count == 0)
			return Ref<PackedPathTraceLights>::Create(std::vector<glm::vec4>{}, powerSampling);

		std::vector<glm::vec4> packed(count * k_PathTraceLightElementsPerEntry);
		glm::vec4* entry = packed.data();
		auto add = [&](const glm::vec4& a, const glm::vec4& b, const glm::vec4& c, const glm::vec4& d)
		{
			entry[0] = a;
			entry[1] = b;
			entry[2] = c;
			entry[3] = d;
			entry += 4;
		};

		if (analyticCount != 0)
		{
			for (const DirectionalLight& light : environment.DirectionalLights)
			{
				if (light.Intensity > 0.0f)
					add(glm::vec4(glm::normalize(light.Direction), 0.0f), glm::vec4(light.Radiance * light.Intensity, 0.0f), glm::vec4(0.0f), glm::vec4(0.0f));
			}
			for (const PointLight& light : environment.PointLights)
			{
				if (light.Intensity > 0.0f)
					add(glm::vec4(light.Position, 1.0f), glm::vec4(light.Radiance * light.Intensity, light.Radius), glm::vec4(0.0f), glm::vec4(0.0f));
			}
			for (const SpotLight& light : environment.SpotLights)
			{
				if (light.Intensity > 0.0f)
					add(glm::vec4(light.Position, 2.0f), glm::vec4(light.Radiance * light.Intensity, light.Range),
						glm::vec4(glm::normalize(light.Direction), std::cos(glm::radians(light.Angle))), glm::vec4(0.0f));
			}
			for (const AreaLight& light : environment.AreaLights)
			{
				// Type code 3 + shape (rect 3, disk 4, sphere 5, tube 6); the half vectors mean what AreaLight documents.
				if (light.Intensity > 0.0f)
					add(glm::vec4(light.Position, 3.0f + static_cast<float>(light.Shape)), glm::vec4(light.Radiance * light.Intensity, light.Range), glm::vec4(light.HalfRight, 0.0f), glm::vec4(light.HalfUp, 0.0f));
			}
		}

		const uint32_t firstMeshLight = static_cast<uint32_t>(analyticCount);
		// The alias builder below overwrites the copied rows' old probability masses.
		if (!matchingMeshRows.empty())
		{
			std::memcpy(entry, matchingMeshRows.data(), matchingMeshRows.size_bytes());
			entry += matchingMeshRows.size();
		}
		for (const uint32_t instanceIndex : meshEmitterIndices.subspan(matchingMeshRows.size() / 4))
		{
			const auto [radianceAndArea, instanceAndTriangles] = PackMeshLight(meshInstances[instanceIndex], instanceIndex);
			add(glm::vec4(0.0f, 0.0f, 0.0f, 7.0f), radianceAndArea, instanceAndTriangles, glm::vec4(0.0f));
		}

		const size_t aliasBase = count * 4;
		// Mesh rows already carry their old PMFs. A change to position or direction can
		// leave every sampling weight intact, in which case the alias rows still apply.
		if (matchingMeshTable && matchingMeshTable->PowerSampling == powerSampling && matchingMeshTable->GetLightCount() == count)
		{
			const auto& previous = matchingMeshTable->Rows;
			size_t i = powerSampling ? 0 : analyticCount;
			for (; i < analyticCount; ++i)
			{
				if (std::bit_cast<uint32_t>(GetPackedLightPower(packed.data() + 4 * i)) !=
					std::bit_cast<uint32_t>(GetPackedLightPower(previous.data() + 4 * i)))
					break;
			}
			if (i == analyticCount)
			{
				for (size_t analytic = 0; analytic < analyticCount; ++analytic)
					packed[4 * analytic + 3].w = previous[4 * analytic + 3].w;
				std::memcpy(packed.data() + aliasBase, previous.data() + aliasBase, count * sizeof(glm::vec4));
				return Ref<PackedPathTraceLights>::Create(std::move(packed), powerSampling, matchingMeshTable);
			}
		}

		if (!powerSampling)
		{
			const float pmf = static_cast<float>(1.0 / static_cast<double>(count));
			for (uint32_t i = 0; i < count; i++)
			{
				packed[4 * i + 3].w = pmf;
				packed[aliasBase + i] = glm::vec4(1.0f, std::bit_cast<float>(i), 0.0f, 0.0f);
			}
			packed[aliasBase].z = std::bit_cast<float>(firstMeshLight);
			return Ref<PackedPathTraceLights>::Create(std::move(packed), powerSampling);
		}

		constexpr size_t stackLightCount = 32;
		struct AliasScratch
		{
			double Weight;
			uint32_t Pending;
		};
		AliasScratch stackScratch[stackLightCount];
		const auto heapScratch = count > stackLightCount ? std::make_unique_for_overwrite<AliasScratch[]>(count) : Scope<AliasScratch[]>{};
		AliasScratch* const scratch = heapScratch ? heapScratch.get() : stackScratch;
		double total = 0.0;
		for (size_t i = 0; i < count; i++)
		{
			scratch[i].Weight = GetPackedLightPower(packed.data() + 4 * i);
			total += scratch[i].Weight;
		}
		if (count == 1)
		{
			const double pmf = total > 0.0 ? 0.9 * scratch[0].Weight / total + 0.1 : 1.0;
			packed[3].w = static_cast<float>(pmf);
			packed[aliasBase] = glm::vec4(1.0f, 0.0f, std::bit_cast<float>(firstMeshLight), 0.0f);
			return Ref<PackedPathTraceLights>::Create(std::move(packed), powerSampling);
		}

		// The uniform component preserves a nonzero probability for every light. Build the
		// alias table in linear time so every shader can sample in constant time.
		// Each pending slot belongs to one stack, so both stacks can share count entries.
		size_t underfullEnd = 0;
		size_t overfullBegin = count;
		auto pushPending = [&](uint32_t slot)
		{
			if (scratch[slot].Weight < 1.0)
				scratch[underfullEnd++].Pending = slot;
			else
				scratch[--overfullBegin].Pending = slot;
		};
		const double uniform = 1.0 / static_cast<double>(count);
		for (uint32_t i = 0; i < count; i++)
		{
			const double pmf = total > 0.0 ? 0.9 * scratch[i].Weight / total + 0.1 * uniform : uniform;
			packed[4 * i + 3].w = static_cast<float>(pmf);
			packed[aliasBase + i] = glm::vec4(1.0f, std::bit_cast<float>(i), 0.0f, 0.0f);
			scratch[i].Weight = pmf * static_cast<double>(count);
			pushPending(i);
		}
		while (underfullEnd != 0 && overfullBegin != count)
		{
			const uint32_t slot = scratch[--underfullEnd].Pending;
			const uint32_t replacement = scratch[overfullBegin++].Pending;
			packed[aliasBase + slot].x = static_cast<float>(std::clamp(scratch[slot].Weight, 0.0, 1.0));
			packed[aliasBase + slot].y = std::bit_cast<float>(replacement);
			scratch[replacement].Weight -= 1.0 - scratch[slot].Weight;
			pushPending(replacement);
		}
		packed[aliasBase].z = std::bit_cast<float>(firstMeshLight);
		return Ref<PackedPathTraceLights>::Create(std::move(packed), powerSampling);
	}

	template<typename Push>
	inline void ApplyPathTraceEnvironment(Push& push, const PathTraceEnvParams& environment)
	{
		push.Counts.y |= environment.Flags;
		push.SkyRadiance.a = environment.Intensity;
		push.GroundRadiance.a = environment.Rotation;
		push.Medium = environment.FogMedium;
		push.MediumAlbedo = environment.FogAlbedo;
		push.MediumCenter = environment.FogCenter;
	}

}

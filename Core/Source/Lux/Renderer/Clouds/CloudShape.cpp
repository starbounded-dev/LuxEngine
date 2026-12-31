// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

// Cumulus from soft spheres, after Jiménez de Parga & Gómez Palomo, Symmetry 2018, 10(4), 125.

#include "lpch.h"
#include "CloudTypes.h"

#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <random>

namespace Lux {

	std::vector<CloudEllipsoid> GenerateCloudShape(const CloudShapeParams& params)
	{
		// std distributions differ between standard libraries; only the engine itself is specified.
		std::mt19937 random(params.Seed);
		const auto uniform = [&random]() { return static_cast<float>(random() >> 8) * (1.0f / 16777216.0f); };
		const auto gaussian = [&uniform]()
		{
			const float radius = std::sqrt(-2.0f * std::log(1.0f - uniform()));
			return radius * std::cos(glm::two_pi<float>() * uniform());
		};

		const glm::vec3 extents = glm::max(params.Extents, glm::vec3(0.1f));
		const float smallest = std::min({ extents.x, extents.y, extents.z });
		const uint32_t count = std::min(params.EllipsoidCount, MaxCloudEllipsoids);

		struct Sphere
		{
			glm::vec3 Position; // normalized, -1..1
			glm::vec3 Center;
			float Radius;
		};
		std::vector<Sphere> spheres;
		spheres.reserve(count);
		for (uint32_t i = 0; i < count; i++)
		{
			Sphere sphere;
			sphere.Position.x = std::clamp(gaussian() * 0.4f, -1.0f, 1.0f);
			sphere.Position.y = std::clamp(gaussian() * 0.4f, -1.0f, 1.0f);
			sphere.Position.z = std::clamp(gaussian() * 0.4f, -1.0f, 1.0f);
			const float distance = std::min(glm::length(sphere.Position), 1.0f);
			sphere.Radius = std::min(smallest * glm::mix(0.6f, 0.25f, distance) * glm::mix(0.8f, 1.2f, uniform()), smallest);

			const glm::vec3 room = extents - glm::vec3(sphere.Radius);
			sphere.Center = sphere.Position * room;
			// Flat bottom: everything in the lower half rests on the base, the rest rises from it.
			sphere.Center.y = -extents.y + sphere.Radius + std::max(sphere.Position.y, 0.0f) * 2.0f * room.y;
			spheres.push_back(sphere);
		}

		std::stable_sort(spheres.begin(), spheres.end(), [](const Sphere& a, const Sphere& b) { return a.Radius > b.Radius; });

		std::vector<CloudEllipsoid> result;
		std::vector<Sphere> kept;
		for (Sphere sphere : spheres)
		{
			// The Gaussian's outliers would float free: pull them in until they merge with a neighbour. Those
			// already kept are at least as large, so the sphere stays inside the bounds.
			const Sphere* nearest = nullptr;
			float gap = std::numeric_limits<float>::max();
			for (const Sphere& other : kept)
			{
				const float outside = glm::distance(sphere.Center, other.Center) - 0.7f * (sphere.Radius + other.Radius);
				if (outside < gap)
				{
					gap = outside;
					nearest = &other;
				}
			}
			if (nearest && gap > 0.0f)
				sphere.Center += glm::normalize(nearest->Center - sphere.Center) * gap;

			const bool buried = std::any_of(kept.begin(), kept.end(), [&sphere](const Sphere& other)
			{
				return glm::distance(sphere.Center, other.Center) + sphere.Radius <= other.Radius;
			});
			// The three largest stay, so dropping the core cannot hollow the cloud out.
			if (buried || (params.DropCoreEllipsoids && kept.size() >= 3 && glm::length(sphere.Position) < 0.35f))
				continue;
			kept.push_back(sphere);
			result.push_back({ sphere.Center, glm::vec3(sphere.Radius) });
		}
		return result;
	}

}

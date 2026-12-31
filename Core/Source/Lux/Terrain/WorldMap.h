// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include <glm/glm.hpp>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace Lux {

	// One of the biggest lakes: its bounding box in metres from the map's corner, and its surface height.
	struct WorldLake
	{
		float MinX = 0.0f, MinZ = 0.0f, MaxX = 0.0f, MaxZ = 0.0f, Level = 0.0f;
		uint32_t Samples = 0;
	};

	// A road's centre line in metres from the map's corner, y the height of its surface.
	struct WorldRoad
	{
		std::vector<glm::vec3> Points;
		float Width = 6.0f; // highways are wider
		std::vector<std::pair<uint32_t, uint32_t>> Tunnels; // first and last point of each stretch under a hill
	};

	// A level passage into a hillside: its floor's centre line, from the mouth inwards.
	struct WorldCave
	{
		std::vector<glm::vec3> Points;
		static constexpr float HalfWidth = 5.0f, Height = 7.0f;

		// How many times wider the passage is at point `i` of `count`: a long cave opens into a chamber two
		// thirds of the way in. The roof rises by HighAt of it.
		static float WideAt(size_t i, size_t count)
		{
			if (count < 24)
				return 1.0f;
			const float away = glm::abs(float(i) - float(count * 2 / 3)) / 7.0f;
			return away < 1.0f ? 1.0f + 1.6f * (1.0f - away * away) : 1.0f;
		}
		static float HighAt(float wide) { return 1.0f + 0.6f * (wide - 1.0f); }
	};

	// A river in a shallow bed it cut, from high up down to a lake or the edge. Its points are in metres
	// from the map's corner, y the water's surface, which never rises on the way down.
	struct WorldRiver
	{
		std::vector<glm::vec3> Points;
		std::vector<float> Widths;          // metres across at each point, never narrower downstream
		static constexpr float Width = 18.0f; // the width of a river entity; its points scale it
	};

	// Is `at` within `beside` metres of the river piece from `a` to `b`, and less than `above` over its surface?
	inline bool InRiverPiece(const glm::vec3& a, const glm::vec3& b, float half, const glm::vec3& at, float beside, float above)
	{
		const glm::vec2 from(a.x, a.z), along = glm::vec2(b.x, b.z) - from, p(at.x, at.z);
		const float t = glm::clamp(glm::dot(p - from, along) / glm::max(glm::dot(along, along), 1.0e-4f), 0.0f, 1.0f);
		return glm::length(p - from - along * t) < half + beside && at.y < glm::mix(a.y, b.y, t) + above;
	}

	// What can be changed about a world besides its seed.
	struct WorldTuning
	{
		float Age = 0.5f;          // 0: young, high sharp peaks and steep faces; 1: worn down to gentle hills
		uint32_t MountainSeed = 0; // keeps the mountains of this seed while the rest follows the world's; 0: none
		uint32_t LandSeed = 0;     // the same for the low land and its hills
		bool Sea = false;          // one side of the world is a coast
		bool RealLand = false;     // the ground is made of measured mountain ranges instead of noise (see WorldQuilt.cpp)
		std::string HeightMap;     // a 16-bit grey picture, relative to the assets, that gives the ground's shape
		float HeightMapTop = 3000.0f; // metres that its white stands for
		bool operator==(const WorldTuning&) const = default;
	};

	// Where a river drops over a step, in metres from the map's corner, y the water's surface.
	struct WorldFall
	{
		glm::vec3 Top, Bottom;
		float Width = 0.0f;
	};

	// The coarse map of a whole generated world. Row-major, Resolution samples per side.
	struct WorldMap
	{
		uint32_t Resolution = 0;
		uint32_t Seed = 0;
		float Size = 0.0f;                // metres per side
		std::vector<float> Heights;       // ground, metres
		std::vector<float> Water;         // water surface: equals the ground where it is dry, higher in lakes
		std::vector<float> Drainage;      // samples whose water passes through this one, itself included
		std::vector<WorldLake> Lakes;     // the largest first, at most MaxLakes
		std::vector<uint8_t> LakeOf;      // 1 + index into Lakes, RiverSample under a river, 0 elsewhere
		std::vector<WorldRiver> Rivers;   // at most MaxRivers

		std::vector<WorldRoad> Roads;
		std::vector<uint8_t> RoadAt;      // 1 on and right beside a road
		static constexpr float TrailWidth = 2.0f; // roads this narrow are foot trails: they follow the ground

		std::vector<uint8_t> Rubble;      // 1 where a landslide left broken rock
		std::vector<WorldFall> Falls;
		std::vector<glm::vec3> Landmarks; // rock towers seen from far off, metres from the map's corner, y their tops

		std::vector<WorldCave> Caves;

		static constexpr uint32_t MaxCaves = 6;
		// The renderer draws 32 water bodies of 96 straight pieces together: a lake is one, a river one per bend.
		static constexpr float MinLakeArea = 60000.0f; // square metres; smaller hollows are level, dry ground
		static constexpr uint32_t MaxLakes = 24, MaxRivers = 3, MaxRiverPoints = 20;
		static constexpr uint8_t RiverSample = 255;
	};

	// 1281 x 1281 heights in metres over 10 km, pieced together from real ground by the seed. Empty when the source
	// files under Resources/Terrain/Exemplars are not there.
	std::vector<float> QuiltRealLand(uint32_t seed);

	// Lays roads between level places and shapes the ground under them. GenerateWorldMap calls it.
	void BuildWorldRoads(WorldMap& map);

	// Chooses hillsides with caves. GenerateWorldMap calls it.
	void BuildWorldCaves(WorldMap& map);

	// `recipe`, from TerrainRecipe::Compile, reshapes the ground before erosion.
	// The same arguments give the same map on the same build. Resolution is at least 3.
	WorldMap GenerateWorldMap(uint32_t seed, uint32_t resolution = 1281, float size = 10000.0f, uint32_t erosionSteps = 30,
		const std::function<float(float x, float z, float height)>& recipe = {}, const WorldTuning& tuning = {});

	// What to look for in a seed.
	enum class WorldWish { LakeUnderMountain = 0, BigLake, ManyLakes, HighSummit };
	bool GrantsWish(const WorldMap& map, WorldWish wish);
	// The first of up to 40 seeds from `from` whose world grants the wish, from rough maps of each (about a
	// second apiece); 0 when none does.
	uint32_t FindWorldSeed(uint32_t from, WorldWish wish, const WorldTuning& tuning = {});

	// Why the ground at `x`, `z` (metres from the map's centre) looks as it does, in plain sentences.
	std::string DescribeSpot(const WorldMap& map, float x, float z, const WorldTuning& tuning = {});

}

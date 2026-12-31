// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

// Trees grown from a few geometric parameters and a seed, after Weber and Penn, "Creation and Rendering of
// Realistic Trees" (SIGGRAPH 1995). Parameter names are the paper's; "n" parameters are one per level.
#pragma once

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <vector>

namespace Lux {

	struct TreeLevel
	{
		float DownAngle = 45.0f, DownAngleV = 0.0f; // from the parent; negative V varies it with the height
		float Rotate = 140.0f, RotateV = 0.0f;      // around the parent; negative: alternate sides, in a plane
		float Branches = 0.0f;                      // most children of this level on one parent
		float Length = 0.5f, LengthV = 0.0f;        // share of the parent's length
		float Taper = 1.0f;                         // 0 cylinder, 1 cone, 2 rounded end, 3 string of beads
		float SegSplits = 0.0f;                     // new clones per segment
		float SplitAngle = 0.0f, SplitAngleV = 0.0f;
		int32_t CurveRes = 3;                       // segments
		float Curve = 0.0f, CurveBack = 0.0f, CurveV = 0.0f;
		float BranchStart = 0.0f;                   // share of this stem before the first side branches
	};

	struct TreeParameters
	{
		int32_t Shape = 0;       // 0 conical .. 7 tend flame, 8 the pruning envelope
		float BaseSize = 0.2f;   // bare share at the foot
		float Scale = 10.0f, ScaleV = 0.0f; // metres
		int32_t Levels = 3;      // stem levels, 1 to 4
		float Ratio = 0.015f, RatioPower = 1.2f;
		int32_t Lobes = 0;
		float LobeDepth = 0.0f;
		float Flare = 0.6f;
		float Scale0 = 1.0f, Scale0V = 0.0f; // extra trunk thickness
		int32_t BaseSplits = 0;
		float Leaves = 25.0f;    // per parent; negative: a fan at its end
		float LeafScale = 0.17f, LeafScaleX = 1.0f; // length in metres, width over length
		float LeafBend = 0.3f;   // how far leaves turn to the light, 0 to 1
		int32_t FlatSprays = 0;  // 1: drooping conifer sprays, 2: a spreading broad crown
		float LeafStart = 0.0f;       // share of a leafy stem left bare, so crowns keep open insides
		int32_t HangingStrands = 0;   // 1: each card is a long strand hanging straight down, as a weeping willow's
		int32_t LeafAtlas = 1;       // number of cells along each side of the leaf picture
		float BladeLength = 0.0f, BladeWidth = 0.0f; // individual leaves at shoot tips, in metres. Reserve the last atlas cell when present
		int32_t Fallen = 0;          // 1: the grown tree is laid on its side
		float AttractionUp = 0.0f;
		float PruneRatio = 0.0f;
		float PruneWidth = 0.5f, PruneWidthPeak = 0.5f, PrunePowerLow = 0.5f, PrunePowerHigh = 0.5f;
		std::array<TreeLevel, 4> Level;
		std::array<float, 8> Shade{}; // neighbouring crowns in local azimuth sectors
	};

	enum class TreeSpecies : uint8_t { QuakingAspen = 0, BlackTupelo, WeepingWillow, CaliforniaOak, Spruce, Count };

	// The first four are the paper's appendix. The spruce is ours.
	TreeParameters GetTreePreset(TreeSpecies species);

	// Dead: no leaves, few crooked limbs. Fallen: a dead trunk with stubs, lying on the ground.
	enum class TreeCondition : uint8_t { Living, Dead, Fallen, Count };

	// The preset at an age (0 a sapling, 0.5 the preset's grown tree, 1 old and gnarled) and in a condition.
	TreeParameters GetTreeParameters(TreeSpecies species, float age, TreeCondition condition);
	// One individual of a kind: its own height, girth, crown, branches and leafage, drawn from the seed.
	TreeParameters VaryTreeParameters(TreeParameters parameters, uint32_t seed);
	const char* TreeSpeciesName(TreeSpecies species);

	struct TreeVertex
	{
		glm::vec3 Position, Normal, Tangent;
		glm::vec2 Texcoord;
		float Light = 1.0f;
	};

	struct TreeGeometry
	{
		std::vector<TreeVertex> Vertices;
		std::vector<uint32_t> Indices;
	};

	struct TreeMesh
	{
		TreeGeometry Bark, Leaves;
		uint32_t LeafCount = 0;
		std::array<uint32_t, 4> StemCount{}; // by level, clones included
		float Height = 0.0f;
	};

	struct TreeBuildSettings
	{
		float Quality = 1.0f;        // below 1: fewer, larger leaves (the paper's quality factor)
		int32_t MaxStemLevel = 3;    // deepest stem level drawn as a tube; the leaves stay where they are
		float SideScale = 1.0f;      // scales the number of sides round a stem
		bool TwoSidedLeaves = true;  // back faces as triangles of their own
		int32_t LeafPlanes = 2;      // crossed cards per leaf, so a tuft has volume from every side
		float MaxCardGrowth = 0.0f;  // cap on how far a leaf card may grow past LeafScale as Quality falls (0: uncapped)
		float ThinInterior = 0.0f;   // 0..1: share of crown-interior leaves dropped at this Quality (Cook et al.)
		float LeafCountScale = 1.0f; // extra leaf-count multiplier on top of the automatic coverage compensation (see GenerateTree)
	};

	// Y up, metres, foot of the trunk at the origin. The same parameters, seed and settings give the same tree,
	// and settings never change the tree's shape.
	TreeMesh GenerateTree(const TreeParameters& parameters, uint32_t seed, const TreeBuildSettings& settings = {});

	// The paper's ShapeRatio. 8 is the pruning envelope.
	float TreeShapeRatio(const TreeParameters& parameters, int32_t shape, float ratio);

}

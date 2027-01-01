// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

// Headless checks of the tree generator (Core/Source/Lux/Tree). Run with run_tree_checks.py.
#include "Lux/Tree/TreeGenerator.h"

#include <set>
#include <cmath>
#include <cstdio>
#include <cstring>

using namespace Lux;

bool g_ApplicationRunning = false; // the engine expects the app to define it

static int s_Failed = 0;

static void Check(bool ok, const char* what)
{
	if (!ok)
	{
		std::printf("FAILED: %s\n", what);
		s_Failed++;
	}
}

static bool Same(const TreeGeometry& a, const TreeGeometry& b)
{
	return a.Indices == b.Indices && a.Vertices.size() == b.Vertices.size()
		&& std::memcmp(a.Vertices.data(), b.Vertices.data(), a.Vertices.size() * sizeof(TreeVertex)) == 0;
}

static bool Sound(const TreeGeometry& geometry)
{
	for (const TreeVertex& v : geometry.Vertices)
	{
		for (const glm::vec3& value : { v.Position, v.Normal, v.Tangent })
		{
			if (!std::isfinite(value.x) || !std::isfinite(value.y) || !std::isfinite(value.z))
				return false;
		}
	}
	for (uint32_t index : geometry.Indices)
	{
		if (index >= geometry.Vertices.size())
			return false;
	}
	return geometry.Indices.size() % 3 == 0;
}

int main()
{
	for (int s = 0; s < (int)TreeSpecies::Count; s++)
	{
		const TreeSpecies species = (TreeSpecies)s;
		const TreeParameters parameters = GetTreePreset(species);
		for (uint32_t seed = 1; seed <= 8; seed++)
		{
			const TreeMesh tree = GenerateTree(parameters, seed);
			Check(Sound(tree.Bark) && Sound(tree.Leaves), "finite vertices and valid indices");
			Check(tree.LeafCount > 500, "a tree has leaves");
			Check(tree.Height > parameters.Scale * 0.2f && tree.Height < (parameters.Scale + parameters.ScaleV) * 1.6f, "height near the species' scale");
			if (seed == 1)
			{
				std::printf("%-16s %5.1f m  %6zu bark tris  %6zu leaf tris  %6u leaves  stems %u %u %u %u\n", TreeSpeciesName(species), tree.Height,
					tree.Bark.Indices.size() / 3, tree.Leaves.Indices.size() / 3, tree.LeafCount, tree.StemCount[0], tree.StemCount[1], tree.StemCount[2], tree.StemCount[3]);
			}
		}

		const TreeMesh a = GenerateTree(parameters, 5), b = GenerateTree(parameters, 5), c = GenerateTree(parameters, 6);
		Check(Same(a.Bark, b.Bark) && Same(a.Leaves, b.Leaves), "one seed, one tree");
		Check(!Same(a.Bark, c.Bark), "another seed, another tree");

		// Coarser settings keep the shape: the same stems, fewer leaves and triangles.
		TreeBuildSettings coarse;
		coarse.Quality = 0.1f;
		coarse.MaxStemLevel = 1;
		const TreeMesh far = GenerateTree(parameters, 5, coarse);
		Check(far.StemCount == a.StemCount, "quality does not reshape the tree");
		Check(far.LeafCount < a.LeafCount / 4 && far.Bark.Indices.size() < a.Bark.Indices.size(), "coarser is cheaper");
		Check(far.Height < a.Height * 1.1f, "coarser is no taller");
		TreeBuildSettings coarsest;
		coarsest.Quality = 0.025f;
		coarsest.MaxStemLevel = 1;
		coarsest.LeafPlanes = 1;
		const float top = GenerateTree(parameters, 5, coarsest).Height;
		Check(top < a.Height * 1.1f, "the farthest level is no taller");
	}

	// The paper's split counts: (SegSplits + 1) ^ (CurveRes - 1) stems from one.
	TreeParameters split = GetTreePreset(TreeSpecies::QuakingAspen);
	split.Levels = 1;
	split.Leaves = 0;
	split.Level[0].SegSplits = 1;
	split.Level[0].CurveRes = 3;
	Check(GenerateTree(split, 1).StemCount[0] == 4, "1 split per segment over 3 segments makes 4 stems");
	split.Level[0].SegSplits = 2;
	split.Level[0].CurveRes = 5;
	Check(GenerateTree(split, 1).StemCount[0] == 81, "2 splits per segment over 5 segments make 81 stems");

	// Attraction lifts, its negative droops.
	TreeParameters lift = GetTreePreset(TreeSpecies::QuakingAspen);
	lift.AttractionUp = 3;
	TreeParameters droop = lift;
	droop.AttractionUp = -3;
	auto meanHeight = [](const TreeMesh& tree)
	{
		double sum = 0.0;
		for (const TreeVertex& v : tree.Leaves.Vertices)
			sum += v.Position.y;
		return sum / tree.Leaves.Vertices.size();
	};
	Check(meanHeight(GenerateTree(lift, 2)) > meanHeight(GenerateTree(droop, 2)), "AttractionUp turns branches upwards");

	// The envelope of 4.6 rises from 0 at the foot to 1 at its peak and closes at the top.
	const TreeParameters willow = GetTreePreset(TreeSpecies::WeepingWillow);
	Check(TreeShapeRatio(willow, 8, -0.1f) == 0.0f && TreeShapeRatio(willow, 8, 1.1f) == 0.0f, "nothing outside the envelope");
	Check(std::abs(TreeShapeRatio(willow, 8, 1.0f - willow.PruneWidthPeak) - 1.0f) < 0.01f, "the envelope is widest at its peak");

	for (int s = 0; s < (int)TreeSpecies::Count; s++)
	{
		const TreeSpecies species = (TreeSpecies)s;
		const TreeMesh grown = GenerateTree(GetTreeParameters(species, 0.5f, TreeCondition::Living), 3);
		const TreeMesh young = GenerateTree(GetTreeParameters(species, 0.0f, TreeCondition::Living), 3);
		const TreeMesh old = GenerateTree(GetTreeParameters(species, 1.0f, TreeCondition::Living), 3);
		const TreeMesh dead = GenerateTree(GetTreeParameters(species, 0.5f, TreeCondition::Dead), 3);
		const TreeMesh fallen = GenerateTree(GetTreeParameters(species, 0.5f, TreeCondition::Fallen), 3);
		Check(young.Height < grown.Height * 0.7f && old.Height > grown.Height * 0.75f /* an old willow sags */, "age changes the size");
		Check(young.LeafCount > 50 && Sound(young.Leaves) && Sound(old.Bark), "a sapling and an old tree grow");
		Check(dead.LeafCount == 0 && !dead.Bark.Indices.empty() && Sound(dead.Bark), "a dead tree is bare wood");
		Check(fallen.LeafCount == 0 && Sound(fallen.Bark) && fallen.Height < grown.Height * 0.4f, "a fallen tree lies down");
	}

	// No two seeds of a species give the same individual, and none of them runs into the generator's caps.
	for (uint32_t species = 0; species < (uint32_t)TreeSpecies::Count; species++)
	{
		const TreeParameters kind = GetTreeParameters((TreeSpecies)species, 0.5f, TreeCondition::Living);
		std::set<float> heights;
		std::set<uint32_t> limbs, leaves;
		float shortest = 1.0e9f, tallest = 0.0f;
		bool capped = false;
		float sparsest = 1.0e9f;
		const TreeMesh plain = GenerateTree(kind, 7);
		const float usual = float(plain.LeafCount) / plain.StemCount[2]; // leaves per twig
		for (uint32_t seed = 1; seed <= 40; seed++)
		{
			const TreeMesh tree = GenerateTree(VaryTreeParameters(kind, seed * 2654435761u), seed * 2654435761u);
			heights.insert(tree.Height);
			limbs.insert(tree.StemCount[1] * 100000 + tree.StemCount[2]);
			leaves.insert(tree.LeafCount);
			shortest = std::min(shortest, tree.Height);
			tallest = std::max(tallest, tree.Height);
			sparsest = std::min(sparsest, float(tree.LeafCount) / tree.StemCount[2]);
			capped |= tree.LeafCount >= 100000 || tree.StemCount[2] >= 20000 || tree.LeafCount < 500;
		}
		std::printf("%-16s 40 seeds: %.1f to %.1f m, %zu limb counts, %zu leaf counts, sparsest %.1f leaves a twig, usually %.1f\n", TreeSpeciesName((TreeSpecies)species), shortest, tallest, limbs.size(), leaves.size(), sparsest, usual);
		Check(heights.size() == 40 && limbs.size() > 30 && leaves.size() > 30, "every seed is its own tree");
		Check(tallest > shortest * 1.3f && !capped && sparsest > usual * 0.7f, "they differ a lot, stay whole and none goes bare");
	}

	// Per-LOD report (far thinning): leaf-card area summed over the mesh, by settings.
	struct LodProbe { const char* Name; float Quality; float Cap; float Thin; float Count; int32_t Stems; int32_t Planes; };
	const LodProbe probes[] = { { "near", 1.0f, 0.0f, 0.0f, 1.0f, 3, 2 }, { "mid", 0.55f, 1.5f, 0.08f, 1.8f, 2, 2 },
		{ "far", 0.1f, 2.0f, 0.18f, 1.6f, 1, 2 }, { "farthest", 0.025f, 2.5f, 0.35f, 1.3f, 1, 2 } };
	for (int s = 0; s < (int)TreeSpecies::Count; s++)
	{
		const TreeParameters kind = GetTreeParameters((TreeSpecies)s, 0.5f, TreeCondition::Living);
		std::printf("%-16s coverage:", TreeSpeciesName((TreeSpecies)s));
		TreeParameters crowded = kind;
		crowded.Shade.fill(0.75f);
		const TreeMesh shaded = GenerateTree(crowded, 7);
		Check(shaded.LeafCount < GenerateTree(kind, 7).LeafCount && Sound(shaded.Leaves), "neighbours suppress growth");
		float nearArea = 0.0f;
		for (const LodProbe& probe : probes)
		{
			TreeBuildSettings settings;
			settings.Quality = probe.Quality; settings.MaxStemLevel = probe.Stems;
			settings.LeafPlanes = probe.Planes;
			settings.MaxCardGrowth = probe.Cap; settings.ThinInterior = probe.Thin; settings.LeafCountScale = probe.Count;
			const TreeMesh tree = GenerateTree(kind, 7, settings);
			float area = 0.0f;
			for (size_t i = 0; i + 2 < tree.Leaves.Indices.size(); i += 3)
			{
				const glm::vec3& a = tree.Leaves.Vertices[tree.Leaves.Indices[i]].Position;
				const glm::vec3& b = tree.Leaves.Vertices[tree.Leaves.Indices[i + 1]].Position;
				const glm::vec3& c = tree.Leaves.Vertices[tree.Leaves.Indices[i + 2]].Position;
				area += glm::length(glm::cross(b - a, c - a)) * 0.5f;
			}
			if (nearArea == 0.0f)
				nearArea = area;
			Check(area > 0.7f * nearArea && area < 1.32f * nearArea, "each level keeps crown area");
			float minLight = 1.0f, maxLight = 0.0f;
			for (const TreeVertex& vertex : tree.Leaves.Vertices)
			{
				minLight = glm::min(vertex.Light, minLight);
				maxLight = glm::max(vertex.Light, maxLight);
			}
			Check(minLight < 0.85f && maxLight > 0.95f, "crown shade has a dark core and a bright rim");
			std::printf(" %s=%.2f (%u leaves)", probe.Name, area / nearArea, tree.LeafCount);
		}
		std::printf("\n");
	}

	std::printf(s_Failed ? "%d checks FAILED\n" : "All tree checks passed\n", s_Failed);
	return s_Failed ? 1 : 0;
}

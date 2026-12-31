// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

// Turns a tree (TreeGenerator.h) into a mesh the renderer draws: bark and leaves as two submeshes with
// their own coarser levels, and pictures painted in code so a tree looks right with no asset at all.
#pragma once

#include "TreeGenerator.h"

#include "Lux/Asset/Asset.h"

#include <vector>

namespace Lux {

	struct TreeMeshDesc
	{
		TreeParameters Parameters;
		TreeSpecies Look = TreeSpecies::QuakingAspen; // which painted bark and leaf
		uint32_t Seed = 1;
		float Quality = 1.0f;
		float Age = 0.5f; // which trees may stand in for this one, with Look and the materials
		AssetHandle BarkMaterial = 0, LeafMaterial = 0; // 0: the painted ones

		uint64_t Hash() const;
	};

	namespace TreeMeshes {

		// The StaticMesh for each desc, built the first time it is asked for (in parallel). Every desc gets
		// its own shape while they fit in MemoryBudget; past it, a tree borrows a shape already grown of
		// its kind, and the log says so once. Main thread.
		std::vector<AssetHandle> Get(const std::vector<TreeMeshDesc>& descs);
		// Forget every built mesh (the asset manager they belong to is going away).
		void Clear();

	}

}

// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

// Turns a tree (TreeGenerator.h) into a mesh the renderer draws: bark and leaves as two submeshes with
// their own coarser levels, and pictures painted in code so a tree looks right with no asset at all.
#pragma once

#include "TreeGenerator.h"

#include "Lux/Asset/Asset.h"

namespace Lux {

	struct TreeMeshDesc
	{
		TreeParameters Parameters;
		TreeSpecies Look = TreeSpecies::QuakingAspen; // which painted bark and leaf
		uint32_t Seed = 1;
		float Quality = 1.0f;
		AssetHandle BarkMaterial = 0, LeafMaterial = 0; // 0: the painted ones

		uint64_t Hash() const;
	};

	namespace TreeMeshes {

		// The StaticMesh for `desc`, built the first time it is asked for. Main thread.
		AssetHandle Get(const TreeMeshDesc& desc);
		// Forget every built mesh (the asset manager they belong to is going away).
		void Clear();

	}

}

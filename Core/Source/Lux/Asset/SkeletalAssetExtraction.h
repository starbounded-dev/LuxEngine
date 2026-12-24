// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Animation/Animation.h"
#include "Lux/Asset/Asset.h"

#include <vector>

namespace Lux
{
	struct SkeletalExtractionResult
	{
		AssetHandle Skeleton = 0;
		std::vector<AssetHandle> Clips;
	};

	// Editor only. Reads the rigged model behind a MeshSource and bakes its skeleton and clips into
	// "<model>.lskel" and "<model>_<clip>.lanim" next to it, then registers them as assets. An exported
	// game reads these baked files, so it needs no Assimp. Running it again overwrites the files and
	// keeps their handles, so references to them stay valid. Returns false (and logs why) when the
	// handle is not a MeshSource, the file cannot be read, or the model has no skeleton.
	bool ExtractSkeletalAssets(AssetHandle meshSource, SkeletalExtractionResult& result);

	// Editor only. Sets a clip's events: writes them to the events file beside its model, which extraction bakes
	// from, then into the .lanim and the loaded clip. A clip whose model cannot be found keeps them in the
	// .lanim alone. Returns false (and logs why) when nothing could be written.
	bool SaveClipEvents(AssetHandle clip, std::vector<AnimationEvent> events);
}

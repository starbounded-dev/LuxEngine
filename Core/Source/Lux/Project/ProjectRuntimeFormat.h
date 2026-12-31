// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Asset/Asset.h"

#include <cstdint>

namespace Lux
{
	struct ProjectInfo
	{
		struct FileHeader
		{
			char Header[4] = { 'L', 'P', 'R', 'J' };
			// 37: the input actions close the file (36 is the simulation thread setting, on its own branch)
			// 36: the simulation thread setting closes the file, after the sorting layers
			// 34: merged draws, GPU animated culling and GPU picking close the scene-renderer block
			// 33: async cluster scheduling closes the scene-renderer block
			// 32: the sorting layers (ID and name, in draw order) close the file
			// 31: the paths of Sounds and Sound Banks (script lookups by path) close the file
			// 30: the native audio mixer (bounded YAML) closes the file
			// 29: the AO shadow tolerance is removed from the scene-renderer block
			// 28: FFT bloom glare kernel settings close the scene-renderer block
			// 27: GTAO visibility bitmask, thickness and noise passes close the scene-renderer block
			// 26: PCSS blocker/filter sample counts close the scene-renderer block
			// 25: bounded occlusion settings follow performance budgets
			// 24: fixed render width/height close the scene-renderer block
			// 23: bounded performance budgets follow accessibility settings
			// 22: bounded accessibility configuration follows dialogue settings
			// 21: dialogue table handle and bounded language follow the surface table
			// 20: project surface table asset handle follows the zone reverb mode
			// 19: zone reverb mode follows acoustic material overrides
			// 18: acoustic material overrides follow the bank manifest
			// 17: explicit AudioBankManifest follows the unchanged fixed ProjectInfo block
			// 16: GTAO slice/step sample counts
			// 15: removed all temporal settings (TAA, SMAA T2x, GTAO/SSR accumulation)
			// 38: custom render scale and upscale sharpness close the scene-renderer block (36: simulation thread, 37: input actions)
			// 39: the asset streaming budget closes the file
			// 40: the cloud quality values close the scene-renderer block
			// 41: the cloud draw and detail distances follow them
			// 42: clouds in reflections
			// 43: cloud sky light shading and reconstruction
			// 44: max draw distance, compact mesh indices and skinned LODs follow the cloud values
			// 47: LOD crossfade closes the scene-renderer block (45, 46 reserved)
			// 48: visibility MSAA sample count closes the scene-renderer block (45-47 reserved)
			uint32_t Version = 48;
		};

		struct Audio
		{
			double FileStreamingDurationThreshold = 1.0;
		};

		FileHeader HeaderData;
		AssetHandle StartScene = 0;
		Audio AudioInfo;
	};
}

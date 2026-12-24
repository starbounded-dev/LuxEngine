// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once
#include "Lux/Audio/AudioEventRef.h"
#include "Lux/Audio/Sound.h"

namespace Lux::ImGuiEx
{
	// A typed picker for Sound
	// assets on the native backend. Edits only that backend's field of the reference.
	bool SurfaceEventPicker(const char* label, AudioEventRef& reference, bool oneShot, bool mixed = false, bool require2D = false);
	// The rows of a Sound's 3D settings, inside a property grid; also an Audio Source's override. The
	// caller records undo.
	bool SoundSpatialProperties(SoundSpatialSettings& spatial);
}

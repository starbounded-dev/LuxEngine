// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "AudioWidgets.h"
#include "ImGuiEx.h"
#include "ImGuiUtilities.h"
#include "Lux/Asset/AssetManager.h"
#include "Lux/Audio/AudioEngine.h"
#include "Lux/Audio/Sound.h"
#include "Lux/Project/Project.h"
#include <imgui.h>
#include <algorithm>

namespace Lux::ImGuiEx
{
	namespace
	{
		// Each picker edits only its own backend's field, so choosing in one build never erases the
		// other build's assignment.
		std::string SoundName(AssetHandle handle)
		{
			auto* editor = dynamic_cast<EditorAssetManager*>(Project::GetAssetManager().Raw());
			const auto path = editor ? editor->GetMetadata(handle).FilePath : std::filesystem::path{};
			return path.empty() ? std::to_string(static_cast<uint64_t>(handle)) : path.stem().string();
		}

		Ref<Sound> LoadSound(AssetHandle handle)
		{
			return handle && AssetManager::IsAssetHandleValid(handle) && AssetManager::GetAssetType(handle) == AssetType::Sound
				? AssetManager::GetAsset<Sound>(handle) : nullptr;
		}

		bool SoundPicker(const char* label, AudioEventRef& reference, bool oneShot, bool mixed, bool require2D)
		{
			ScopedID id(label);
			bool changed = false;
			const auto fits = [&](const Sound& sound) { return sound.Loops() != oneShot && (!require2D || !sound.Spatial.Enabled); };
			const AssetHandle assigned = reference.Sound;
			const Ref<Sound> assignedSound = LoadSound(assigned);
			const std::string preview = mixed ? "Multiple values" : !assigned ? "None" : SoundName(assigned);
			if (ImGui::BeginCombo(label, preview.c_str()))
			{
				if (ImGui::Selectable("None", !assigned))
				{
					reference.Sound = 0;
					changed = true;
				}
				std::vector<std::pair<std::string, AssetHandle>> sounds;
				for (const auto handle : AssetManager::GetAllAssetsWithType<Sound>())
				{
					if (const auto sound = LoadSound(handle); sound && fits(*sound))
						sounds.emplace_back(SoundName(handle), handle);
				}
				std::sort(sounds.begin(), sounds.end());
				for (const auto& [name, handle] : sounds)
				{
					ScopedID soundID(handle);
					if (ImGui::Selectable(name.c_str(), handle == assigned))
					{
						reference.Sound = handle;
						changed = true;
					}
				}
				if (sounds.empty())
					ImGui::TextDisabled(oneShot ? "No one-shot sounds. Create one from an audio file in the Content Browser."
						: "No looping sounds. Create one, then set it to loop.");
				ImGui::EndCombo();
			}
			if (!changed && !mixed && assigned && (!assignedSound || !fits(*assignedSound)))
				ImGui::TextWrapped(oneShot ? "Assigned sound is unavailable or loops; this needs a one-shot sound."
					: "Assigned sound is unavailable or does not loop.");
			return changed;
		}
	}

	bool SoundSpatialProperties(SoundSpatialSettings& spatial)
	{
		static const char* s_AttenuationNames[] = { "None", "Inverse", "Linear" };
		const SoundSpatialSettings defaults;
		bool edited = Property("3D", spatial.Enabled, "Heard from its position: left or right, near or far. Off plays it in 2D, the same everywhere.", false);
		if (!spatial.Enabled)
			return edited;
		edited |= PropertyDropdown("Attenuation", s_AttenuationNames, static_cast<int32_t>(std::size(s_AttenuationNames)), spatial.Attenuation,
			"Inverse falls off like a real source; Linear reaches silence at the maximum distance.", false);
		edited |= Property("Min Distance", spatial.MinDistance, 0.1f, 0.01f, std::max(0.01f, spatial.MaxDistance), "Metres; full volume up to here. The inner sphere in the Scene View.", false, defaults.MinDistance);
		edited |= Property("Max Distance", spatial.MaxDistance, 0.1f, std::max(0.01f, spatial.MinDistance), 10000.0f, "Metres; attenuation stops here, and distance culling uses it. The outer sphere in the Scene View.", false, defaults.MaxDistance);
		edited |= Property("Rolloff", spatial.Rolloff, 0.01f, 0.0f, 10.0f, "How quickly it falls off; 1 is natural.", false, defaults.Rolloff);
		edited |= Property("Doppler", spatial.Doppler, 0.01f, 0.0f, 5.0f, "How much movement bends the pitch: higher coming closer, lower going away. 1 is natural, 0 is off.", false, defaults.Doppler);
		edited |= Property("Cone Inner Angle", spatial.ConeInnerAngle, 1.0f, 0.0f, 360.0f, "Degrees across, along the entity's forward (-Z): full volume inside. 360 sounds the same all around.", false, defaults.ConeInnerAngle);
		spatial.ConeOuterAngle = std::max(spatial.ConeOuterAngle, spatial.ConeInnerAngle);
		if (spatial.ConeInnerAngle < 360.0f)
		{
			edited |= Property("Cone Outer Angle", spatial.ConeOuterAngle, 1.0f, spatial.ConeInnerAngle, 360.0f, "Degrees across; the outer volume beyond it, a blend in between.", false, defaults.ConeOuterAngle);
			edited |= Property("Cone Outer Volume", spatial.ConeOuterVolume, 0.01f, 0.0f, 1.0f, "Volume behind and beside the cone.", false, defaults.ConeOuterVolume);
		}
		return edited;
	}

	bool SurfaceEventPicker(const char* label, AudioEventRef& reference, bool oneShot, bool mixed, bool require2D)
	{
		return SoundPicker(label, reference, oneShot, mixed, require2D);
	}
}

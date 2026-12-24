// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "AudioSourcePlayback.h"
#include "AudioEngine.h"
#include "Lux/Asset/AssetManager.h"
#include "Lux/Scene/Components.h"
#include <cmath>
namespace Lux
{
	namespace
	{
		bool Parameter(const std::string& guid, const std::string& name, AudioEventParameterInfo& parameter, bool& warned)
		{
			if (AudioEngine::GetEventParameter(guid, name, parameter))
				return true;
			if (!warned)
			{
				warned = true;
				LUX_CORE_ERROR_TAG("Audio", "Event {} has no writable local parameter '{}'; check the banks and use global controls for global parameters", guid, name);
			}
			return false;
		}
	}
	bool AudioSourcePlayback::OutOfRange(const glm::vec3& position, float maximum, const AudioListener::States& listeners, bool wasCulled)
	{
		if (!std::isfinite(maximum) || maximum <= 0 || !std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z))
			return false;
		// Five percent hysteresis avoids allocate/release churn at the authored boundary.
		const double range = maximum * (wasCulled ? 0.95 : 1.0);
		bool active = false;
		for (const auto& listener : listeners)
		{
			if (!std::isfinite(listener.Weight) || listener.Weight <= 0)
				continue;
			const auto point = listener.UseAttenuationPosition ? listener.AttenuationPosition : listener.Position;
			if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z))
				return false;
			active = true;
			if (glm::length(glm::dvec3(position) - glm::dvec3(point)) <= range)
				return false;
		}
		return active;
	}
	SoundSpatialSettings AudioSourcePlayback::GetSpatial(const AudioSourceComponent& source)
	{
		if (source.OverrideSpatial)
			return source.Spatial;
		const AssetHandle handle = source.Event.Sound;
		if (handle && AssetManager::IsAssetHandleValid(handle) && AssetManager::GetAssetType(handle) == AssetType::Sound)
			if (const auto sound = AssetManager::GetAsset<Sound>(handle))
				return sound->Spatial;
		return {};
	}
	void AudioSourcePlayback::Apply(const AudioSourceComponent& source)
	{
		if (!m_Instance)
			return;
		m_Instance->SetSpatialOverride(source.OverrideSpatial ? &source.Spatial : nullptr);
		m_Instance->Set3DAttributes(glm::vec3(m_Transform[3]), m_Velocity, -glm::vec3(m_Transform[2]), glm::vec3(m_Transform[1]));
		m_Instance->SetVolume(m_Volume);
		m_Instance->SetPitch(m_Pitch);

		m_Instance->SetScenePaused(m_ScenePaused);
		m_Instance->SetPaused(m_Paused);
	}
	void AudioSourcePlayback::Update(const AudioSourceComponent& source, const glm::mat4& transform,
		const AudioListener::States& listeners, bool paused, bool allowAwake, float timestep)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		const auto revision = AudioEngine::GetBankRevision();
		if (!m_Event.SameAssignment(source.Event))
		{
			Stop(false);
			m_Instance = nullptr;
			m_Event = source.Event;
			m_Reference = source.Event.GetReference();
			m_AwakeHandled = m_Metadata = m_Attempted = m_Culled = m_ParameterWarning = false;
			m_Parameters.clear();
			m_Labels.clear();
			for (const auto& [name, value] : source.ParameterOverrides)
				m_Parameters[name] = value;
			m_Timeline = 0;
		}
		if (revision != m_Revision || (m_Instance && !m_Instance->IsValid()))
		{
			m_Instance = nullptr;
			m_Attempted = m_Metadata = m_Culled = m_Started = m_ParameterWarning = false;
			m_Revision = revision;
		}
		m_Transform = transform;
		if (std::isfinite(timestep) && timestep > 0.0f)
		{
			const glm::vec3 position(transform[3]);
			const glm::vec3 velocity = m_HasLastPosition ? (position - m_LastPosition) / timestep : glm::vec3(0.0f);
			m_Velocity = std::isfinite(glm::dot(velocity, velocity)) ? velocity : glm::vec3(0.0f);
			m_LastPosition = position;
			m_HasLastPosition = true;
		}
		m_Volume = source.Config.VolumeMultiplier;
		m_Pitch = source.Config.PitchMultiplier;
		const bool priorityChanged = m_Priority != source.Priority;
		m_Priority = source.Priority;
		m_Paused = source.ScriptPaused;
		m_ScenePaused = paused;
		if (allowAwake && !m_AwakeHandled)
		{
			m_AwakeHandled = true;
			m_WantsPlayback = source.Config.PlayOnAwake;
		}
		if (m_Instance && m_Started && !m_Instance->IsPlaying())
		{
			m_WantsPlayback = m_Started = false;
		}
		bool created = false;
		if (!m_Metadata && !m_Attempted && !m_Reference.empty())
		{
			m_Attempted = true;
			m_Instance = AudioEventInstance::Create(m_Reference);
			if (m_Instance)
			{
				m_Metadata = true;
				m_Spatial = m_Instance->Is3D();
				m_OneShot = m_Instance->IsOneShot();
				m_Maximum = m_Instance->GetMaximumDistance();
				m_Length = m_Instance->GetLength();
				// Canonical names preserve case-insensitive parameter aliases while culled.
				auto parameters = std::move(m_Parameters);
				auto labels = std::move(m_Labels);
				m_Parameters.clear();
				m_Labels.clear();
				for (const auto& [name, value] : parameters)
					SetParameter(name, value);
				for (const auto& [name, value] : labels)
					SetParameterLabel(name, value);
				created = true;
			}
		}
		const bool spatial = source.OverrideSpatial ? source.Spatial.Enabled : m_Spatial;
		const float maximum = source.OverrideSpatial ? source.Spatial.MaxDistance : m_Maximum;
		m_Culled = source.DistanceCulling && m_Metadata && spatial && OutOfRange(glm::vec3(transform[3]), maximum, listeners, m_Culled);
		if (m_Culled)
		{
			// A started one-shot ends on its own, so keep it (the voice budget virtualizes it); releasing it would
			// silence the rest of it when the listener comes back before it finishes.
			if (m_Instance && m_Started && m_OneShot)
			{
				Apply(source);
				return;
			}
			if (m_Instance)
			{
				m_Timeline = m_Instance->GetTimelinePosition();
				m_Instance->Stop(false);
				m_Instance = nullptr;
			}
			m_Started = false;
			if (m_OneShot)
				m_WantsPlayback = false; // A past inaudible one-shot must never fire on re-entry.
			else if (m_WantsPlayback && !m_Paused && !paused && m_Length > 0 && std::isfinite(timestep) && timestep > 0)
			{
				// Keep the released looping event's timeline moving so re-entry lands where it would
				// have been. The instance exposes no loop-region bounds, so wrap over the whole timeline.
				m_TimelineCarry += static_cast<double>(timestep) * 1000.0 * std::max(m_Pitch, 0.0f);
				const auto advance = static_cast<int64_t>(m_TimelineCarry);
				m_TimelineCarry -= static_cast<double>(advance);
				m_Timeline = static_cast<int>((static_cast<int64_t>(m_Timeline) + advance) % m_Length);
			}
			return;
		}
		if (!m_Instance && m_Metadata)
		{
			m_Instance = AudioEventInstance::Create(m_Reference);
			created = true;
			if (!m_Instance)
				m_Metadata = false; // Retry only when banks/reference change.
		}
		if (!m_Instance)
			return;
		Apply(source);
		if (created || priorityChanged)
			m_Instance->SetPriority(m_Priority);
		if (created)
		{
			for (const auto& [name, value] : m_Parameters)
				m_Instance->SetParameter(name, value);
			for (const auto& [name, value] : m_Labels)
				m_Instance->SetParameterLabel(name, value);
			m_Instance->SetTimelinePosition(m_Timeline);
		}
		if (m_WantsPlayback && !m_Started)
		{
			m_Started = m_Instance->Start();
			if (m_Started && m_Timeline > 0)
				m_Instance->SetTimelinePosition(m_Timeline);
		}
	}
	bool AudioSourcePlayback::IsPlaying() const
	{
		return m_Culled ? m_WantsPlayback : m_Instance && m_Instance->IsPlaying();
	}
	void AudioSourcePlayback::Play()
	{
		m_AwakeHandled = true;
		m_WantsPlayback = !(m_Culled && m_OneShot);
		m_Paused = false;
		m_Timeline = 0;
		if (m_Instance && m_WantsPlayback)
		{
			m_Instance->SetPaused(false);
			m_Started = m_Instance->Start();
		}
	}
	void AudioSourcePlayback::Stop(bool fade)
	{
		m_AwakeHandled = true;
		m_WantsPlayback = m_Started = false;
		if (m_Instance)
			m_Instance->Stop(fade);
	}
	bool AudioSourcePlayback::SetParameter(const std::string& name, float value)
	{
		AudioEventParameterInfo parameter;
		if (!std::isfinite(value))
		{
			if (!m_ParameterWarning)
			{
				m_ParameterWarning = true;
				LUX_CORE_ERROR_TAG("Audio", "Event {} parameter '{}' must be finite", m_Reference, name);
			}
			return false;
		}
		if (!Parameter(m_Reference, name, parameter, m_ParameterWarning))
			return false;
		value = std::clamp(value, parameter.Minimum, parameter.Maximum);
		if (parameter.Discrete || parameter.Labeled)
			value = std::round(value);
		if (m_Instance && !m_Instance->SetParameter(name, value))
			return false;
		m_Parameters[parameter.Name] = value;
		m_Labels.erase(parameter.Name);
		return true;
	}
	float AudioSourcePlayback::GetParameter(const std::string& name) const
	{
		if (m_Instance)
			return m_Instance->GetParameter(name);
		AudioEventParameterInfo parameter;
		if (!Parameter(m_Reference, name, parameter, m_ParameterWarning))
			return 0.0f;
		const auto found = m_Parameters.find(parameter.Name);
		return found != m_Parameters.end() ? found->second : parameter.Default;
	}
	bool AudioSourcePlayback::SetParameterLabel(const std::string& name, const std::string& value)
	{
		AudioEventParameterInfo parameter;
		if (!Parameter(m_Reference, name, parameter, m_ParameterWarning))
			return false;
		if (!parameter.Labeled)
		{
			if (!m_ParameterWarning)
			{
				m_ParameterWarning = true;
				LUX_CORE_ERROR_TAG("Audio", "Event {} parameter '{}' does not have labels", m_Reference, name);
			}
			return false;
		}
		for (int index = 0; index <= parameter.Maximum - parameter.Minimum; ++index)
		{
			std::string label, error;
			if (!AudioEngine::GetEventParameterLabel(m_Reference, name, index, label, error))
			{
				if (!m_ParameterWarning)
				{
					m_ParameterWarning = true;
					LUX_CORE_ERROR_TAG("Audio", "Cannot read parameter '{}' label: {}", name, error);
				}
				return false;
			}
			if (value == label)
			{
				if (m_Instance && !m_Instance->SetParameterLabel(name, value))
					return false;
				m_Labels[parameter.Name] = value;
				m_Parameters[parameter.Name] = parameter.Minimum + index;
				return true;
			}
		}
		if (!m_ParameterWarning)
		{
			m_ParameterWarning = true;
			LUX_CORE_ERROR_TAG("Audio", "Unknown label '{}' for event {} parameter '{}'", value, m_Reference, name);
		}
		return false;
	}
	int AudioSourcePlayback::GetTimelinePosition() const
	{
		return m_Instance ? m_Instance->GetTimelinePosition() : m_Timeline;
	}
	void AudioSourcePlayback::SetTimelinePosition(int value)
	{
		value = std::max(0, value);
		m_Timeline = value;
		if (m_Instance)
			m_Instance->SetTimelinePosition(value);
	}
}

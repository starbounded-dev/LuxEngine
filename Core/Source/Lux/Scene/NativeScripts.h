// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Scene/Components.h"
#include "Lux/Scene/ScriptableEntity.h"

#include <map>
#include <string>

namespace Lux
{
	// An example to copy: turns its entity a quarter turn a second around Y.
	class SpinnerScript : public ScriptableEntity
	{
	protected:
		void OnUpdate(Timestep ts) override
		{
			TransformComponent& transform = GetComponent<TransformComponent>();
			glm::vec3 rotation = transform.GetRotationEuler();
			rotation.y += glm::radians(90.0f) * static_cast<float>(ts);
			transform.SetRotationEuler(rotation);
		}
	};

	// The classes a Native Script component can name. They are compiled into the engine, so adding one means
	// building from source: write it beside SpinnerScript and give it a line here.
	inline const std::map<std::string, ScriptableEntity* (*)()>& GetNativeScripts()
	{
		static const std::map<std::string, ScriptableEntity* (*)()> s_Scripts = {
			{ "Spinner", []() -> ScriptableEntity* { return new SpinnerScript(); } },
		};
		return s_Scripts;
	}

}

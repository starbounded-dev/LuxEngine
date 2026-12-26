// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Scene/Components.h"

#include <Jolt/Jolt.h>
#include <Jolt/Physics/Constraints/TwoBodyConstraint.h>
#include <Jolt/Physics/PhysicsSystem.h>

#include <functional>
#include <set>
#include <unordered_map>

namespace Lux {

	class Scene;

	// The Jolt constraints behind the scene's JointComponents. Main thread, between physics steps.
	class JoltJoints
	{
	public:
		JoltJoints(JPH::PhysicsSystem& system, std::multiset<std::pair<uint32_t, uint32_t>>& ignoredPairs)
			: m_System(system), m_IgnoredPairs(ignoredPairs) {}

		// Makes the missing joints, remakes changed ones and applies limit, motor and spring changes.
		void Sync(Scene& scene, const std::function<JPH::BodyID(UUID)>& bodyOf);
		// Before a body is destroyed. A joint it was part of is made again if its bodies come back.
		void RemoveBody(JPH::BodyID body);
		// After an entity's body is created: joints of that entity that could not be made get another try.
		void RetryFailed(UUID entity);
		// Jolt constraints keep centre-of-mass relative points, so a swapped body shape has to be reported.
		void NotifyShapeChanged(JPH::BodyID body, JPH::Vec3Arg deltaCOM);
		void Clear();

	private:
		struct Joint
		{
			JointComponent Settings; // what the constraint was made or last updated from
			JPH::BodyID Body, Connected; // Connected is invalid for the world
			JPH::Ref<JPH::TwoBodyConstraint> Constraint; // null: could not be made, already reported
			float StartLength = 0.0f;
		};

		void Create(Scene& scene, UUID id, const JointComponent& settings, const std::function<JPH::BodyID(UUID)>& bodyOf, Joint& joint);
		void Apply(Joint& joint);
		void Destroy(Joint& joint);

		JPH::PhysicsSystem& m_System;
		std::multiset<std::pair<uint32_t, uint32_t>>& m_IgnoredPairs;
		std::unordered_map<UUID, Joint> m_Joints;
	};

}

// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "JoltJoints.h"

#include "Lux/Scene/Entity.h"
#include "Lux/Scene/Scene.h"

#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLockMulti.h>
#include <Jolt/Physics/Constraints/DistanceConstraint.h>
#include <Jolt/Physics/Constraints/FixedConstraint.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Constraints/SliderConstraint.h>

#include <cfloat>

namespace Lux {

	namespace {

		using Type = JointComponent::Type;

		// A change to any of these makes a new constraint; everything else is applied to the live one.
		bool SameShape(const JointComponent& a, const JointComponent& b)
		{
			return a.Enabled == b.Enabled && a.JointType == b.JointType && a.ConnectedEntity == b.ConnectedEntity
				&& a.Anchor == b.Anchor && a.ConnectedAnchor == b.ConnectedAnchor && a.Axis == b.Axis
				&& a.CollideConnected == b.CollideConnected;
		}

		std::pair<uint32_t, uint32_t> PairOf(JPH::BodyID a, JPH::BodyID b)
		{
			return std::minmax(a.GetIndexAndSequenceNumber(), b.GetIndexAndSequenceNumber());
		}

		// Scripts can write anything; Jolt runs with floating point exceptions on outside Dist.
		float Finite(float value, float fallback = 0.0f) { return std::isfinite(value) ? value : fallback; }
		bool Finite(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

	}

	void JoltJoints::Sync(Scene& scene, const std::function<JPH::BodyID(UUID)>& bodyOf)
	{
		LUX_PROFILE_SCOPE_NOSTACK("JoltJoints::Sync");
		for (auto it = m_Joints.begin(); it != m_Joints.end();)
		{
			Entity entity = scene.TryGetEntityWithUUID(it->first);
			if (entity && entity.HasComponent<JointComponent>())
			{
				++it;
				continue;
			}
			Destroy(it->second);
			it = m_Joints.erase(it);
		}

		for (auto handle : scene.GetAllEntitiesWith<JointComponent>())
		{
			Entity entity{ handle, &scene };
			const JointComponent& settings = entity.GetComponent<JointComponent>();
			const auto found = m_Joints.find(entity.GetUUID());
			if (found != m_Joints.end() && SameShape(found->second.Settings, settings))
			{
				if (found->second.Constraint && !(found->second.Settings == settings))
				{
					found->second.Settings = settings;
					Apply(found->second);
					m_System.GetBodyInterface().ActivateConstraint(found->second.Constraint);
				}
				continue;
			}

			Joint& joint = m_Joints[entity.GetUUID()];
			Destroy(joint);
			Create(scene, entity.GetUUID(), settings, bodyOf, joint);
		}
	}

	void JoltJoints::Create(Scene& scene, UUID id, const JointComponent& settings, const std::function<JPH::BodyID(UUID)>& bodyOf, Joint& joint)
	{
		joint.Settings = settings;
		if (!settings.Enabled)
			return;

		Entity entity = scene.TryGetEntityWithUUID(id);
		joint.Body = bodyOf(id);
		joint.Connected = settings.ConnectedEntity ? bodyOf(settings.ConnectedEntity) : JPH::BodyID();
		if (joint.Body.IsInvalid())
		{
			LUX_CORE_WARN_TAG("Physics", "Joint on '{}' needs a 3D collider on the same entity (not a character controller); no joint made", entity.Name());
			return;
		}
		if (settings.ConnectedEntity && (joint.Connected.IsInvalid() || joint.Connected == joint.Body))
		{
			LUX_CORE_WARN_TAG("Physics", "Joint on '{}' is connected to itself or to an entity with no 3D body; no joint made", entity.Name());
			return;
		}
		if (!Finite(settings.Anchor) || !Finite(settings.ConnectedAnchor) || !Finite(settings.Axis))
		{
			LUX_CORE_WARN_TAG("Physics", "Joint on '{}' has a value that is not a finite number; no joint made", entity.Name());
			return;
		}

		{
			// Body 1 is the connected body or the world, body 2 the owner: positive motor speeds move the owner along the axis.
			const JPH::BodyID ids[] = { joint.Connected, joint.Body };
			JPH::BodyLockMultiWrite lock(m_System.GetBodyLockInterface(), ids, 2);
			JPH::Body* connected = lock.GetBody(0);
			JPH::Body* owner = lock.GetBody(1);
			if (!owner || (settings.ConnectedEntity && !connected))
				return;
			if (!owner->IsDynamic() && !(connected && connected->IsDynamic()))
			{
				LUX_CORE_WARN_TAG("Physics", "Joint on '{}' needs a dynamic Rigidbody on one of its bodies; no joint made", entity.Name());
				return;
			}

			// Anchors are scaled like collider offsets.
			const glm::vec3 scale = glm::abs(scene.GetWorldSpaceTransform(entity).Scale);
			const JPH::Vec3 local(settings.Anchor.x * scale.x, settings.Anchor.y * scale.y, settings.Anchor.z * scale.z);
			const JPH::RVec3 anchor = owner->GetPosition() + owner->GetRotation() * local;

			JPH::Vec3 axis(settings.Axis.x, settings.Axis.y, settings.Axis.z);
			axis = owner->GetRotation() * (axis.LengthSq() > 1.0e-8f ? axis.Normalized() : JPH::Vec3::sAxisY());
			const JPH::Vec3 normal = axis.GetNormalizedPerpendicular();

			JPH::RVec3 other(settings.ConnectedAnchor.x, settings.ConnectedAnchor.y, settings.ConnectedAnchor.z);
			if (connected)
			{
				const glm::vec3 otherScale = glm::abs(scene.GetWorldSpaceTransform(scene.TryGetEntityWithUUID(settings.ConnectedEntity)).Scale);
				other = connected->GetPosition() + connected->GetRotation() * JPH::Vec3(settings.ConnectedAnchor.x * otherScale.x,
					settings.ConnectedAnchor.y * otherScale.y, settings.ConnectedAnchor.z * otherScale.z);
			}
			joint.StartLength = JPH::Vec3(anchor - other).Length();

			JPH::Body& first = connected ? *connected : JPH::Body::sFixedToWorld;
			switch (settings.JointType)
			{
				case Type::Fixed:
				{
					JPH::FixedConstraintSettings fixed;
					fixed.mPoint1 = fixed.mPoint2 = anchor;
					joint.Constraint = fixed.Create(first, *owner);
					break;
				}
				case Type::Hinge:
				{
					JPH::HingeConstraintSettings hinge;
					hinge.mPoint1 = hinge.mPoint2 = anchor;
					hinge.mHingeAxis1 = hinge.mHingeAxis2 = axis;
					hinge.mNormalAxis1 = hinge.mNormalAxis2 = normal;
					joint.Constraint = hinge.Create(first, *owner);
					break;
				}
				case Type::Slider:
				{
					JPH::SliderConstraintSettings slider;
					slider.mPoint1 = slider.mPoint2 = anchor;
					slider.SetSliderAxis(axis);
					joint.Constraint = slider.Create(first, *owner);
					break;
				}
				case Type::Spring:
				case Type::Distance:
				{
					JPH::DistanceConstraintSettings distance;
					distance.mPoint1 = other;
					distance.mPoint2 = anchor;
					joint.Constraint = distance.Create(first, *owner);
					break;
				}
			}
		}

		if (!joint.Constraint)
			return;
		// The project's default of 2 velocity steps leaves joints soft and bouncy; 10 is Jolt's own default.
		joint.Constraint->SetNumVelocityStepsOverride(10);
		Apply(joint);
		m_System.AddConstraint(joint.Constraint);

		JPH::BodyInterface& bodies = m_System.GetBodyInterface();
		if (!settings.CollideConnected && !joint.Connected.IsInvalid())
		{
			m_IgnoredPairs.insert(PairOf(joint.Body, joint.Connected));
			bodies.InvalidateContactCache(joint.Body);
		}
		bodies.ActivateConstraint(joint.Constraint);
	}

	void JoltJoints::Apply(Joint& joint)
	{
		const JointComponent& settings = joint.Settings;
		const float speed = Finite(settings.MotorSpeed);
		const float force = std::max(0.0f, Finite(settings.MaxMotorForce));
		// Jolt wants the made pose (0) inside the limits.
		const float lower = std::min(0.0f, Finite(std::min(settings.LowerLimit, settings.UpperLimit)));
		const float upper = std::max(0.0f, Finite(std::max(settings.LowerLimit, settings.UpperLimit)));
		const JPH::EMotorState motor = settings.EnableMotor ? JPH::EMotorState::Velocity : JPH::EMotorState::Off;

		switch (settings.JointType)
		{
			case Type::Fixed:
				break;
			case Type::Hinge:
			{
				auto& hinge = static_cast<JPH::HingeConstraint&>(*joint.Constraint);
				hinge.SetLimits(settings.EnableLimit ? glm::radians(std::max(lower, -180.0f)) : -JPH::JPH_PI,
					settings.EnableLimit ? glm::radians(std::min(upper, 180.0f)) : JPH::JPH_PI);
				hinge.GetMotorSettings().SetTorqueLimit(force);
				hinge.SetTargetAngularVelocity(glm::radians(speed));
				hinge.SetMotorState(motor);
				break;
			}
			case Type::Slider:
			{
				auto& slider = static_cast<JPH::SliderConstraint&>(*joint.Constraint);
				slider.SetLimits(settings.EnableLimit ? lower : -FLT_MAX, settings.EnableLimit ? upper : FLT_MAX);
				slider.GetMotorSettings().SetForceLimit(force);
				slider.SetTargetVelocity(speed);
				slider.SetMotorState(motor);
				break;
			}
			case Type::Spring:
			case Type::Distance:
			{
				auto& distance = static_cast<JPH::DistanceConstraint&>(*joint.Constraint);
				const float length = settings.AutoLength ? joint.StartLength : std::max(0.0f, Finite(settings.Length));
				distance.SetDistance(length, length);
				const bool spring = settings.JointType == Type::Spring;
				// A stiffness of 0 is Jolt's rigid rod, so a spring keeps a little.
				distance.SetLimitsSpringSettings(JPH::SpringSettings(JPH::ESpringMode::StiffnessAndDamping,
					spring ? std::max(0.01f, Finite(settings.Stiffness)) : 0.0f, spring ? std::max(0.0f, Finite(settings.Damping)) : 0.0f));
				break;
			}
		}
	}

	void JoltJoints::Destroy(Joint& joint)
	{
		if (!joint.Constraint)
			return;
		m_System.RemoveConstraint(joint.Constraint);
		joint.Constraint = nullptr;

		JPH::BodyInterface& bodies = m_System.GetBodyInterface();
		if (!joint.Settings.CollideConnected && !joint.Connected.IsInvalid())
		{
			if (const auto pair = m_IgnoredPairs.find(PairOf(joint.Body, joint.Connected)); pair != m_IgnoredPairs.end())
				m_IgnoredPairs.erase(pair);
			bodies.InvalidateContactCache(joint.Body);
		}
		// A body left sleeping would hang in the air.
		bodies.ActivateBody(joint.Body);
		if (!joint.Connected.IsInvalid())
			bodies.ActivateBody(joint.Connected);
	}

	void JoltJoints::RemoveBody(JPH::BodyID body)
	{
		for (auto it = m_Joints.begin(); it != m_Joints.end();)
		{
			if (!it->second.Constraint || (it->second.Body != body && it->second.Connected != body))
			{
				++it;
				continue;
			}
			Destroy(it->second);
			it = m_Joints.erase(it);
		}
	}

	void JoltJoints::NotifyShapeChanged(JPH::BodyID body, JPH::Vec3Arg deltaCOM)
	{
		for (auto& [id, joint] : m_Joints)
			if (joint.Constraint && (joint.Body == body || joint.Connected == body))
				joint.Constraint->NotifyShapeChanged(body, deltaCOM);
	}

	void JoltJoints::RetryFailed(UUID entity)
	{
		std::erase_if(m_Joints, [entity](const auto& entry)
		{
			return !entry.second.Constraint && (entry.first == entity || entry.second.Settings.ConnectedEntity == entity);
		});
	}

	void JoltJoints::Clear()
	{
		for (auto& [id, joint] : m_Joints)
			Destroy(joint);
		m_Joints.clear();
	}

}

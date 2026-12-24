// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "PhysicsContactEvent.h"
#include <vector>

#include "Lux/Core/Base.h"
#include "Lux/Core/Timestep.h"
#include "Lux/Physics/CharacterController.h"
#include "Lux/Physics/PhysicsBody.h"
#include "Lux/Physics/SceneQueries.h"

#include <glm/gtc/quaternion.hpp>

namespace Lux {

	class Scene;
	class Entity;

	class PhysicsScene : public RefCounted
	{
	public:
		struct Impl;

		explicit PhysicsScene(Scene* scene);
		~PhysicsScene();

		void Start();
		void Destroy();
		void Stop();
		// Adds a frame's time to the fixed-step clock and returns how many SimulateStep calls are due
		// (0..8; time beyond eight steps is dropped). Scene::StepPhysics runs scripts' OnFixedUpdate before each.
		uint32_t AdvanceFixedClock(Timestep timestep);
		float GetFixedTimestep() const;
		void SimulateStep(float fixedTimestep);
		void DrainContactEvents(std::vector<PhysicsContactEvent>& events);
		// Character controllers starting and stopping to touch bodies (Begin/End only; main thread).
		void DrainCharacterContactEvents(std::vector<PhysicsContactEvent>& events);

		glm::vec3 GetGravity() const;
		void SetGravity(const glm::vec3& gravity);

		Ref<PhysicsBody> GetBodyByEntityID(UUID entityID) const;
		Ref<PhysicsBody> GetBody(Entity entity) const;
		Ref<PhysicsBody> CreateBody(Entity entity);
		void DestroyBody(Entity entity);
		void SetBodyType(Entity entity, EBodyType bodyType);
		// Makes the live body's shape, friction and restitution again from its collider components.
		void RefreshShape(Entity entity);

		Ref<CharacterController> GetCharacterControllerByEntityID(UUID entityID) const;
		Ref<CharacterController> GetCharacterController(Entity entity) const;
		Ref<CharacterController> CreateCharacterController(Entity entity);
		void DestroyCharacterController(Entity entity);

		bool CastRay(const RayCastInfo* rayCastInfo, SceneQueryHit& outHit);
		// Every surface crossing along the ray, front and back faces, sorted by distance. A back
		// face (Normal pointing along the ray) is where the ray leaves a solid. Sensors are skipped.
		bool CastRayAll(const RayCastInfo* rayCastInfo, std::vector<SceneQueryHit>& outHits);
		bool CastShape(const ShapeCastInfo* shapeCastInfo, SceneQueryHit& outHit);
		int32_t OverlapShape(const ShapeOverlapInfo* shapeOverlapInfo, SceneQueryHit** outHits);

		void Teleport(Entity entity, const glm::vec3& targetPosition, const glm::quat& targetRotation, bool force = false);
		void AddRadialImpulse(const glm::vec3& origin, float radius, float strength, EFalloffMode falloff, bool velocityChange);
		void OnScenePostStart();

	private:
		Scene* m_Scene = nullptr;
		Scope<Impl> m_Impl;
	};

}

// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "Lux/Renderer/DrawDistance.h"
#include <ranges>
#include "Lux/Audio/AudioAccessibility.h"
#include "Lux/Utilities/FileSystem.h"

#include "Lux/Scene/Scene.h"
#include "Lux/Core/Timer.h"
#include "Lux/Core/Application.h"

#include "Lux/Asset/AssetManager.h"

#include "Lux/Audio/AudioEngine.h"
#include "Lux/Audio/SoundBank.h"
#include "Lux/Audio/AudioPerformance.h"
#include "Lux/Audio/AudioEventInstance.h"
#include "Lux/Audio/AudioListener.h"

#include "Lux/Core/JobSystem.h"
#include "Lux/Core/Input.h"
#include "Lux/Core/PlayerSettings.h"
#include "Lux/Scene/Components.h"
#include "Lux/Scene/Entity.h"
#include "Lux/Scene/Prefab.h"
#include "Lux/Scene/SceneSerializer.h"
#include "Lux/Scene/ScriptableEntity.h"
#include "Lux/Scene/NativeScripts.h"
#include "Lux/Renderer/Renderer.h"
#include "Lux/Scripting/ScriptEngine.h"
#include "Lux/Scripting/AudioScriptBindings.h"
#include "Lux/Scripting/ScriptGlue.h"
#include "Lux/Renderer/Renderer2D.h"
#include "Lux/UI/UIAccessibility.h"
#include "Lux/UI/UIScriptBindings.h"
#include "Lux/UI/UISystem.h"
#include "Lux/Core/InputActions.h"
#include "Lux/Renderer/SpriteSheet.h"
#include "Lux/Terrain/Terrain.h"
#include "Lux/Tree/TreeMeshes.h"
#include "Lux/Localization/Localization.h"
#include "Lux/Scene/Tilemap.h"
#include "Lux/Renderer/RenderScene.h"
#include "Lux/Renderer/SceneRenderer.h"
#include "Lux/Renderer/FrameRenderPacket.h"
#include "Lux/Renderer/PhysicalLight.h"
#include "Lux/Renderer/Sunlight.h"
#include "Lux/Renderer/Mesh.h"
#include "Lux/Animation/AnimationGraph.h"
#include "Lux/Animation/Animator.h"
#include "Lux/Animation/AnimationPose.h"
#include "Lux/Animation/SkinPalette.h"
#include "Lux/Renderer/MeshFactory.h"
#include "Lux/Renderer/MaterialAsset.h"
#include "Lux/Physics/PhysicsScene.h"
#include "Lux/Physics/PhysicsSystem.h"
#include "Lux/Physics2D/PhysicsScene2D.h"
#include "Lux/Project/Project.h"
#include "Lux/Asset/AssetManager/RuntimeAssetManager.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/component_wise.hpp>
#include <glm/gtx/rotate_vector.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <thread>
#include <unordered_map>

namespace Lux {

	namespace
	{
		enum AudioListenerWarning : uint32_t
		{
			ListenerInvalidIndex = 1 << 0,
			ListenerInvalidWeight = 1 << 1,
			ListenerInvalidTransform = 1 << 2,
			ListenerInvalidTarget = 1 << 3,
			ListenerDuplicateIndex = 1 << 4,
			ListenerInvalidVelocity = 1 << 5,
			ListenerMissing = 1 << 6
		};

		enum class ColliderDebugPrimitive
		{
			Box,
			Sphere
		};

		AssetHandle GetColliderDebugPrimitiveMesh(ColliderDebugPrimitive primitive)
		{
			static AssetHandle s_BoxMesh = 0;
			static AssetHandle s_SphereMesh = 0;

			AssetHandle& handle = primitive == ColliderDebugPrimitive::Box ? s_BoxMesh : s_SphereMesh;
			if (handle && AssetManager::IsAssetHandleValid(handle))
				return handle;

			switch (primitive)
			{
				case ColliderDebugPrimitive::Box:
					handle = MeshFactory::CreateBox({ 1.0f, 1.0f, 1.0f });
					break;
				case ColliderDebugPrimitive::Sphere:
					handle = MeshFactory::CreateSphere(1.0f);
					break;
			}

			return handle;
		}

		uint64_t PackColliderDimension(float value)
		{
			const int64_t packed = (int64_t)std::llround(std::max(value, 0.001f) * 10000.0f);
			return (uint64_t)std::clamp<int64_t>(packed, 1, 0xffffffffll);
		}

		AssetHandle GetCapsuleColliderDebugMesh(float radius, float cylinderHeight)
		{
			static std::unordered_map<uint64_t, AssetHandle> s_CapsuleMeshes;

			radius = std::max(radius, 0.001f);
			cylinderHeight = std::max(cylinderHeight, 0.001f);

			const uint64_t key = (PackColliderDimension(radius) << 32) | PackColliderDimension(cylinderHeight);
			if (auto it = s_CapsuleMeshes.find(key); it != s_CapsuleMeshes.end())
			{
				if (it->second && AssetManager::IsAssetHandleValid(it->second))
					return it->second;
			}

			AssetHandle handle = MeshFactory::CreateCapsule(radius, cylinderHeight);
			s_CapsuleMeshes[key] = handle;
			return handle;
		}

		bool ResolveStaticMeshDebugAssets(AssetHandle handle, Ref<StaticMesh>& staticMesh, Ref<MeshSource>& meshSource)
		{
			staticMesh = StaticMesh::GetOrCreateRuntime(handle);
			if (!staticMesh)
				return false;

			meshSource = AssetManager::GetAsset<MeshSource>(staticMesh->GetMeshSource());
			return meshSource != nullptr;
		}

		glm::mat4 GetPhysicsColliderBodyTransform(const TransformComponent& worldTransform)
		{
			return glm::translate(glm::mat4(1.0f), worldTransform.Translation)
				* glm::toMat4(worldTransform.GetRotation());
		}

		AssetHandle ResolveMeshColliderHandle(Entity entity, const MeshColliderComponent& collider)
		{
			if (collider.ColliderAsset)
				return collider.ColliderAsset;

			if (entity.HasComponent<StaticMeshComponent>())
				return entity.GetComponent<StaticMeshComponent>().StaticMesh;

			return 0;
		}
	}

	Scene::Scene()
	{
		m_Renderer2D = Ref<Renderer2D>::Create();
	}

	Scene::~Scene()
	{
		ReleaseAllRuntimeAudio();
		if (m_IsRunning)
		{
			AudioScriptBindings::Reset();
			ScriptGlue::ResetInput();
			AudioListener::Apply({});
		}
		m_EntityMap.clear();
		m_ScriptStorage.Clear();   // FieldStorage buffers are released by hand
		OnPhysics2DStop();
		OnPhysics3DStop();
		OnAcousticsStop();
	}

	template<typename... Component>
	static void CopyComponent(entt::registry& dst, entt::registry& src, const std::unordered_map<UUID, entt::entity>& enttMap)
	{
		([&]()
			{
				auto view = src.view<Component>();
				for (auto srcEntity : view)
				{
					entt::entity dstEntity = enttMap.at(src.get<IDComponent>(srcEntity).ID);

					auto& srcComponent = src.get<Component>(srcEntity);
					dst.emplace_or_replace<Component>(dstEntity, srcComponent);
				}
			}(), ...);
	}

	template<typename... Component>
	static void CopyComponent(ComponentGroup<Component...>, entt::registry& dst, entt::registry& src, const std::unordered_map<UUID, entt::entity>& enttMap)
	{
		CopyComponent<Component...>(dst, src, enttMap);
	}

	template<typename... Component>
	static void CopyComponentIfExists(Entity dst, Entity src)
	{
		([&]()
			{
				if (src.HasComponent<Component>())
					dst.AddOrReplaceComponent<Component>(src.GetComponent<Component>());
			}(), ...);
	}

	// Makes dst's listed components match src exactly: replace/add where src has one, remove where it
	// doesn't. Unlike CopyComponentIfExists, this reconciles removals — used by prefab Revert/Apply.
	template<typename... Component>
	static void ReconcileComponents(Entity dst, Entity src)
	{
		([&]()
			{
				if (src.HasComponent<Component>())
					dst.AddOrReplaceComponent<Component>(src.GetComponent<Component>());
				else
					dst.RemoveComponentIfExists<Component>();
			}(), ...);
	}

	template<typename... Component>
	static void ReconcileComponents(ComponentGroup<Component...>, Entity dst, Entity src)
	{
		ReconcileComponents<Component...>(dst, src);
	}

	template<typename... Component>
	static void CopyComponentIfExists(ComponentGroup<Component...>, Entity dst, Entity src)
	{
		CopyComponentIfExists<Component...>(dst, src);
	}

	Ref<Scene> Scene::Copy(Ref<Scene> other)
	{
		Ref<Scene> newScene = Ref<Scene>::Create();
		newScene->Handle = other->Handle;
		newScene->m_Name = other->m_Name;

		newScene->m_ViewportWidth = other->m_ViewportWidth;
		newScene->m_ViewportHeight = other->m_ViewportHeight;
		newScene->m_SoundBanks = other->m_SoundBanks;
		newScene->m_PostProcessSettings = other->m_PostProcessSettings;
		newScene->m_PathTracingSettings = other->m_PathTracingSettings;
		newScene->m_RayTracedGISettings = other->m_RayTracedGISettings;
		newScene->m_RayTracingSettings = other->m_RayTracingSettings;

		auto& srcSceneRegistry = other->m_Registry;
		auto& dstSceneRegistry = newScene->m_Registry;
		std::unordered_map<UUID, entt::entity> enttMap;

		// Create entities in new scene
		// Create in the source's creation order (entity index): the view's order depends on whether SortEntities
		// ran, and a copy that reorders makes every save of an opened scene reverse the file.
		auto idView = srcSceneRegistry.view<IDComponent>();
		std::vector<entt::entity> srcEntities(idView.begin(), idView.end());
		std::sort(srcEntities.begin(), srcEntities.end(), [](entt::entity a, entt::entity b) { return (uint32_t)a < (uint32_t)b; });
		for (auto e : srcEntities)
		{
			UUID uuid = srcSceneRegistry.get<IDComponent>(e).ID;
			const auto& srcTag = srcSceneRegistry.get<TagComponent>(e);
			Entity newEntity = newScene->CreateEntityWithUUID(uuid, srcTag.Tag);
			// TagComponent is created by name above; carry its editor-only lock/label state too.
			auto& dstTag = newEntity.GetComponent<TagComponent>();
			dstTag.Locked = srcTag.Locked;
			dstTag.LabelColor = srcTag.LabelColor;
			dstTag.Active = srcTag.Active;
			dstTag.UserTag = srcTag.UserTag;
			enttMap[uuid] = (entt::entity)newEntity;
		}

		// Copy components (except IDComponent and TagComponent)
		CopyComponent(AllComponents{}, dstSceneRegistry, srcSceneRegistry, enttMap);

		// Script field values sit beside the components, keyed by the same UUIDs.
		other->m_ScriptStorage.CopyTo(newScene->m_ScriptStorage);

		return newScene;
	}

	Ref<Scene> Scene::LoadForPlay(AssetHandle handle)
	{
		if (!handle)
			return nullptr;

		// Project::GetRuntimeAssetManager casts without checking the type, so ask the application which one is running.
		Ref<Scene> scene;
		if (Application::IsRuntime())
			scene = Project::GetRuntimeAssetManager()->LoadScene(handle);
		else if (Ref<Scene> asset = AssetManager::GetAsset<Scene>(handle))
			scene = Scene::Copy(asset);

		if (!scene)
			LUX_CORE_ERROR_TAG("Scene", "Scene {} cannot be loaded", static_cast<uint64_t>(handle));
		return scene;
	}

	void Scene::SetEntityPersistent(Entity entity, bool persistent)
	{
		if (!entity)
			return;
		if (persistent)
			m_PersistentEntities.insert(entity.GetUUID());
		else
			m_PersistentEntities.erase(entity.GetUUID());
	}

	bool Scene::IsEntityPersistent(Entity entity) const
	{
		return entity && m_PersistentEntities.contains(entity.GetUUID());
	}

	void Scene::HandOverTo(Scene& next)
	{
		// The game goes on in `next`: this scene's stop must leave the timers and coroutines running.
		m_HandedOver = true;
		next.m_Clock = m_Clock;
		next.m_Clock.InFixedStep = false;
		next.m_IsPaused = m_IsPaused;

		// The roots to carry: persistent entities with no persistent ancestor (a carried entity takes its whole subtree).
		std::vector<UUID> roots;
		for (UUID id : m_PersistentEntities)
		{
			Entity entity = TryGetEntityWithUUID(id);
			if (!entity)
				continue;
			bool ancestorCarried = false;
			for (Entity parent = entity.GetParent(); parent && !ancestorCarried; parent = parent.GetParent())
				ancestorCarried = m_PersistentEntities.contains(parent.GetUUID());
			if (!ancestorCarried)
				roots.push_back(id);
		}
		// A stable order keeps entity creation, and so every later iteration, independent of the hash set.
		std::sort(roots.begin(), roots.end(), [this](UUID a, UUID b)
		{
			return static_cast<uint32_t>(static_cast<entt::entity>(GetEntityByUUID(a))) < static_cast<uint32_t>(static_cast<entt::entity>(GetEntityByUUID(b)));
		});

		for (UUID rootID : roots)
		{
			Entity root = GetEntityByUUID(rootID);
			// The carried root becomes a root of the next scene: keep it where it stands in the world.
			const glm::mat4 worldTransform = GetWorldSpaceTransformMatrix(root);

			std::vector<UUID> subtree{ rootID };
			for (UUID childID : GetAllChildren(root))
				subtree.push_back(childID);

			for (UUID id : subtree)
			{
				// The next scene may already hold an entity of this ID (the same persistent object authored in both
				// scenes): the carried one, which has live state, replaces it.
				if (Entity existing = next.TryGetEntityWithUUID(id))
					next.DestroyEntity(existing);

				Entity from = GetEntityByUUID(id);
				Entity to = next.CreateEntityWithUUID(id, from.GetName());
				CopyComponentIfExists(AllComponents{}, to, from);
				const TagComponent& fromTag = from.GetComponent<TagComponent>();
				TagComponent& toTag = to.GetComponent<TagComponent>();
				toTag.Locked = fromTag.Locked;
				toTag.LabelColor = fromTag.LabelColor;
				toTag.Active = fromTag.Active;
				toTag.UserTag = fromTag.UserTag;
				next.m_PersistentEntities.insert(id);

				// Script state: a live instance moves with its field storage (the managed object belongs to the script
				// engine, so only the bookkeeping changes hands); fields of one that never started are copied.
				if (const auto storage = m_ScriptStorage.EntityStorage.find(id); storage != m_ScriptStorage.EntityStorage.end() && storage->second.Instance)
				{
					next.m_ScriptStorage.EntityStorage.erase(id);
					next.m_ScriptStorage.UnresolvedStorage.erase(id);
					next.m_ScriptStorage.EntityStorage.emplace(id, std::move(storage->second));
					m_ScriptStorage.EntityStorage.erase(storage);
					if (const auto instance = m_ScriptInstances.find(id); instance != m_ScriptInstances.end())
					{
						next.m_ScriptInstances[id] = instance->second;
						m_ScriptInstances.erase(instance);
					}
					if (m_PendingScriptCreates.erase(id))
						next.m_PendingScriptCreates.insert(id);
				}
				else
				{
					m_ScriptStorage.CopyEntityFields(id, next.m_ScriptStorage, id);
				}
			}

			Entity carriedRoot = next.GetEntityByUUID(rootID);
			carriedRoot.GetComponent<RelationshipComponent>().ParentHandle = 0;
			carriedRoot.GetComponent<TransformComponent>().SetTransform(worldTransform);
		}

		if (!roots.empty())
			next.SortEntities();
	}

	void Scene::RequestAdditiveScene(AssetHandle scene)
	{
		m_PostUpdateQueue.emplace_back([this, scene]() { AddScene(scene); });
	}

	void Scene::RequestUnloadAdditiveScene(AssetHandle scene)
	{
		m_PostUpdateQueue.emplace_back([this, scene]() { UnloadAddedScene(scene); });
	}

	bool Scene::AddScene(AssetHandle handle)
	{
		Ref<Scene> source = LoadForPlay(handle);
		if (!source || source.Raw() == this)
			return false;

		// Creation order of the source, so the added entities keep the order of their file.
		auto idView = source->m_Registry.view<IDComponent>();
		std::vector<entt::entity> sourceEntities(idView.begin(), idView.end());
		std::sort(sourceEntities.begin(), sourceEntities.end(), [](entt::entity a, entt::entity b) { return static_cast<uint32_t>(a) < static_cast<uint32_t>(b); });

		// An entity keeps its ID unless this scene already has one (the same scene loaded twice): then it gets a new
		// one, and the hierarchy follows. Script fields that hold an Entity of the added scene are not remapped.
		std::unordered_map<UUID, UUID> remap;
		AdditiveScene added{ handle, {} };

		// Physics and scripts start once the whole scene is in, as for a spawned prefab.
		m_SpawningPrefab = true;
		for (entt::entity e : sourceEntities)
		{
			Entity from{ e, source.Raw() };
			const UUID original = from.GetUUID();
			const UUID id = m_EntityMap.contains(original) ? UUID() : original;
			remap[original] = id;

			Entity to = CreateEntityWithUUID(id, from.GetName());
			CopyComponentIfExists(AllComponents{}, to, from);
			const TagComponent& fromTag = from.GetComponent<TagComponent>();
			TagComponent& toTag = to.GetComponent<TagComponent>();
			toTag.Locked = fromTag.Locked;
			toTag.LabelColor = fromTag.LabelColor;
			toTag.Active = fromTag.Active;
			toTag.UserTag = fromTag.UserTag;
			source->m_ScriptStorage.CopyEntityFields(original, m_ScriptStorage, id);
			added.Entities.push_back(id);
		}
		m_SpawningPrefab = false;

		std::vector<UUID> roots;
		for (UUID id : added.Entities)
		{
			auto& relationship = GetEntityByUUID(id).GetComponent<RelationshipComponent>();
			const auto parent = remap.find(relationship.ParentHandle);
			relationship.ParentHandle = parent != remap.end() ? parent->second : UUID(0);
			for (UUID& child : relationship.Children)
			{
				const auto mapped = remap.find(child);
				child = mapped != remap.end() ? mapped->second : UUID(0);
			}
			std::erase(relationship.Children, UUID(0));
			if (!relationship.ParentHandle)
				roots.push_back(id);
		}

		for (const AssetHandle bank : source->m_SoundBanks)
		{
			if (std::find(m_SoundBanks.begin(), m_SoundBanks.end(), bank) == m_SoundBanks.end())
			{
				m_SoundBanks.push_back(bank);
				if (m_IsRunning)
					AudioEngine::LoadSoundBank(bank);
			}
		}

		SortEntities();
		RefreshInactiveEntities();
		for (UUID root : roots)
			StartSpawnedHierarchy(GetEntityByUUID(root));

		LUX_CORE_INFO_TAG("Scene", "Scene {} added: {} entities", static_cast<uint64_t>(handle), added.Entities.size());
		m_AdditiveScenes.push_back(std::move(added));
		return true;
	}

	void Scene::UnloadAddedScene(AssetHandle handle)
	{
		size_t unloaded = 0;
		for (size_t i = 0; i < m_AdditiveScenes.size();)
		{
			if (m_AdditiveScenes[i].Scene != handle)
			{
				i++;
				continue;
			}

			const std::vector<UUID> entities = std::move(m_AdditiveScenes[i].Entities);
			m_AdditiveScenes.erase(m_AdditiveScenes.begin() + i);
			for (UUID id : entities)
			{
				m_PersistentEntities.erase(id);
				// A child goes with its parent; the check also skips entities a script already destroyed.
				if (Entity entity = TryGetEntityWithUUID(id))
					DestroyEntity(entity);
			}
			unloaded++;
		}
		if (unloaded == 0)
			LUX_CORE_WARN_TAG("Scene", "Scene {} has not been added, so there is nothing to unload", static_cast<uint64_t>(handle));
	}

	Entity Scene::CreateEntity(const std::string& name)
	{
		return CreateEntityWithID(UUID(), name);
	}

	Entity Scene::CreateChildEntity(Entity parent, const std::string& name)
	{
		Entity entity = CreateEntity(name);
		if (parent)
			ParentEntity(entity, parent);
		return entity;
	}

	Entity Scene::CreateEntityWithID(UUID uuid, const std::string& name, bool shouldSort)
	{
		(void)shouldSort;
		// `name` may point into this registry's own TagComponent pool (DuplicateEntity passes the source's name),
		// and adding components can reallocate that pool, so copy it first.
		const std::string tagName = name.empty() ? "Entity" : name;
		Entity entity = { m_Registry.create(), this };
		entity.AddComponent<IDComponent>(uuid);
		entity.AddComponent<TransformComponent>();
		entity.AddComponent<RelationshipComponent>();
		auto& tag = entity.AddComponent<TagComponent>();
		tag.Tag = tagName;

		m_EntityMap[uuid] = entity;
		return entity;
	}

	Entity Scene::CreateEntityWithUUID(UUID uuid, const std::string& name)
	{
		return CreateEntityWithID(uuid, name);
	}

	void Scene::SubmitToDestroyEntity(Entity entity)
	{
		if (!entity)
			return;

		m_PostUpdateQueue.emplace_back([this, entityID = entity.GetUUID()]()
		{
			DestroyEntity(entityID);
		});
	}

	void Scene::DestroyEntity(Entity entity, bool excludeChildren, bool first)
	{
		if (!entity)
			return;

		// The sky clouds stay with the scene: deleting their parent only unparents them.
		if (entity.HasComponent<CloudLayerComponent>())
		{
			if (!first)
				UnparentEntity(entity);
			return;
		}

		if (!excludeChildren && entity.HasComponent<RelationshipComponent>())
		{
			const std::vector<UUID> children = entity.Children();
			for (UUID childID : children)
				DestroyEntity(childID, false, false);
		}

		if (Entity parent = entity.GetParent())
			parent.RemoveChild(entity);

		DestroyEntityForRestore(entity);

		if (first)
			SortEntities();
	}

	void Scene::DestroyEntityForRestore(Entity entity)
	{
		if (!entity)
			return;

		// Fire the managed OnDestroy before the entity leaves the registry, so scripts can
		// still read their own components. Only relevant while the runtime is playing.
		if (m_IsRunning && entity.HasComponent<ScriptComponent>())
		{
			UUID entityID = entity.GetUUID();
			auto it = m_ScriptInstances.find(entityID);
			if (it != m_ScriptInstances.end())
			{
				ScriptEngine& scriptEngine = ScriptEngine::GetMutable();
				const auto& sc = entity.GetComponent<ScriptComponent>();
				const bool created = m_PendingScriptCreates.erase(entityID) == 0;
				if (created && scriptEngine.IsValidScript(sc.ScriptID) &&
					scriptEngine.GetScriptMetadata(sc.ScriptID).HasMethod("OnDestroy"))
					it->second.Invoke("OnDestroy");

				scriptEngine.DestroyInstance(entityID, m_ScriptStorage);
				m_ScriptInstances.erase(it);
			}
		}

		if (auto* native = m_Registry.try_get<NativeScriptComponent>(entity); native && native->Instance)
		{
			// shortcut: the instance is freed when Play stops or now; a script destroying itself must not touch members afterwards.
			native->Instance->OnDestroy();
			delete native->Instance;
			native->Instance = nullptr;
		}

		m_Dialogue.RemoveSpeaker(entity.GetUUID());
		if (m_MusicOwner == entity.GetUUID())
		{
			m_Music.Clear();
			m_MusicOwner = 0;
		}
		ReleaseRuntimeAudio(entity);
		m_AudioZones.Remove(entity.GetUUID());
		m_PhysicsAudio.Remove(entity.GetUUID());
		m_Footsteps.erase(entity.GetUUID());
		m_ParticleStates.erase(entity.GetUUID());
		if (m_PhysicsScene2D)
			m_PhysicsScene2D->DestroyBody(entity.GetUUID());
		if (m_PhysicsScene)
		{
			m_PhysicsScene->DestroyBody(entity);
			m_PhysicsScene->DestroyCharacterController(entity);
		}
		m_EntityMap.erase(entity.GetUUID());
		m_Registry.destroy(entity);
	}

	void Scene::DestroyEntity(UUID entityID, bool excludeChildren, bool first)
	{
		DestroyEntity(TryGetEntityWithUUID(entityID), excludeChildren, first);
	}

	void Scene::ReleaseRuntimeAudio(Entity entity)
	{
		if (!entity)
			return;

		auto event = m_RuntimeEventInstances.find(entity.GetUUID());
		if (event != m_RuntimeEventInstances.end())
		{
			event->second.Stop(false);
			m_RuntimeEventInstances.erase(event);
		}

		m_AppliedAudioOcclusion.erase(entity.GetUUID());
		m_AppliedAudioReverbSend.erase(entity.GetUUID());
	}

	void Scene::ReleaseAllRuntimeAudio()
	{
		AudioPerformance::SubmitScene(0, 0, false);
		AudioAccessibility::EndScene(this);
		m_Dialogue.Clear();
		m_Music.Clear();
		m_MusicOwner = 0;
		// Sound instances hold audio-engine resources and must not outlive the runtime that started
		// them; the destructor stops each one immediately and releases it.
		for (auto& [id, event] : m_RuntimeEventInstances)
		{
			event.Stop(false);
		}
		m_RuntimeEventInstances.clear();
		m_AudioZones.Clear();
		m_PhysicsAudio.Clear();
		m_AudioSurfaceTable = nullptr;
		m_Footsteps.clear();
		m_PhysicsContactEvents.clear();
		m_PhysicsContactEvents2D.clear();
		m_CharacterContactEvents.clear();
		m_ScriptContacts.Clear();
		m_DebugLinesFrame.clear();
		m_DebugLinesFixed.clear();
		m_DebugLinesTimed.clear();
		m_ScriptTriggers.Clear();
		m_AudioZoneRaytracedValid = false;
		m_AudioZoneInputs.clear();
	}

	AudioZoneVolume Scene::GetAudioZoneVolume(Entity entity)
	{
		const auto& zone = entity.GetComponent<AudioZoneComponent>();
		AudioZoneVolume volume;
		volume.Transform = GetWorldSpaceTransformMatrix(entity);
		glm::vec3 offset = zone.Offset;
		volume.HalfExtents = zone.HalfExtents;
		volume.Radius = zone.Radius;
		if (zone.Shape == AudioZoneShape::Sphere)
			volume.Type = AudioZoneVolume::Shape::Sphere;
		else if (zone.Shape == AudioZoneShape::Collider)
		{
			const auto* box = entity.TryGetComponent<BoxColliderComponent>();
			const auto* sphere = entity.TryGetComponent<SphereColliderComponent>();
			const auto* capsule = entity.TryGetComponent<CapsuleColliderComponent>();
			volume.Valid = static_cast<int>(box != nullptr) + static_cast<int>(sphere != nullptr) + static_cast<int>(capsule != nullptr) == 1;
			if (box)
			{
				offset = box->Offset;
				volume.HalfExtents = box->HalfSize;
			}
			else if (sphere)
			{
				offset = sphere->Offset;
				volume.Type = AudioZoneVolume::Shape::Sphere;
				volume.Radius = sphere->Radius;
			}
			else if (capsule)
			{
				offset = capsule->Offset;
				volume.Type = AudioZoneVolume::Shape::Capsule;
				volume.Radius = capsule->Radius;
				volume.HalfHeight = capsule->HalfHeight;
			}
		}
		volume.Transform = glm::translate(volume.Transform, offset);
		const float determinant = glm::determinant(glm::mat3(volume.Transform));
		volume.Valid = volume.Valid && std::isfinite(determinant) && determinant != 0.0f
			&& std::isfinite(volume.Radius) && volume.Radius > 0.0f
			&& std::isfinite(volume.HalfHeight) && volume.HalfHeight >= 0.0f
			&& glm::all(glm::greaterThan(volume.HalfExtents, glm::vec3(0.0f)));
		for (int axis = 0; axis < 3; ++axis)
			volume.Valid = volume.Valid && std::isfinite(volume.HalfExtents[axis]) && std::isfinite(volume.Transform[3][axis]);
		return volume;
	}

	void Scene::UpdateAudioZones(float timestep, bool raytracedReverbValid)
	{
		if (!m_IsPaused)
			m_AudioZoneRaytracedValid = raytracedReverbValid;
		m_AudioZoneInputs.clear();
		for (auto handle : m_Registry.view<TransformComponent, AudioZoneComponent>())
		{
			Entity entity{ handle, this };
			const auto& zone = entity.GetComponent<AudioZoneComponent>();
			m_AudioZoneInputs.push_back({ entity.GetUUID(), &zone, GetAudioZoneVolume(entity), zone.Enabled && !IsInactive(handle) });
		}
		m_AudioPortalInputs.clear();
		for (auto handle : m_Registry.view<TransformComponent, AudioPortalComponent>())
		{
			Entity entity{ handle, this };
			const auto& portal = entity.GetComponent<AudioPortalComponent>();
			const float open = portal.Open;
			m_AudioPortalInputs.push_back({ entity.GetUUID(), portal.ZoneA, portal.ZoneB, GetWorldSpaceTransformMatrix(entity),
				portal.HalfExtents, open, portal.BlendDistance, portal.Enabled && !IsInactive(handle) });
		}
		const auto project = Project::GetActive();
		m_AudioZones.Update(m_AudioZoneInputs, m_RuntimeAudioListeners, timestep, m_IsPaused,
			project ? project->GetConfig().Audio.ZoneReverbMode : AudioZoneReverbMode::Layered, m_AudioZoneRaytracedValid, m_AudioPortalInputs);
	}

	const AudioListenerState* Scene::GetPrimaryAudioListener() const
	{
		const int index = AudioListener::GetPrimaryIndex(m_RuntimeAudioListeners);
		return index >= 0 ? &m_RuntimeAudioListeners[index] : nullptr;
	}

	void Scene::SyncAudioListeners(float timestep)
	{
		LUX_PROFILE_FUNCTION("Scene::SyncAudioListeners");
		AudioListener::States listeners;
		uint32_t warnings = 0;
		const auto report = [&](uint32_t flag, UUID entity, const char* message)
		{
			if (!(m_AudioListenerWarnings & flag) && !(warnings & flag))
				LUX_CORE_WARN_TAG("Audio", "Listener on entity {0}: {1}", static_cast<uint64_t>(entity), message);
			warnings |= flag;
		};
		const auto trackVelocity = [&](int index, AudioListenerState& state)
		{
			const auto& previous = m_RuntimeAudioListeners[index];
			if (previous.EntityID != state.EntityID || !std::isfinite(timestep) || timestep <= 0.0f)
				return;
			const glm::dvec3 velocity = (glm::dvec3(state.Position) - glm::dvec3(previous.Position)) / static_cast<double>(timestep);
			const double maxVelocity = std::numeric_limits<float>::max();
			if (glm::all(glm::lessThanEqual(glm::abs(velocity), glm::dvec3(maxVelocity))))
				state.Velocity = glm::vec3(velocity);
			else
				report(ListenerInvalidVelocity, state.EntityID, "Movement exceeds the supported velocity range; using zero velocity.");
		};
		for (auto handle : m_Registry.view<TransformComponent, AudioListenerComponent>())
		{
			Entity entity{ handle, this };
			const auto& component = entity.GetComponent<AudioListenerComponent>();
			if (!component.Active || IsInactive(handle))
				continue;
			const UUID id = entity.GetUUID();
			if (component.ListenerIndex < 0 || component.ListenerIndex >= AudioListener::MaxListeners)
			{
				report(ListenerInvalidIndex, id, "Index must be between 0 and 7; listener ignored.");
				continue;
			}
			if (!std::isfinite(component.Weight) || component.Weight < 0.0f || component.Weight > 1.0f)
			{
				report(ListenerInvalidWeight, id, "Weight must be finite and between 0 and 1; listener ignored.");
				continue;
			}
			if (component.Weight == 0.0f)
				continue;

			AudioListenerState state;
			state.EntityID = id;
			state.Weight = component.Weight;
			if (!AudioListener::SetTransform(state, GetWorldSpaceTransformMatrix(entity)))
			{
				report(ListenerInvalidTransform, id, "World transform is not finite; listener ignored.");
				continue;
			}
			if (component.UseAttenuationTarget)
			{
				Entity target = TryGetEntityWithUUID(component.AttenuationTarget);
				AudioListenerState targetState;
				if (target && AudioListener::SetTransform(targetState, GetWorldSpaceTransformMatrix(target)))
				{
					state.UseAttenuationPosition = true;
					state.AttenuationPosition = targetState.Position;
				}
				else
					report(ListenerInvalidTarget, id, "Attenuation target is missing or invalid; using the listener position.");
			}

			auto& slot = listeners[component.ListenerIndex];
			if (slot.EntityID != 0)
			{
				report(ListenerDuplicateIndex, id, "Active listeners share an index; the entity with the lowest UUID wins. Assign unique indices.");
				if (static_cast<uint64_t>(slot.EntityID) < static_cast<uint64_t>(id))
					continue;
			}
			trackVelocity(component.ListenerIndex, state);
			slot = state;
		}
		// A scene without an Audio Listener is heard from its camera, moving with it. One that has a
		// listener and switches it off means it.
		if (m_Registry.view<AudioListenerComponent>().empty())
		{
			AudioListenerState state;
			const auto camera = GetPrimaryCameraEntity();
			if (camera && AudioListener::SetTransform(state, GetWorldSpaceTransformMatrix(camera)))
			{
				state.EntityID = camera.GetUUID();
				state.Weight = 1.0f;
				trackVelocity(0, state);
				listeners[0] = state;
			}
		}
		if (AudioListener::GetPrimaryIndex(listeners) < 0)
			report(ListenerMissing, UUID(0), "No active weighted listener or camera; using the world origin until there is one.");
		m_AudioListenerWarnings = warnings;
		m_RuntimeAudioListeners = listeners;
		AudioListener::Apply(listeners);
	}

	void Scene::FinishGeneratedWorlds(bool wait)
	{
		for (auto entity : m_Registry.view<TerrainComponent>())
		{
			TerrainComponent& component = m_Registry.get<TerrainComponent>(entity);
			if (!component.PendingWorld.valid() || (!wait && component.PendingWorld.wait_for(std::chrono::seconds(0)) != std::future_status::ready))
				continue;
			const Ref<Asset> world = component.PendingWorld.get();
			component.PendingWorld = {};
			component.PendingWorldEdits.clear();
			// Unless something else was put there meanwhile. A copy of the scene shares the same terrain.
			if (AssetManager::IsAssetHandleValid(component.Terrain))
				continue;
			component.Terrain = AssetManager::IsAssetHandleValid(world->Handle) ? world->Handle : AssetManager::AddMemoryOnlyAsset(world);
		}
	}

	void Scene::OnRuntimeStart()
	{
		// Physics and scripts need the ground.
		FinishGeneratedWorlds(true);
		m_Dialogue.Clear();
		m_Music.Clear();
		m_MusicOwner = 0;
		AudioScriptBindings::Reset();
		ScriptGlue::ResetInput();
		m_IsRunning = true;
		// Before anything plays: resident banks once per run of the engine, then this scene's own.
		for (const AssetHandle bank : AssetManager::GetAllAssetsWithType<SoundBank>())
			if (const auto asset = AssetManager::GetAsset<SoundBank>(bank); asset && asset->Resident)
				AudioEngine::LoadSoundBank(bank);
		for (const AssetHandle bank : m_SoundBanks)
			AudioEngine::LoadSoundBank(bank);

		OnPhysics2DStart();
		OnPhysics3DStart();
		OnAcousticsStart();
		m_PhysicsAudio.Clear();
		m_Footsteps.clear();
		m_AudioSurfaceTable = nullptr;
		if (const auto project = Project::GetActive())
		{
			std::string preferenceName = project->GetConfig().Name;
			for (char& c : preferenceName)
			{
				if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-'))
					c = '_';
			}
			if (preferenceName.empty())
				preferenceName = "Project";
			const auto preferences = FileSystem::GetPersistentStoragePath() / "AudioAccessibility" / (preferenceName + ".yaml");
			AudioAccessibility::BeginScene(this, project->GetConfig().Audio.Accessibility, preferences,
				[this](const SubtitleEvent& event) { m_Dialogue.PublishCaption(event); });
			const auto& dialogue = project->GetConfig().Audio.Dialogue;
			const std::string language = Localization::GetLanguage(); // a script's choice outlives a scene change
			m_Dialogue.SetLanguage(language);
			if (dialogue.Table)
			{
				Ref<DialogueTable> table;
				if (AssetManager::IsAssetHandleValid(dialogue.Table) && AssetManager::GetAssetType(dialogue.Table) == AssetType::DialogueTable)
					table = AssetManager::GetAsset<DialogueTable>(dialogue.Table);
				m_Dialogue.Configure(table, language, [this](UUID id)
				{
					DialogueSpeaker speaker;
					if (!id)
					{
						speaker.Valid = true;
						return speaker;
					}
					const auto entity = TryGetEntityWithUUID(id);
					if (!entity)
						return speaker;
					speaker.Valid = true;
					speaker.Name = entity.GetComponent<TagComponent>().Tag;
					speaker.Position = glm::vec3(GetWorldSpaceTransformMatrix(entity)[3]);
					if (const auto camera = GetPrimaryCameraEntity())
					{
						const auto clip = camera.GetComponent<CameraComponent>().Camera.GetProjectionMatrix() *
							glm::inverse(GetWorldSpaceTransformMatrix(camera)) * glm::vec4(speaker.Position, 1.0f);
						speaker.IsOffScreen = clip.w <= 0.0f || std::abs(clip.x) > clip.w || std::abs(clip.y) > clip.w || clip.z < 0.0f || clip.z > clip.w;
					}
					return speaker;
				});
			}
			const AssetHandle handle = project->GetConfig().Audio.SurfaceTable;
			if (handle)
			{
				if (AssetManager::IsAssetHandleValid(handle) && AssetManager::GetAssetType(handle) == AssetType::AudioSurfaceTable)
					m_AudioSurfaceTable = AssetManager::GetAsset<AudioSurfaceTable>(handle);
				if (!m_AudioSurfaceTable || !m_AudioSurfaceTable->Validate())
				{
					LUX_CORE_ERROR_TAG("Audio", "Project surface table {} is unavailable or invalid", static_cast<uint64_t>(handle));
					m_AudioSurfaceTable = nullptr;
				}
			}
		}

		if (m_PhysicsScene2D)
			m_PhysicsScene2D->SetRecordContacts(true);
		RefreshInactiveEntities();

		m_RuntimeAudioListeners = {};
		m_AudioListenerWarnings = 0;
		SyncAudioListeners(0.0f);

		for (auto handle : m_Registry.view<TransformComponent, AudioSourceComponent>())
		{
			Entity entity{ handle, this };
			auto& source = entity.GetComponent<AudioSourceComponent>();
			source.ScriptPaused = false;
			if (!source.Enabled || IsInactive(handle))
				continue;
			if (source.Event.IsValid())
				GetOrCreateRuntimeEventInstance(entity, source, GetWorldSpaceTransformMatrix(entity));
			else if (source.LegacyAudio)
				LUX_CORE_ERROR_TAG("Audio", "Entity {0} uses retired raw audio asset {1}. Assign a Sound to its Audio Source", static_cast<uint64_t>(entity.GetUUID()),
					static_cast<uint64_t>(source.LegacyAudio));
			else if (source.Event.HasReference())
				// An FMOD-era source that was never migrated.
				LUX_CORE_ERROR_TAG("Audio", "Entity {0}'s Audio Source has an FMOD event but no Sound, so it is silent. Assign a Sound to it",
					static_cast<uint64_t>(entity.GetUUID()));
		}

		// A duplicated director must never produce a second bed. Choose a stable owner and report it.
		size_t directors = 0;
		for (auto handle : m_Registry.view<IDComponent, MusicDirectorComponent>())
		{
			const UUID id = m_Registry.get<IDComponent>(handle).ID;
			if (!m_MusicOwner || static_cast<uint64_t>(id) < static_cast<uint64_t>(m_MusicOwner))
				m_MusicOwner = id;
			++directors;
		}
		if (directors > 1)
			LUX_CORE_ERROR_TAG("Audio", "Scene has {} music directors; only lowest UUID {} supplies startup settings", directors, static_cast<uint64_t>(m_MusicOwner));
		m_Dialogue.Update(0.0f, m_IsPaused);
		m_Music.Update(m_IsPaused);
		if (m_MusicOwner)
		{
			const auto& config = GetEntityByUUID(m_MusicOwner).GetComponent<MusicDirectorComponent>();
			if (!config.InitialState.empty())
				m_Music.SetState(config.InitialState);
			if (m_Music.SetIntensity(config.Intensity) && config.PlayOnAwake && config.Event.IsValid())
				m_Music.Play(config.Event.GetReference());
		}

		// Scripting: instantiate every script entity and fire OnCreate.
		{
			ScriptEngine& scriptEngine = ScriptEngine::GetMutable();
			scriptEngine.SetCurrentScene(this);

			// Collected first: an OnCreate may create entities.
			std::vector<UUID> scripted;
			for (auto e : m_Registry.view<ScriptComponent>())
				scripted.push_back(Entity{ e, this }.GetUUID());
			for (UUID id : scripted)
				StartScriptInstance(TryGetEntityWithUUID(id));
		}
	}

	void Scene::StartScriptInstance(Entity entity)
	{
		if (!entity || !entity.HasComponent<ScriptComponent>())
			return;

		ScriptEngine& scriptEngine = ScriptEngine::GetMutable();
		const auto& sc = entity.GetComponent<ScriptComponent>();
		if (!scriptEngine.IsValidScript(sc.ScriptID))
		{
			// Without this the entity is skipped here AND every frame in OnUpdateRuntime
			// (which drops entities with no instance), so the script silently never runs.
			LUX_CORE_ERROR("[Scripting] Script '{}' (ID {}) is not present in the loaded app assembly - it will not run. "
				"Rebuild the script project and re-export so the assembly matches the scene.",
				sc.ClassName.empty() ? "<unnamed>" : sc.ClassName, (uint64_t)sc.ScriptID);
			return;
		}

		UUID entityID = entity.GetUUID();
		if (m_ScriptInstances.contains(entityID))
			return;
		if (!m_ScriptStorage.EntityStorage.contains(entityID))
			m_ScriptStorage.InitializeEntityStorage(sc.ScriptID, entityID);

		CSharpObject instance = scriptEngine.Instantiate(entityID, m_ScriptStorage, (uint64_t)entityID);
		m_ScriptInstances[entityID] = instance;

		// Every instance exists from the start, so other scripts can find it; a switched-off one
		// defers OnCreate to its first enabled frame (OnUpdateRuntime).
		if (!sc.Enabled || IsInactive(entity))
			m_PendingScriptCreates.insert(entityID);
		else if (scriptEngine.GetScriptMetadata(sc.ScriptID).HasMethod("OnCreate"))
			instance.Invoke("OnCreate");
	}

	void Scene::StartSpawnedHierarchy(Entity root)
	{
		std::vector<UUID> spawned{ root.GetUUID() };
		for (size_t i = 0; i < spawned.size(); i++)
		{
			if (Entity entity = TryGetEntityWithUUID(spawned[i]))
				spawned.insert(spawned.end(), entity.Children().begin(), entity.Children().end());
		}

		RefreshInactiveEntities();
		if (m_PhysicsScene)
		{
			for (UUID id : spawned)
			{
				Entity entity = TryGetEntityWithUUID(id);
				if (!entity)
					continue;
				if (entity.HasComponent<CharacterControllerComponent>())
					m_PhysicsScene->CreateCharacterController(entity);
				else if (entity.HasAny<BoxColliderComponent, SphereColliderComponent, CapsuleColliderComponent, MeshColliderComponent>())
					m_PhysicsScene->CreateBody(entity);
			}
		}
		if (m_PhysicsScene2D)
		{
			for (UUID id : spawned)
			{
				if (Entity entity = TryGetEntityWithUUID(id))
					m_PhysicsScene2D->CreateBody(entity);
			}
			for (UUID id : spawned)
			{
				if (Entity entity = TryGetEntityWithUUID(id))
					m_PhysicsScene2D->CreateJoint(entity);
			}
		}

		// Scripts last, so OnCreate finds the physics it may use. Simulate runs no scripts.
		if (m_IsRunning)
		{
			for (UUID id : spawned)
				StartScriptInstance(TryGetEntityWithUUID(id));
		}
	}

	void Scene::OnRuntimeStop()
	{
		m_IsRunning = false;
		// In the editor a script's choices last one Play session.
		if (!Application::IsRuntime())
			PlayerSettings::Close();
		m_ParticleStates.clear();

		OnAcousticsStop();
		OnPhysics3DStop();
		OnPhysics2DStop();

		ReleaseAllRuntimeAudio();
		for (const AssetHandle bank : m_SoundBanks)
			AudioEngine::UnloadSoundBank(bank);
		AudioEngine::ReleaseUnusedClips();

		// Scripts' rumble, trigger and light effects must not outlive Play (a trigger would stay stiff in the editor).
		Input::ResetGamepadTriggerEffects();
		Input::StopGamepadRumble();
		Input::ResetGamepadLights();

		m_Registry.view<NativeScriptComponent>().each([](auto, auto& nsc)
			{
				if (nsc.Instance)
				{
					nsc.Instance->OnDestroy();
					if (nsc.DestroyScript)
						nsc.DestroyScript(&nsc);
					else
						delete nsc.Instance;  // Fallback delete if DestroyScript is null
					nsc.Instance = nullptr;
				}
			});

		m_RuntimeAudioListeners = {};
		AudioListener::Apply(m_RuntimeAudioListeners);

		// Scripting: fire OnDestroy and tear down live managed instances (values stay in storage).
		{
			ScriptEngine& scriptEngine = ScriptEngine::GetMutable();
			// The game ends here unless a scene change hands it on: tell the scripts while they still exist.
			if (!m_HandedOver)
				ScriptGlue::EndApplication(true);
			for (auto& [entityID, instance] : m_ScriptInstances)
			{
				auto it = m_ScriptStorage.EntityStorage.find(entityID);
				if (it == m_ScriptStorage.EntityStorage.end())
					continue;

				if (!m_PendingScriptCreates.contains(entityID) && scriptEngine.IsValidScript(it->second.ScriptID) &&
					scriptEngine.GetScriptMetadata(it->second.ScriptID).HasMethod("OnDestroy"))
					instance.Invoke("OnDestroy");

				scriptEngine.DestroyInstance(entityID, m_ScriptStorage);
			}
			m_ScriptInstances.clear();
			scriptEngine.ReleaseInstances();
			m_PendingScriptCreates.clear();
			AudioScriptBindings::Reset();
			ScriptGlue::ResetInput();
			UIScriptBindings::Reset(); // handlers belong to this scene's entities, which a reload of the same scene would reuse
			if (!m_HandedOver)
				ScriptGlue::ResetScheduler();
			scriptEngine.SetCurrentScene(nullptr);
		}
	}

	void Scene::OnSimulationStart()
	{
		FinishGeneratedWorlds(true);
		OnPhysics2DStart();
		OnPhysics3DStart();
	}

	void Scene::OnSimulationStop()
	{
		OnPhysics3DStop();
		OnPhysics2DStop();
	}

	namespace
	{
		// Advances every SkeletonComponent that plays a clip by `ts` and evaluates its pose once, into the
		// component's State (the render sync and "read bone transform" read it from there). `play` is true in a
		// running scene, where an entity that carries its root motion is moved; the editor preview animates the
		// pose only, so editing never moves or dirties an entity. `onlyMissingPose` evaluates just the components
		// that have no pose yet (a frame that renders before any update has run). Main thread only (it writes components).
		using AnimationEventSink = std::function<void(entt::entity, const FiredAnimationEvent&)>;

		void AdvanceAnimators(entt::registry& registry, float ts, bool play, bool paused, bool onlyMissingPose = false, const AnimationEventSink& onEvent = {},
			const std::function<bool(entt::entity, float)>& isDue = {})
		{
			auto skeletonView = registry.view<SkeletonComponent>();
			for (auto entity : skeletonView)
			{
				SkeletonComponent& component = skeletonView.get<SkeletonComponent>(entity);
				if (!component.Enabled || (!component.Clip && !component.Graph) || (onlyMissingPose && !component.State.ModelPose.empty()))
					continue;
				Ref<Skeleton> skeleton = AssetManager::GetAsset<Skeleton>(component.SkeletonAsset);
				if (!skeleton || skeleton->IsEmpty())
					continue;

				AnimatorState& state = component.State;
				if (!state.Initialized || state.PlayMode != play)
				{
					ResetAnimator(state, component.StartTime, component.PlayOnStart);
					state.PlayMode = play;
				}

				// A distant animator waits some frames, then advances by all the time it skipped.
				if (isDue && component.UpdateDistance > 0.0f && !component.RootMotion && state.Attachments.empty()
					&& !state.ModelPose.empty() && !isDue(entity, component.UpdateDistance))
				{
					state.SkippedTime += !paused && state.Playing ? ts : 0.0f;
					state.FiredEvents.clear();
					continue;
				}
				const float step = ts + state.SkippedTime;
				state.SkippedTime = 0.0f;

				// An animation graph chooses what plays: each layer's current state.
				Ref<AnimationGraph> graph = component.Graph ? AssetManager::GetAsset<AnimationGraph>(component.Graph) : nullptr;
				if (component.Graph && (!graph || graph->States.empty()))
					continue;
				if (graph)
					SyncAnimatorGraph(state, graph, component.StartTime);

				// Releasing the transport returns both playback and the held time to authored settings.
				if (!play && !state.PreviewOverride)
				{
					state.Playing = component.PlayOnStart;
					if (!state.Playing)
						state.Time = component.StartTime;
				}

				// One graph transition per layer and update; the fades run inside the animator.
				if (graph && !paused && step > 0.0f && state.Playing)
				{
					std::vector<AnimationPlayhead> playheads;
					const auto playhead = [](const AnimatorTrack& track)
					{
						return AnimationPlayhead{ track.Duration > 0.0f ? track.Time / track.Duration : 0.0f, track.Wrapped };
					};
					playheads.push_back(playhead(state));
					for (const AnimatorTrack& layer : state.Layers)
						playheads.push_back(playhead(layer));

					std::vector<AnimationGraphStep> steps;
					UpdateGraph(*graph, state.Graph, playheads, steps);
					if (steps[0].Transitioned)
					{
						StartCrossFade(state, steps[0].FadeSeconds);
						LUX_CORE_INFO("Animation: graph state '{}'", graph->States[steps[0].State].Name);
					}
					for (size_t i = 1; i < steps.size() && i <= state.Layers.size(); i++)
					{
						if (steps[i].Transitioned)
							StartCrossFade(state.Layers[i - 1], steps[i].FadeSeconds);
					}
				}

				const auto loadMotion = [](const std::vector<std::pair<AssetHandle, float>>& clips)
				{
					AnimationMotion motion;
					for (const auto& [handle, weight] : clips)
					{
						Ref<Animation> clip = AssetManager::GetAsset<Animation>(handle);
						static thread_local std::unordered_set<AssetHandle> reported;
						if (reported.insert(handle).second)
						{
							if (clip)
								LUX_CORE_INFO("Animation: playing clip '{}': {} tracks, {:.2f} s", clip->GetName(), clip->GetTracks().size(), clip->GetDuration());
							else
								LUX_CORE_WARN("Animation: clip {} could not be loaded", static_cast<uint64_t>(handle));
						}
						if (clip)
							motion.push_back({ clip, weight });
					}
					return motion;
				};

				AnimatorSettings settings;
				settings.Speed = component.Speed;
				settings.Loop = component.Loop;
				AnimationMotion motion;
				std::vector<AnimatorLayerInput> layers;
				if (graph)
				{
					const AnimationGraphState& current = graph->States[state.Graph.CurrentState];
					motion = loadMotion(GetStateClips(current, state.Graph.Values));
					settings.Speed *= current.Speed;
					settings.Loop = current.Loop;
					for (size_t i = 0; i < graph->Layers.size(); i++)
					{
						const AnimationGraphLayer& layer = graph->Layers[i];
						const AnimationGraphState& layerState = layer.States[state.Graph.LayerStates[i]];
						AnimatorLayerInput input;
						input.Motion = loadMotion(GetStateClips(layerState, state.Graph.Values));
						input.Speed = component.Speed * layerState.Speed;
						input.Loop = layerState.Loop;
						input.Additive = layer.Additive;
						input.Weight = layer.WeightIndex < state.Graph.Values.size() ? state.Graph.Values[layer.WeightIndex] : layer.Weight;
						input.Mask = MakeBoneMask(*skeleton, layer.Bones);
						layers.push_back(std::move(input));
					}
				}
				else
				{
					motion = loadMotion({ { component.Clip, 1.0f } });
					if (motion.empty())
						continue;
				}
				if (!play && state.PreviewOverride && !state.Playing)
					settings.Loop = false; // The scrubber can hold the exact last key of a looping clip.
				if (component.RootMotion && !motion.empty())
					settings.RootBone = component.RootBone.empty() ? FindRootMotionBone(*skeleton, *motion.front().Clip) : skeleton->GetBoneIndex(component.RootBone);

				const glm::vec3 travel = AdvanceAnimator(state, settings, *skeleton, motion, paused ? 0.0f : step, layers);
				if (onEvent)
				{
					for (const FiredAnimationEvent& event : state.FiredEvents)
						onEvent(entity, event);
				}
				if (play && !paused && component.RootMotion)
				{
					if (TransformComponent* transform = registry.try_get<TransformComponent>(entity))
						transform->Translation += transform->GetRotation() * (travel * transform->Scale);
				}
			}
		}
	}

	void Scene::OnUpdateRuntime(Timestep ts)
	{
		// `ts` is real time (audio, dialogue, accessibility); scripts, physics and animation get the scaled step.
		ScriptGlue::UpdateApplication(m_IsPaused, m_ViewportWidth, m_ViewportHeight);
		const bool simulating = !m_IsPaused || m_StepFrames > 0;
		const Timestep scaledTs = static_cast<float>(ts) * m_Clock.TimeScale;
		m_Clock.UnscaledDelta = static_cast<float>(ts);
		m_Clock.UnscaledElapsed += static_cast<float>(ts);
		m_Clock.Delta = simulating ? static_cast<float>(scaledTs) : 0.0f;
		if (simulating)
		{
			m_Clock.Elapsed += static_cast<float>(scaledTs);
			m_Clock.FrameCount++;
		}

		AdvanceAnimators(m_Registry, scaledTs, true, m_IsPaused, false, [this](entt::entity e, const FiredAnimationEvent& event) { DispatchAnimationEvent(Entity{ e, this }, event); },
			[this](entt::entity e, float distance)
			{
				if (!m_HasViewPosition)
					return true;
				const float away = glm::distance(m_ViewPosition, glm::vec3(GetWorldSpaceTransformMatrix(Entity{ e, this })[3]));
				const uint32_t interval = away <= distance ? 1u : away <= distance * 2.0f ? 2u : 4u;
				// Staggered by entity, so a crowd does not all update on the same frame.
				return (m_Clock.FrameCount + (uint32_t)e) % interval == 0;
			});
		ApplyBoneAttachments();
		RefreshInactiveEntities();
		if (simulating)
		{
			UpdateSpriteAnimators(scaledTs);
			UpdateParticles(scaledTs, false);
			m_WaterClock += static_cast<float>(scaledTs);
		}
		AudioScriptBindings::Update(m_IsPaused);
		ScriptGlue::UpdateInput();
		UpdateUI(ts);
		AudioAccessibilityView accessibilityView;
		if (const auto* listener = GetPrimaryAudioListener())
		{
			accessibilityView.Position = listener->Position;
			accessibilityView.Forward = listener->Forward;
			accessibilityView.Up = listener->Up;
		}
		if (const auto camera = GetPrimaryCameraEntity())
		{
			const auto transform = GetWorldSpaceTransformMatrix(camera);
			accessibilityView.HasCamera = true;
			accessibilityView.ViewProjection = camera.GetComponent<CameraComponent>().Camera.GetProjectionMatrix() * glm::inverse(transform);
		}
		AudioAccessibility::Update(this, ts, m_IsPaused, m_Dialogue.GetLanguage(), accessibilityView, m_Dialogue.IsDescribing());
		m_Dialogue.Update(ts, m_IsPaused);
		m_Music.Update(m_IsPaused);
		if (!m_IsPaused || m_StepFrames-- > 0)
		{
			// This frame's script lines replace the last frame's; timed ones age.
			m_DebugLinesFrame.clear();
			std::erase_if(m_DebugLinesTimed, [&](ScriptDebugLine& line) { return (line.Remaining -= (float)ts) <= 0.0f; });

			// Update scripts
			{
				ScriptEngine& scriptEngine = ScriptEngine::GetMutable();
				auto view = m_Registry.view<ScriptComponent>();
				for (auto e : view)
				{
					Entity entity = { e, this };
					UUID entityID = entity.GetUUID();
					auto it = m_ScriptInstances.find(entityID);
					if (it == m_ScriptInstances.end())
						continue;

					const auto& sc = entity.GetComponent<ScriptComponent>();
					if (!sc.Enabled || IsInactive(e))
						continue;

					const auto& metadata = scriptEngine.GetScriptMetadata(sc.ScriptID);
					if (m_PendingScriptCreates.erase(entityID) && metadata.HasMethod("OnCreate"))
						it->second.Invoke("OnCreate");
					if (metadata.HasMethod("OnUpdate"))
						it->second.Invoke("OnUpdate", static_cast<float>(scaledTs));
				}

				m_Registry.view<NativeScriptComponent>().each([=](auto entity, auto& nsc)
					{
						if (!nsc.Enabled || IsInactive(entity))
							return;
						if (!nsc.Instance)
						{
							const auto named = GetNativeScripts().find(nsc.ScriptName);
							const auto instantiate = nsc.InstantiateScript ? nsc.InstantiateScript
								: named != GetNativeScripts().end() ? named->second : nullptr;
							if (!instantiate)
								return;

							nsc.Instance = instantiate();
							if (!nsc.Instance)
								return;

							nsc.Instance->m_Entity = Entity{ entity, this };
							nsc.Instance->OnCreate();
						}

						nsc.Instance->OnUpdate(scaledTs);
					});
			}

			// Timers and coroutines run after every OnUpdate, as in Unity.
			ScriptGlue::UpdateScheduler(static_cast<float>(scaledTs), static_cast<float>(ts));

			StepPhysics(scaledTs, true);
			UpdatePhysicsAudio(static_cast<float>(ts)); // drains this frame's contact events
			DispatchCollisionEvents();

			SyncAudioListeners(m_IsPaused ? 0.0f : static_cast<float>(ts));

			for (auto handle : m_Registry.view<TransformComponent, AudioSourceComponent>())
			{
				Entity entity{ handle, this };
				const auto& source = entity.GetComponent<AudioSourceComponent>();
				// Switching a source back on starts its event again, honouring PlayOnAwake.
				if (source.Event.IsValid() && source.Enabled && !IsInactive(handle))
					GetOrCreateRuntimeEventInstance(entity, source, GetWorldSpaceTransformMatrix(entity), true, static_cast<float>(ts));
				else if (m_RuntimeEventInstances.contains(entity.GetUUID()))
					ReleaseRuntimeAudio(entity);
			}

			SyncAudioGeometry();
			// Soundwave's reverb from the previous update; zones layer over it.
			UpdateAudioZones(static_cast<float>(ts), m_SceneAcoustics.GetKernel().GetReverb() != nullptr);

			const AudioListenerState fallback;
			const AudioListenerState* primaryListener = GetPrimaryAudioListener();
			const auto& listener = primaryListener ? *primaryListener : fallback;
			const glm::vec3 acousticListener = listener.UseAttenuationPosition ? listener.AttenuationPosition : listener.Position;
			Timer acousticsTimer;
			m_SceneAcoustics.Update(*this, static_cast<float>(ts), {acousticListener.x,acousticListener.y,acousticListener.z});
			AudioPerformance::SubmitScene(acousticsTimer.ElapsedMillis(), GetCulledAudioSourceCount(), true);
			if (m_SceneAcoustics.GetKernel().IsRaycastComparisonEnabled())
				UpdateAudioOcclusion(static_cast<float>(ts), acousticListener);
			float reverbSend = m_SceneAcoustics.GetKernel().GetReverbSend();
			float zoneWeight = 0.0f, zoneSend = 0.0f;
			for (const auto& zone : m_AudioZoneInputs)
			{
				const auto* response = m_SceneAcoustics.GetKernel().GetZoneReverb(zone.ID);
				if (!response)
					continue;
				const float weight = m_AudioZones.GetWeight(zone.ID);
				zoneWeight += weight;
				zoneSend += weight * response->Send;
			}
			if (zoneWeight > 0.0f)
				reverbSend += std::min(zoneWeight, 1.0f) * (zoneSend / zoneWeight - reverbSend);
			const float zoneReverbGain = m_AudioZones.GetRaytracedReverbGain();


			m_Registry.view<TransformComponent, AudioSourceComponent>().each([&](entt::entity entityHandle, TransformComponent&, AudioSourceComponent& source)
			{
				Entity entity{entityHandle,this};
				const UUID id = entity.GetUUID();
				if (!source.Event.IsValid() || !source.Enabled || IsInactive(entityHandle) || IsAudioSourceCulled(id))
				{
					m_AppliedAudioOcclusion.erase(id);
					m_AppliedAudioReverbSend.erase(id);
					return;
				}
				AudioEventAcoustics acoustics;
				acoustics.OcclusionGainLF = m_SceneAcoustics.GetKernel().GetGainLF(id);
				const float focus = m_SceneAcoustics.GetKernel().GetFocusedReflectionSend(id);
				acoustics.ReverbSend = (reverbSend + (1.0f - reverbSend) * focus) * zoneReverbGain;
				m_AppliedAudioOcclusion[id] = acoustics.OcclusionGainLF;
				m_AppliedAudioReverbSend[id] = acoustics.ReverbSend;
				if (auto instance = GetRuntimeEventInstance(id))
					instance->SetAcoustics(acoustics);
			});
			std::erase_if(m_AppliedAudioOcclusion, [&](const auto& item) { return !m_RuntimeEventInstances.contains(item.first); });
			std::erase_if(m_AppliedAudioReverbSend, [&](const auto& item) { return !m_RuntimeEventInstances.contains(item.first); });
		}
		else if (m_IsPaused)
		{
			// Paused: game time stands still, real time (WaitForSecondsRealtime, unscaled timers) goes on.
			ScriptGlue::UpdateScheduler(0.0f, static_cast<float>(ts));
			SyncAudioListeners(0.0f);
			UpdateAudioZones(0.0f, false);
			UpdatePhysicsAudio(0.0f);
			DispatchCollisionEvents();

			for (auto& [id, event] : m_RuntimeEventInstances)
			{
				if (auto instance = event.GetInstance())
					instance->SetScenePaused(true);
			}
		}

		for (auto& func : m_PostUpdateQueue)
			func();
		m_PostUpdateQueue.clear();
	}

	void Scene::UpdateParticles(Timestep ts, bool editorPreview)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		auto view = m_Registry.view<ParticleSystemComponent>();
		if (view.empty())
		{
			m_ParticleStates.clear();
			return;
		}

		const Ref<Project> project = Project::GetActive();
		const bool gpu2D = project && project->GetConfig().SceneRenderer.EnableGPU2DParticles;
		bool collide = false;
		for (auto e : view)
			collide = collide || view.get<ParticleSystemComponent>(e).Settings.Collision;
		if (collide)
			GatherParticleColliders();
		else
		{
			m_ParticleColliders.reset();
			m_ParticleColliders3D = 0;
		}
		for (auto e : view)
		{
			const auto& component = view.get<ParticleSystemComponent>(e);
			const Entity entity{ e, this };
			const UUID id = entity.GetUUID();
			if (!component.Enabled || IsInactive(e) || (editorPreview && !component.PreviewInEditor && id != m_ParticlePreviewEntity))
			{
				if (editorPreview)
					m_ParticleStates.erase(id);
				continue;
			}

			Particles::State* state = GetOrCreateParticleState(entity, component.PlayOnAwake || editorPreview);
			const bool gpu = gpu2D || component.Settings.Mode != Particles::RenderMode::Sprite2D;
			std::span<const Particles::Collider> colliders;
			if (m_ParticleColliders)
			{
				const std::span<const Particles::Collider> all = *m_ParticleColliders;
				colliders = component.Settings.Mode == Particles::RenderMode::Sprite2D ? all.subspan(m_ParticleColliders3D) : all.first(m_ParticleColliders3D);
			}
			glm::mat4 transform = GetWorldSpaceTransformMatrix(entity);
			if (component.FollowCamera)
			{
				if (m_EditorViewPosition && !m_IsRunning)
					transform[3] += glm::vec4(*m_EditorViewPosition, 0.0f);
				else if (const Entity camera = GetPrimaryCameraEntity())
					transform[3] += glm::vec4(glm::vec3(GetWorldSpaceTransformMatrix(camera)[3]), 0.0f);
			}
						// An out-of-range loop pauses unseen.
			if (!editorPreview && !IsParticleSystemNear(component, glm::vec3(transform[3])))
				continue;
			Particles::Step(*state, component.Settings, transform, static_cast<float>(ts), gpu, colliders);
		}

		// A system that lost its component or its entity leaves nothing behind.
		if (m_ParticleStates.size() > view.size())
		{
			std::erase_if(m_ParticleStates, [&](const auto& entry)
			{
				const Entity owner = TryGetEntityWithUUID(entry.first);
				return !owner || !owner.HasComponent<ParticleSystemComponent>();
			});
		}
	}

	bool Scene::IsParticleSystemNear(const ParticleSystemComponent& component, const glm::vec3& position) const
	{
		// Loops only: a one-shot's GPU simulation runs only while it is submitted, so skipping it would lose it.
		return component.FollowCamera || !component.Settings.Looping || !m_HasViewPosition || IsWithinDrawDistance(position, 0.0f, m_ViewPosition, component.MaxDrawDistance);
	}

	void Scene::GatherParticleColliders()
	{
		// shortcut: the first 128 of each kind, box/sphere/capsule only (mesh colliders are left to the GPU's screen collision);
		// cull by distance to the systems if a level needs more.
		constexpr size_t kMax = 128;
		auto colliders = std::make_shared<std::vector<Particles::Collider>>();
		const auto solid = [this](entt::entity e)
		{
			if (IsInactive(e))
				return false;
			const auto* body = m_Registry.try_get<RigidBodyComponent>(e);
			return !body || !body->IsTrigger;
		};
		const auto add = [&](entt::entity e, Particles::Collider collider, size_t limit)
		{
			if (colliders->size() >= limit)
				return;
			// A moving body carries its particles along.
			if (m_PhysicsScene && m_Registry.try_get<RigidBodyComponent>(e))
			{
				if (const Ref<PhysicsBody> body = m_PhysicsScene->GetBody(Entity{ e, this }))
					collider.VelocityBound = glm::vec4(body->GetLinearVelocity(), collider.VelocityBound.w);
			}
			colliders->push_back(collider);
		};
		const auto world = [this](entt::entity e) { return GetWorldSpaceTransformMatrix(Entity{ e, this }); };

		for (auto e : m_Registry.view<BoxColliderComponent>())
			if (solid(e))
			{
				const auto& box = m_Registry.get<BoxColliderComponent>(e);
				if (box.Enabled)
					add(e, Particles::Collider::Box(world(e), box.Offset, box.HalfSize), kMax);
			}
		for (auto e : m_Registry.view<SphereColliderComponent>())
			if (solid(e))
			{
				const auto& sphere = m_Registry.get<SphereColliderComponent>(e);
				if (!sphere.Enabled)
					continue;
				const glm::mat4 transform = world(e);
				const float scale = std::max({ glm::length(glm::vec3(transform[0])), glm::length(glm::vec3(transform[1])), glm::length(glm::vec3(transform[2])) });
				Particles::Collider collider = Particles::Collider::Capsule(transform, sphere.Offset, sphere.Radius, 0.0f);
				collider.AxisX.w = collider.VelocityBound.w = sphere.Radius * scale;
				add(e, collider, kMax);
			}
		for (auto e : m_Registry.view<CapsuleColliderComponent>())
			if (solid(e))
			{
				const auto& capsule = m_Registry.get<CapsuleColliderComponent>(e);
				if (capsule.Enabled)
					add(e, Particles::Collider::Capsule(world(e), capsule.Offset, capsule.Radius, capsule.HalfHeight), kMax);
			}
		m_ParticleColliders3D = static_cast<uint32_t>(colliders->size());

		// 2D colliders, deep along Z, for 2D systems. Their offset is not scaled, as in the physics world.
		const size_t limit2D = colliders->size() + kMax;
		for (auto e : m_Registry.view<BoxCollider2DComponent>())
		{
			const auto& box = m_Registry.get<BoxCollider2DComponent>(e);
			if (IsInactive(e) || !box.Enabled || box.IsTrigger || colliders->size() >= limit2D)
				continue;
			const glm::mat4 transform = world(e);
			Particles::Collider collider = Particles::Collider::Box(transform, glm::vec3(0.0f), glm::vec3(box.Size, 1.0f));
			collider.Center += glm::vec4(glm::vec3(collider.AxisX) * box.Offset.x + glm::vec3(collider.AxisY) * box.Offset.y, 0.0f);
			collider.AxisZ.w = collider.VelocityBound.w = 10000.0f;
			colliders->push_back(collider);
		}
		for (auto e : m_Registry.view<CircleCollider2DComponent>())
		{
			const auto& circle = m_Registry.get<CircleCollider2DComponent>(e);
			if (IsInactive(e) || !circle.Enabled || circle.IsTrigger || colliders->size() >= limit2D)
				continue;
			const glm::mat4 transform = world(e);
			Particles::Collider collider = Particles::Collider::Capsule(transform, glm::vec3(0.0f), 1.0f, 0.0f);
			collider.Center += glm::vec4(glm::vec3(collider.AxisX) * circle.Offset.x + glm::vec3(collider.AxisY) * circle.Offset.y, 0.0f);
			collider.AxisY = glm::vec4(0.0f, 0.0f, 1.0f, 10000.0f); // a cylinder along Z
			collider.AxisX.w = circle.Radius * glm::length(glm::vec3(transform[0]));
			collider.VelocityBound.w = 10000.0f;
			colliders->push_back(collider);
		}
		m_ParticleColliders = std::move(colliders);
	}

	Particles::State* Scene::GetOrCreateParticleState(Entity entity, bool emitting)
	{
		if (!entity || !entity.HasComponent<ParticleSystemComponent>())
			return nullptr;
		auto found = m_ParticleStates.find(entity.GetUUID());
		if (found == m_ParticleStates.end())
		{
			found = m_ParticleStates.emplace(entity.GetUUID(), Particles::MakeState(entity.GetComponent<ParticleSystemComponent>().Seed)).first;
			found->second.Emitting = emitting;
		}
		// Every time, so an edited or swapped graph applies at once.
		const AssetHandle graph = entity.GetComponent<ParticleSystemComponent>().Graph;
		const Ref<Particles::Graph> asset = graph && AssetManager::IsAssetHandleValid(graph) ? AssetManager::GetAsset<Particles::Graph>(graph) : nullptr;
		found->second.Program = asset ? asset->GetCompiled() : nullptr;
		return &found->second;
	}

	Particles::State* Scene::GetParticleState(Entity entity)
	{
		if (!entity)
			return nullptr;
		const auto found = m_ParticleStates.find(entity.GetUUID());
		return found != m_ParticleStates.end() ? &found->second : nullptr;
	}

	void Scene::UpdateSpriteAnimators(Timestep ts)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		auto view = m_Registry.view<SpriteAnimatorComponent, SpriteRendererComponent>();
		for (auto entity : view)
		{
			auto& animator = view.get<SpriteAnimatorComponent>(entity);
			if (!animator.Enabled || !animator.Playing || animator.Clip.empty() || IsInactive(entity))
				continue;

			auto& sprite = view.get<SpriteRendererComponent>(entity);
			const Ref<SpriteSheet> sheet = sprite.Sheet ? AssetManager::GetAsset<SpriteSheet>(sprite.Sheet) : nullptr;
			const int32_t clipIndex = sheet ? sheet->FindClip(animator.Clip) : -1;
			if (clipIndex < 0)
				continue;

			animator.Time += static_cast<float>(ts) * animator.Speed;
			bool finished = false;
			sprite.SpriteIndex = static_cast<int32_t>(SpriteSheet::SampleClip(sheet->Clips[static_cast<size_t>(clipIndex)], animator.Time, finished));
			if (finished)
			{
				animator.Playing = false;
				animator.Finished = true;
			}
		}
	}

	void Scene::OnUpdateSimulation(Timestep ts)
	{
		AdvanceAnimators(m_Registry, ts, true, m_IsPaused, false, [this](entt::entity e, const FiredAnimationEvent& event) { DispatchAnimationEvent(Entity{ e, this }, event); });
		ApplyBoneAttachments();
		RefreshInactiveEntities();
		if (!m_IsPaused || m_StepFrames > 0)
		{
			UpdateSpriteAnimators(ts);
			UpdateParticles(ts, false);
			m_WaterClock += static_cast<float>(ts);
		}
		if (!m_IsPaused || m_StepFrames-- > 0)
		{
			StepPhysics(ts);
			if (m_PhysicsScene)
				m_PhysicsScene->DrainContactEvents(m_PhysicsContactEvents);
		}

		for (auto& func : m_PostUpdateQueue)
			func();
		m_PostUpdateQueue.clear();
	}

	void Scene::OnUpdateEditor(Timestep ts, EditorCamera& camera)
	{
		AdvanceAnimators(m_Registry, ts, false, false);
		m_EditorViewPosition = camera.GetPosition();
		UpdateParticles(ts, true);
		// Render 2D
		RenderScene(camera);

		for (auto& func : m_PostUpdateQueue)
			func();
		m_PostUpdateQueue.clear();
	}

	void Scene::OnViewportResize(uint32_t width, uint32_t height)
	{
		if (m_ViewportWidth == width && m_ViewportHeight == height)
			return;

		m_ViewportWidth = width;
		m_ViewportHeight = height;

		// Resize our non-FixedAspectRatio cameras
		auto view = m_Registry.view<CameraComponent>();
		for (auto entity : view)
		{
			auto& cameraComponent = view.get<CameraComponent>(entity);
			if (!cameraComponent.FixedAspectRatio)
				cameraComponent.Camera.SetViewportSize(width, height);
		}

	}

	void Scene::SetTargetFramebuffer(Ref<Framebuffer> framebuffer)
	{
		m_Renderer2D->SetTargetFramebuffer(framebuffer);
	}

	Entity Scene::GetPrimaryCameraEntity()
	{
		auto view = m_Registry.view<CameraComponent>();
		for (auto entity : view)
		{
			const auto& camera = view.get<CameraComponent>(entity);
			if (camera.Primary && IsEntityActiveInHierarchy(Entity{ entity, this }))
				return Entity{ entity, this };
		}
		return {};
	}

	void Scene::Step(int frames)
	{
		m_StepFrames = frames;
	}

	bool Scene::HasScripts() const
	{
		auto view = m_Registry.view<const ScriptComponent>();
		return view.begin() != view.end();
	}

	Ref<PhysicsScene> Scene::GetPhysicsScene() const
	{
		return m_PhysicsScene;
	}

	AudioSourcePlayback* Scene::GetAudioSourcePlayback(UUID entityID)
	{
		Entity entity = TryGetEntityWithUUID(entityID);
		if (!m_IsRunning || !entity || !entity.HasComponent<AudioSourceComponent>())
			return nullptr;
		GetOrCreateRuntimeEventInstance(entity, entity.GetComponent<AudioSourceComponent>(), GetWorldSpaceTransformMatrix(entity), false);
		return &m_RuntimeEventInstances.at(entityID);
	}

	Ref<AudioEventInstance> Scene::GetOrCreateRuntimeEventInstance(Entity entity, const AudioSourceComponent& source, const glm::mat4& worldTransform, bool allowPlayOnAwake, float timestep)
	{
		auto& playback = m_RuntimeEventInstances[entity.GetUUID()];
		playback.Update(source, worldTransform, m_RuntimeAudioListeners, m_IsPaused, allowPlayOnAwake, timestep);
		return playback.GetInstance();
	}

	Ref<AudioEventInstance> Scene::GetRuntimeEventInstance(UUID entityID) const
	{
		const auto found = m_RuntimeEventInstances.find(entityID);
		if (found == m_RuntimeEventInstances.end())
			return nullptr;
		auto instance = found->second.GetInstance();
		return instance && instance->IsValid() ? instance : nullptr;
	}

	size_t Scene::GetCulledAudioSourceCount() const
	{
		return std::count_if(m_RuntimeEventInstances.begin(), m_RuntimeEventInstances.end(), [](const auto& entry)
		{
			return entry.second.IsCulled();
		});
	}

	bool Scene::IsAudioSourceCulled(UUID entityID) const
	{
		const auto found = m_RuntimeEventInstances.find(entityID);
		return found != m_RuntimeEventInstances.end() && found->second.IsCulled();
	}

	Entity Scene::DuplicateEntity(Entity entity)
	{
		using DuplicateComponents =
			ComponentGroup<TransformComponent, SpriteRendererComponent, SpriteAnimatorComponent, PolygonCollider2DComponent, CapsuleCollider2DComponent, EdgeCollider2DComponent, Joint2DComponent, JointComponent, TilemapComponent, TerrainComponent, CircleRendererComponent, CameraComponent, ScriptComponent,
			NativeScriptComponent, RigidBody2DComponent, BoxCollider2DComponent, CircleCollider2DComponent,
			RigidBodyComponent, CharacterControllerComponent, CompoundColliderComponent, BoxColliderComponent, SphereColliderComponent, CapsuleColliderComponent, MeshColliderComponent, TextComponent, UICanvasComponent, UIElementComponent, UIImageComponent, UITextComponent, UIWidgetComponent, ParticleSystemComponent,
			MeshComponent, MeshTagComponent, PrefabComponent, StaticMeshComponent, SkeletonComponent, SubmeshComponent,
			DirectionalLightComponent, PointLightComponent, SpotLightComponent, AreaLightComponent, SkyLightComponent, ReflectionProbeComponent, DecalComponent, FogVolumeComponent, WaterComponent, WindComponent, GrassPusherComponent, TreeComponent, LightningComponent, VolumetricCloudComponent,
			AudioSourceComponent, AudioListenerComponent, AudioSurfaceComponent, AudioZoneComponent, AudioPortalComponent, MusicDirectorComponent,
			FolderComponent>;

		// A scene has one set of sky clouds.
		if (!entity || entity.HasComponent<CloudLayerComponent>())
			return {};

		std::unordered_map<UUID, UUID> entityMap;
		std::function<Entity(Entity, Entity)> duplicateHierarchy;
		duplicateHierarchy = [&](Entity source, Entity parent) -> Entity
		{
			Entity destination = CreateEntity(source.GetName());
			CopyComponentIfExists(DuplicateComponents{}, destination, source);
			m_ScriptStorage.CopyEntityFields(source.GetUUID(), m_ScriptStorage, destination.GetUUID());
			entityMap[source.GetUUID()] = destination.GetUUID();

			// TagComponent isn't in DuplicateComponents (name is set above); carry the lock/label/active state.
			const auto& srcTag = source.GetComponent<TagComponent>();
			auto& dstTag = destination.GetComponent<TagComponent>();
			dstTag.Locked = srcTag.Locked;
			dstTag.LabelColor = srcTag.LabelColor;
			dstTag.Active = srcTag.Active;
			dstTag.UserTag = srcTag.UserTag;

			if (parent)
				ParentEntity(destination, parent);

			// A copy: duplicating a child creates entities in this registry, which can reallocate the pool the
			// live Children() vector sits in and left this loop reading freed memory (the second child was lost).
			for (const UUID childID : std::vector<UUID>(source.Children()))
			{
				Entity child = TryGetEntityWithUUID(childID);
				if (child)
					duplicateHierarchy(child, destination);
			}

			return destination;
		};

		Entity root = duplicateHierarchy(entity, {});
		RemapAudioListenerTargets(entityMap, false);
		return root;
	}

	Entity Scene::DuplicateRuntimeEntity(Entity entity)
	{
		const bool live = m_IsRunning || m_PhysicsScene;
		m_SpawningPrefab = live;
		Entity copy = DuplicateEntity(entity);
		if (copy && entity.GetParent())
		{
			copy.SetParent(entity.GetParent());
			SortEntities();
		}
		m_SpawningPrefab = false;
		if (live && copy)
			StartSpawnedHierarchy(copy);
		return copy;
	}

	Entity Scene::Instantiate(Ref<Prefab> prefab, const glm::vec3* translation, const glm::vec3* rotation, const glm::vec3* scale)
	{
		return InstantiateChild(prefab, {}, translation, rotation, scale);
	}

	Entity Scene::InstantiateChild(Ref<Prefab> prefab, Entity parent, const glm::vec3* translation, const glm::vec3* rotation, const glm::vec3* scale)
	{
		if (!prefab || !prefab->m_Entity)
			return {};

		// Play or Simulate: the instance's physics (and in Play its scripts) start once it is whole.
		const bool live = m_IsRunning || m_PhysicsScene;
		m_SpawningPrefab = live;
		Entity root = CreatePrefabEntity(prefab->m_Entity, parent, prefab->Handle, translation, rotation, scale);
		m_SpawningPrefab = false;
		if (live && root)
			StartSpawnedHierarchy(root);
		return root;
	}

	Entity Scene::InstantiatePrefab(Ref<Prefab> prefab)
	{
		return Instantiate(prefab);
	}

	using PrefabInstantiationComponents =
		ComponentGroup<TransformComponent, SpriteRendererComponent, SpriteAnimatorComponent, PolygonCollider2DComponent, CapsuleCollider2DComponent, EdgeCollider2DComponent, Joint2DComponent, JointComponent, TilemapComponent, TerrainComponent, CircleRendererComponent, CameraComponent, ScriptComponent,
		NativeScriptComponent, RigidBody2DComponent, BoxCollider2DComponent, CircleCollider2DComponent,
		RigidBodyComponent, CharacterControllerComponent, CompoundColliderComponent, BoxColliderComponent, SphereColliderComponent, CapsuleColliderComponent, MeshColliderComponent, TextComponent, UICanvasComponent, UIElementComponent, UIImageComponent, UITextComponent, UIWidgetComponent, ParticleSystemComponent,
		MeshComponent, MeshTagComponent, StaticMeshComponent, SkeletonComponent, SubmeshComponent,
		DirectionalLightComponent, PointLightComponent, SpotLightComponent, AreaLightComponent, SkyLightComponent, ReflectionProbeComponent, DecalComponent, FogVolumeComponent, WaterComponent, WindComponent, GrassPusherComponent, TreeComponent, LightningComponent, VolumetricCloudComponent,
		AudioSourceComponent, AudioListenerComponent, AudioSurfaceComponent, AudioZoneComponent, AudioPortalComponent, MusicDirectorComponent, FolderComponent>;

	Entity Scene::ClonePrefabEntity(Entity source, UUID uuid)
	{
		Entity destination = uuid == 0 ? CreateEntity(source.GetName()) : CreateEntityWithUUID(uuid, source.GetName());
		CopyComponentIfExists(PrefabInstantiationComponents{}, destination, source);
		destination.GetComponent<TagComponent>().Active = source.GetComponent<TagComponent>().Active;
		destination.GetComponent<TagComponent>().UserTag = source.GetComponent<TagComponent>().UserTag;
		source.GetScene()->m_ScriptStorage.CopyEntityFields(source.GetUUID(), m_ScriptStorage, destination.GetUUID());
		return destination;
	}

	Entity Scene::CreatePrefabEntity(Entity entity, Entity parent, AssetHandle prefabID, const glm::vec3* translation, const glm::vec3* rotation, const glm::vec3* scale)
	{
		if (!entity)
			return {};

		std::unordered_map<UUID, UUID> entityMap;
		std::function<Entity(Entity, Entity)> instantiateHierarchy;
		instantiateHierarchy = [&](Entity source, Entity destinationParent) -> Entity
			{
				Entity destination = ClonePrefabEntity(source, UUID(0));
				entityMap[source.GetUUID()] = destination.GetUUID();

				// Every entity of the instance links to this prefab asset (the prefab's own entities carry
				// no PrefabComponent, so taking the source's left dropped-in instances unlinked).
				auto& prefabComponent = destination.AddOrReplaceComponent<PrefabComponent>();
				prefabComponent.PrefabID = prefabID;
				prefabComponent.EntityID = source.GetUUID();

				// Children keep their prefab-local transform. (ParentEntity keeps the world transform, and
				// a fresh child's world transform is its local one, so children used to land at their local
				// coordinates in world space whenever the prefab root was not at the origin.)
				if (destinationParent)
					destination.SetParent(destinationParent);

				for (const UUID childID : source.Children())
				{
					Entity child = source.GetScene()->TryGetEntityWithUUID(childID);
					if (child)
						instantiateHierarchy(child, destination);
				}

				return destination;
			};

		Entity root = instantiateHierarchy(entity, {});
		root.GetComponent<PrefabComponent>().Tracked = true;
		if (parent)
			ParentEntity(root, parent);
		RemapAudioListenerTargets(entityMap, true);
		if (translation)
			root.Transform().Translation = *translation;
		if (rotation)
			root.Transform().SetRotationEuler(*rotation);
		if (scale)
			root.Transform().Scale = *scale;
		SortEntities();
		return root;
	}

	void Scene::RemapAudioListenerTargets(const std::unordered_map<UUID, UUID>& entityMap, bool clearExternal)
	{
		// Run after the entire hierarchy exists: a listener may reference a later sibling.
		for (const auto& [sourceID, destinationID] : entityMap)
		{
			Entity destination = TryGetEntityWithUUID(destinationID);
			if (destination && destination.HasComponent<AudioPortalComponent>())
			{
				auto& portal = destination.GetComponent<AudioPortalComponent>();
				for (UUID* target : { &portal.ZoneA, &portal.ZoneB })
				{
					if (auto it = entityMap.find(*target); it != entityMap.end())
						*target = it->second;
					else if (clearExternal && *target != 0)
					{
						LUX_CORE_WARN_TAG("Audio", "Cleared external room {} on cloned portal {}", static_cast<uint64_t>(*target), static_cast<uint64_t>(destinationID));
						*target = 0;
					}
				}
			}
			if (destination && destination.HasComponent<Joint2DComponent>())
			{
				// A joint to another body of the cloned hierarchy follows that body's copy.
				auto& joint = destination.GetComponent<Joint2DComponent>();
				if (const auto it = entityMap.find(joint.ConnectedEntity); it != entityMap.end())
					joint.ConnectedEntity = it->second;
				else if (clearExternal && joint.ConnectedEntity != 0)
				{
					LUX_CORE_WARN_TAG("Physics", "Joint 2D on cloned entity {} was connected outside the prefab hierarchy; it is anchored to the world now", static_cast<uint64_t>(destinationID));
					joint.ConnectedEntity = 0;
				}
			}
			if (destination && destination.HasComponent<JointComponent>())
			{
				auto& joint = destination.GetComponent<JointComponent>();
				if (const auto it = entityMap.find(joint.ConnectedEntity); it != entityMap.end())
					joint.ConnectedEntity = it->second;
				else if (clearExternal && joint.ConnectedEntity != 0)
				{
					LUX_CORE_WARN_TAG("Physics", "Joint on cloned entity {} was connected outside the prefab hierarchy; it is joined to the world now", static_cast<uint64_t>(destinationID));
					joint.ConnectedEntity = 0;
				}
			}
			if (!destination || !destination.HasComponent<AudioListenerComponent>())
				continue;
			auto& listener = destination.GetComponent<AudioListenerComponent>();
			const auto it = entityMap.find(listener.AttenuationTarget);
			if (it != entityMap.end())
				listener.AttenuationTarget = it->second;
			else if (clearExternal && listener.AttenuationTarget != 0)
			{
				LUX_CORE_WARN_TAG("Audio", "Cleared attenuation target {0} on cloned listener {1}: target is outside the prefab hierarchy",
					static_cast<uint64_t>(listener.AttenuationTarget), static_cast<uint64_t>(destinationID));
				listener.AttenuationTarget = 0;
			}
		}
	}

	UUID Scene::MapPrefabEntityReference(UUID target, Entity source, Entity destination)
	{
		if (target == 0 || !source || !destination)
			return UUID(0);
		if (source.GetScene() == destination.GetScene())
			return target;

		Entity targetEntity = source.GetScene()->TryGetEntityWithUUID(target);
		if (!targetEntity)
			return UUID(0);
		if (source.HasComponent<PrefabComponent>())
		{
			// Scene copies/variants preserve UUIDs. Applying a placed instance to an asset must
			// verify the reverse mapping, so a target in another (even nested) instance is rejected.
			if (destination.HasComponent<PrefabComponent>())
				return destination.GetScene()->TryGetEntityWithUUID(target) ? target : UUID(0);
			if (!targetEntity.HasComponent<PrefabComponent>())
				return UUID(0);
			const UUID sourceTarget = targetEntity.GetComponent<PrefabComponent>().EntityID;
			return MapPrefabEntityReference(sourceTarget, destination, source) == target ? sourceTarget : UUID(0);
		}
		if (!destination.HasComponent<PrefabComponent>())
			return destination.GetScene()->TryGetEntityWithUUID(target) ? target : UUID(0);

		// Walk the authored hierarchy and instance together. Ascending solely by PrefabID would
		// merge nested instances of the same asset and map their targets into the wrong instance.
		Entity sourceRoot = source;
		Entity destinationRoot = destination;
		while (Entity parent = sourceRoot.GetParent())
		{
			sourceRoot = parent;
			destinationRoot = destinationRoot.GetParent();
			if (!destinationRoot)
				return UUID(0);
		}
		std::vector<UUID> path;
		while (targetEntity != sourceRoot)
		{
			path.push_back(targetEntity.GetUUID());
			targetEntity = targetEntity.GetParent();
			if (!targetEntity)
				return UUID(0);
		}
		Entity mapped = destinationRoot;
		for (auto step = path.rbegin(); step != path.rend(); ++step)
		{
			Entity childMatch;
			for (UUID childID : mapped.Children())
			{
				Entity child = destination.GetScene()->TryGetEntityWithUUID(childID);
				if (child && child.HasComponent<PrefabComponent>() && child.GetComponent<PrefabComponent>().EntityID == *step)
				{
					childMatch = child;
					break;
				}
			}
			if (!childMatch)
				return UUID(0);
			mapped = childMatch;
		}
		return mapped.GetUUID();
	}

	void Scene::ReconcilePrefabComponents(Entity destination, Entity source)
	{
		if (!destination || !source)
			return;

		// Same set the instantiation path syncs (identity components — ID/Relationship/Tag/Prefab —
		// are deliberately excluded so the link and hierarchy survive a revert/apply). Reconcile,
		// not copy: destination-only components are removed so it matches source exactly.
		using PrefabSyncComponents =
			ComponentGroup<TransformComponent, SpriteRendererComponent, SpriteAnimatorComponent, PolygonCollider2DComponent, CapsuleCollider2DComponent, EdgeCollider2DComponent, Joint2DComponent, JointComponent, TilemapComponent, TerrainComponent, CircleRendererComponent, CameraComponent, ScriptComponent,
			NativeScriptComponent, RigidBody2DComponent, BoxCollider2DComponent, CircleCollider2DComponent,
			RigidBodyComponent, CharacterControllerComponent, CompoundColliderComponent, BoxColliderComponent, SphereColliderComponent, CapsuleColliderComponent, MeshColliderComponent, TextComponent, UICanvasComponent, UIElementComponent, UIImageComponent, UITextComponent, UIWidgetComponent, ParticleSystemComponent,
			MeshComponent, MeshTagComponent, StaticMeshComponent, SkeletonComponent, SubmeshComponent,
			DirectionalLightComponent, PointLightComponent, SpotLightComponent, AreaLightComponent, SkyLightComponent, ReflectionProbeComponent, DecalComponent, FogVolumeComponent, WaterComponent, WindComponent, GrassPusherComponent, TreeComponent, LightningComponent, VolumetricCloudComponent,
			AudioSourceComponent, AudioListenerComponent, AudioSurfaceComponent, AudioZoneComponent, AudioPortalComponent, MusicDirectorComponent, FolderComponent>;

		ReconcileComponents(PrefabSyncComponents{}, destination, source);
		source.GetScene()->m_ScriptStorage.CopyEntityFields(source.GetUUID(), destination.GetScene()->m_ScriptStorage, destination.GetUUID());
		if (destination.HasComponent<AudioPortalComponent>())
		{
			auto& portal = destination.GetComponent<AudioPortalComponent>();
			for (UUID* room : { &portal.ZoneA, &portal.ZoneB })
			{
				const UUID original = *room;
				*room = MapPrefabEntityReference(original, source, destination);
				if (original != 0 && *room == 0)
					LUX_CORE_WARN_TAG("Audio", "Cleared portal room {}: it cannot be mapped into the destination prefab hierarchy", static_cast<uint64_t>(original));
			}
		}
		if (destination.HasComponent<AudioListenerComponent>())
		{
			auto& listener = destination.GetComponent<AudioListenerComponent>();
			const UUID target = listener.AttenuationTarget;
			listener.AttenuationTarget = MapPrefabEntityReference(target, source, destination);
			if (target != 0 && listener.AttenuationTarget == 0)
				LUX_CORE_WARN_TAG("Audio", "Cleared listener attenuation target {0}: it cannot be mapped into the destination prefab hierarchy", static_cast<uint64_t>(target));
		}
	}

	namespace {

		// The parentless entity of a prefab's scene.
		Entity FindPrefabSceneRoot(Scene& prefabScene)
		{
			for (auto handle : prefabScene.GetAllEntitiesWith<IDComponent>())
			{
				Entity entity{ handle, &prefabScene };
				if (!entity.HasParent())
					return entity;
			}
			return {};
		}

		// The instance entities under `entity` that belong to `prefabID`, by prefab entity UUID. Stops at
		// a nested instance of the same prefab, which is an instance of its own.
		void MapPrefabInstance(Entity entity, AssetHandle prefabID, UUID prefabRootID, bool isRoot, std::unordered_map<UUID, Entity>& map)
		{
			if (const auto* prefab = entity.TryGetComponent<PrefabComponent>(); prefab && prefab->PrefabID == prefabID)
			{
				if (!isRoot && prefab->EntityID == prefabRootID)
					return;
				map.emplace(prefab->EntityID, entity);
			}
			for (UUID childID : entity.Children())
			{
				if (Entity child = entity.GetScene()->TryGetEntityWithUUID(childID))
					MapPrefabInstance(child, prefabID, prefabRootID, false, map);
			}
		}

		bool Contains(const std::vector<UUID>& ids, UUID id)
		{
			return std::find(ids.begin(), ids.end(), id) != ids.end();
		}

		// Destroys `doomed`, first moving each one's children that stay to the nearest ancestor that stays.
		void RescueSurvivingChildren(Scene& scene, const std::vector<UUID>& doomed)
		{
			const std::unordered_set<UUID> doomedSet(doomed.begin(), doomed.end());
			for (UUID id : doomed)
			{
				Entity entity = scene.TryGetEntityWithUUID(id);
				if (!entity)
					continue;
				Entity keeper = entity.GetParent();
				while (keeper && doomedSet.contains(keeper.GetUUID()))
					keeper = keeper.GetParent();
				for (UUID childID : std::vector<UUID>(entity.Children()))
				{
					Entity child = scene.TryGetEntityWithUUID(childID);
					if (child && !doomedSet.contains(childID))
						child.SetParent(keeper);
				}
			}
			for (UUID id : doomed)
				scene.DestroyEntity(id, false, false);
		}

	}

	Entity Scene::FindPrefabInstanceRoot(Entity entity)
	{
		const auto* prefab = entity ? entity.TryGetComponent<PrefabComponent>() : nullptr;
		if (!prefab || prefab->PrefabID == 0)
			return {};

		// shortcut: an instance parented directly under another instance of the same prefab reads as
		// part of it; nothing in the editor creates that today.
		Entity root = entity;
		for (Entity parent = entity.GetParent(); parent; parent = parent.GetParent())
		{
			const auto* parentPrefab = parent.TryGetComponent<PrefabComponent>();
			if (!parentPrefab || parentPrefab->PrefabID != prefab->PrefabID)
				break;
			root = parent;
		}
		return root;
	}

	void Scene::RecordPrefabRemoval(Entity entity)
	{
		Entity root = FindPrefabInstanceRoot(entity);
		if (!root || root == entity)
			return;
		auto& removed = root.GetComponent<PrefabComponent>().RemovedEntities;
		const UUID id = entity.GetComponent<PrefabComponent>().EntityID;
		if (!Contains(removed, id))
			removed.push_back(id);
	}

	void Scene::RecordPrefabReparent(Entity entity, Entity newParent)
	{
		Entity root = FindPrefabInstanceRoot(entity);
		if (!root || root == entity || entity.GetParent() == newParent)
			return;
		auto& reparented = root.GetComponent<PrefabComponent>().ReparentedEntities;
		const UUID id = entity.GetComponent<PrefabComponent>().EntityID;
		if (!Contains(reparented, id))
			reparented.push_back(id);
	}

	bool Scene::SyncPrefabInstance(Entity instanceRoot, const Ref<Scene>& prefabScene, const Ref<Scene>& baseline)
	{
		if (!instanceRoot || !prefabScene || !instanceRoot.HasComponent<PrefabComponent>())
			return false;

		// A copy: creating and destroying entities can move component storage.
		PrefabComponent link = instanceRoot.GetComponent<PrefabComponent>();
		Entity prefabRoot = prefabScene->TryGetEntityWithUUID(link.EntityID);
		if (!prefabRoot || prefabRoot.HasParent())
			return false;

		std::unordered_map<UUID, Entity> mapped;
		MapPrefabInstance(instanceRoot, link.PrefabID, link.EntityID, true, mapped);
		bool changed = false;

		// 0. An instance from before edits were recorded: what it lacks or has moved, against the prefab
		// it last matched, was the user's doing. (Ambiguous on scene open, where the current prefab is all
		// there is: a child the prefab gained while the scene was closed reads as deleted. Keeping the
		// scene as the user left it is the safe reading.)
		if (!link.Tracked)
		{
			const Ref<Scene>& reference = baseline ? baseline : prefabScene;
			Entity referenceRoot = reference->TryGetEntityWithUUID(link.EntityID);
			auto& records = instanceRoot.GetComponent<PrefabComponent>();
			std::vector<Entity> queue;
			if (referenceRoot)
				queue.push_back(referenceRoot);
			for (size_t i = 0; i < queue.size(); i++)
			{
				Entity source = queue[i];
				for (UUID childID : source.Children())
				{
					if (Entity child = reference->TryGetEntityWithUUID(childID))
						queue.push_back(child);
				}
				const auto parent = mapped.find(source.GetParentUUID());
				if (source == referenceRoot || parent == mapped.end())
					continue; // the root, or under something already missing
				const auto entity = mapped.find(source.GetUUID());
				if (entity == mapped.end())
					records.RemovedEntities.push_back(source.GetUUID());
				else if (entity->second.GetParent() != parent->second)
					records.ReparentedEntities.push_back(source.GetUUID());
			}
			records.Tracked = true;
			if (!records.RemovedEntities.empty())
				LUX_CORE_WARN_TAG("Prefab", "'{}' was saved before prefab edits were recorded: its {} missing prefab child(ren) are kept deleted. "
					"Restore, in the instance's Prefab section, brings them back.", instanceRoot.GetName(), records.RemovedEntities.size());
			link = records;
			changed = true;
		}

		// 1. Entities the prefab no longer has go; what the user put under them stays.
		std::vector<UUID> gone;
		for (const auto& [id, entity] : mapped)
		{
			if (id != link.EntityID && !prefabScene->TryGetEntityWithUUID(id))
				gone.push_back(entity.GetUUID());
		}
		if (!gone.empty())
		{
			std::erase_if(mapped, [&](const auto& entry) { return Contains(gone, entry.second.GetUUID()); });
			RescueSurvivingChildren(*this, gone);
			changed = true;
		}

		// 2. Entities the prefab gained arrive, parents before children, one entity at a time (a child
		// the prefab moved under a new entity already exists here and is re-parented in step 3).
		std::vector<Entity> queue{ prefabRoot };
		bool added = false;
		for (size_t i = 0; i < queue.size(); i++)
		{
			Entity source = queue[i];
			for (UUID childID : source.Children())
			{
				if (Entity child = prefabScene->TryGetEntityWithUUID(childID))
					queue.push_back(child);
			}

			const UUID id = source.GetUUID();
			if (source == prefabRoot || mapped.contains(id) || Contains(link.RemovedEntities, id) || Contains(link.ReparentedEntities, id))
				continue;
			const auto parent = mapped.find(source.GetParentUUID());
			if (parent == mapped.end())
				continue; // under something the user deleted

			Entity entity = ClonePrefabEntity(source, UUID(0));
			auto& prefabComponent = entity.AddOrReplaceComponent<PrefabComponent>();
			prefabComponent.PrefabID = link.PrefabID;
			prefabComponent.EntityID = id;
			entity.SetParent(parent->second);
			mapped.emplace(id, entity);
			added = true;
		}
		if (added)
		{
			// Listener and portal links of the new entities point into the prefab; aim them at this
			// instance. Existing entities already hold instance UUIDs, which are not keys here.
			std::unordered_map<UUID, UUID> prefabToInstance;
			for (const auto& [id, entity] : mapped)
				prefabToInstance.emplace(id, entity.GetUUID());
			RemapAudioListenerTargets(prefabToInstance, false);
			changed = true;
		}

		// 3. Children follow the prefab's parenting unless the user moved them.
		for (const auto& [id, entity] : mapped)
		{
			if (id == link.EntityID || Contains(link.ReparentedEntities, id))
				continue;
			Entity source = prefabScene->TryGetEntityWithUUID(id);
			const auto parent = source ? mapped.find(source.GetParentUUID()) : mapped.end();
			if (parent != mapped.end() && entity.GetParent() != parent->second)
			{
				Entity child = entity;
				child.SetParent(parent->second);
				changed = true;
			}
		}

		// 4. Siblings follow the prefab's order; children the user added keep their slots.
		for (const auto& [id, mappedParent] : mapped)
		{
			Entity source = prefabScene->TryGetEntityWithUUID(id);
			if (!source)
				continue;
			Entity parent = mappedParent;
			std::vector<UUID> ordered;
			for (UUID childID : source.Children())
			{
				const auto child = mapped.find(childID);
				if (child != mapped.end() && child->second.GetParent() == parent)
					ordered.push_back(child->second.GetUUID());
			}
			size_t next = 0;
			for (UUID& slot : parent.Children())
			{
				if (!Contains(ordered, slot))
					continue;
				if (slot != ordered[next])
				{
					slot = ordered[next];
					changed = true;
				}
				next++;
			}
		}

		// Records about entities the prefab no longer has are moot.
		auto& records = instanceRoot.GetComponent<PrefabComponent>();
		const auto stale = [&](UUID id) { return !prefabScene->TryGetEntityWithUUID(id); };
		changed |= std::erase_if(records.RemovedEntities, stale) > 0;
		changed |= std::erase_if(records.ReparentedEntities, stale) > 0;

		if (changed)
			SortEntities();
		return changed;
	}

	uint32_t Scene::RelinkPrefabInstances(const std::vector<Ref<Prefab>>& prefabs)
	{
		uint32_t linked = 0;
		for (auto handle : GetAllEntitiesWith<PrefabComponent>())
		{
			auto& link = m_Registry.get<PrefabComponent>(handle);
			if (link.PrefabID != 0 || link.EntityID == 0)
				continue;
			for (const Ref<Prefab>& prefab : prefabs)
			{
				if (prefab && prefab->GetScene() && prefab->GetScene()->TryGetEntityWithUUID(link.EntityID))
				{
					link.PrefabID = prefab->Handle;
					linked++;
					break;
				}
			}
		}
		return linked;
	}

	void Scene::SyncAllPrefabInstances()
	{
		// Unlinked instances first (loading every prefab asset only when there are some).
		bool anyUnlinked = false;
		for (auto handle : GetAllEntitiesWith<PrefabComponent>())
		{
			const auto& link = m_Registry.get<PrefabComponent>(handle);
			anyUnlinked |= link.PrefabID == 0 && link.EntityID != 0;
		}
		if (anyUnlinked)
		{
			std::vector<Ref<Prefab>> prefabs;
			for (AssetHandle handle : AssetManager::GetAllAssetsWithType<Prefab>())
			{
				if (Ref<Prefab> prefab = AssetManager::GetAsset<Prefab>(handle))
					prefabs.push_back(prefab);
			}
			if (const uint32_t linked = RelinkPrefabInstances(prefabs))
				LUX_CORE_INFO_TAG("Prefab", "Linked {} entit{} in '{}' back to their prefab", linked, linked == 1 ? "y" : "ies", GetName());
		}

		std::vector<UUID> roots;
		for (auto handle : GetAllEntitiesWith<PrefabComponent>())
		{
			Entity entity{ handle, this };
			if (FindPrefabInstanceRoot(entity) == entity)
				roots.push_back(entity.GetUUID());
		}

		uint32_t synced = 0;
		for (UUID rootID : roots)
		{
			Entity root = TryGetEntityWithUUID(rootID);
			const AssetHandle prefabID = root ? root.GetComponent<PrefabComponent>().PrefabID : AssetHandle(0);
			if (!prefabID || !AssetManager::IsAssetHandleValid(prefabID) || AssetManager::GetAssetType(prefabID) != AssetType::Prefab)
				continue;
			Ref<Prefab> prefab = AssetManager::GetAsset<Prefab>(prefabID);
			if (prefab && prefab->GetScene() && SyncPrefabInstance(root, prefab->GetScene()))
				synced++;
		}
		if (synced > 0)
			LUX_CORE_INFO_TAG("Prefab", "Brought {} prefab instance(s) in '{}' up to date with their prefab's hierarchy", synced, GetName());
	}

	void Scene::PropagatePrefabEdits(AssetHandle prefabID, Ref<Scene> oldPrefab, Ref<Scene> newPrefab)
	{
		if (!oldPrefab || !newPrefab)
			return;

		// Structure first, so the component pass below finds the prefab's entities where they belong.
		if (Entity newRoot = FindPrefabSceneRoot(*newPrefab))
		{
			std::vector<UUID> roots;
			for (auto e : GetAllEntitiesWith<PrefabComponent>())
			{
				Entity entity{ e, this };
				const auto& prefab = entity.GetComponent<PrefabComponent>();
				if (prefab.PrefabID == prefabID && prefab.EntityID == newRoot.GetUUID())
					roots.push_back(entity.GetUUID());
			}
			for (UUID rootID : roots)
				SyncPrefabInstance(TryGetEntityWithUUID(rootID), newPrefab, oldPrefab);
		}

		// Collect first — reconciling adds/removes components, which would invalidate a live view.
		std::vector<UUID> instances;
		for (auto e : GetAllEntitiesWith<PrefabComponent>())
		{
			Entity instance{ e, this };
			if (instance.GetComponent<PrefabComponent>().PrefabID == prefabID)
				instances.push_back(instance.GetUUID());
		}

		for (UUID id : instances)
		{
			Entity instance = TryGetEntityWithUUID(id);
			if (!instance)
				continue;

			const UUID sourceID = instance.GetComponent<PrefabComponent>().EntityID;
			Entity oldSource = oldPrefab->TryGetEntityWithUUID(sourceID);
			Entity newSource = newPrefab->TryGetEntityWithUUID(sourceID);
			if (!oldSource || !newSource)
				continue;

			// A placed root's transform differs from the prefab's — that placement is expected, not a
			// user override, so ignore it when deciding whether to propagate, and preserve it after.
			const bool isRoot = oldSource.GetComponent<RelationshipComponent>().ParentHandle == 0;

			std::unordered_set<std::string> overrides = SceneSerializer::GetOverriddenComponentKeys(instance, oldSource);
			if (isRoot)
				overrides.erase("TransformComponent");

			// Adopt the edited prefab only for instances the user hasn't (otherwise) overridden; a
			// modified instance keeps its values (the user can revert per-component).
			if (!overrides.empty())
				continue;

			const TransformComponent placement = instance.GetComponent<TransformComponent>();
			ReconcilePrefabComponents(instance, newSource);
			if (isRoot)
				instance.AddOrReplaceComponent<TransformComponent>(placement);
		}
	}

	void Scene::AdoptPrefabBaseEdits(Ref<Scene> oldBase, Ref<Scene> newBase)
	{
		if (!oldBase || !newBase)
			return;

		// Structure, from what the base edit changed (every variant is rewritten on each base save, so
		// the old/new difference is the whole story). A variant shares the base's UUIDs.
		{
			// Lost by the base: goes here too, keeping what the variant added under it.
			std::vector<UUID> gone;
			for (auto e : oldBase->GetAllEntitiesWith<IDComponent>())
			{
				const UUID id = Entity{ e, oldBase.Raw() }.GetUUID();
				if (!newBase->TryGetEntityWithUUID(id) && TryGetEntityWithUUID(id))
					gone.push_back(id);
			}
			RescueSurvivingChildren(*this, gone);

			// Gained by the base: cloned with the same UUID under the same parent, parents first.
			std::vector<Entity> queue;
			if (Entity root = FindPrefabSceneRoot(*newBase))
				queue.push_back(root);
			for (size_t i = 0; i < queue.size(); i++)
			{
				Entity source = queue[i];
				for (UUID childID : source.Children())
				{
					if (Entity child = newBase->TryGetEntityWithUUID(childID))
						queue.push_back(child);
				}
				const UUID id = source.GetUUID();
				Entity parent = TryGetEntityWithUUID(source.GetParentUUID());
				if (oldBase->TryGetEntityWithUUID(id) || TryGetEntityWithUUID(id) || !parent)
					continue;
				ClonePrefabEntity(source, id).SetParent(parent);
			}

			// Moved by the base: follows, unless the variant moved it too.
			for (auto e : newBase->GetAllEntitiesWith<IDComponent>())
			{
				Entity source{ e, newBase.Raw() };
				Entity oldSource = oldBase->TryGetEntityWithUUID(source.GetUUID());
				Entity entity = TryGetEntityWithUUID(source.GetUUID());
				Entity parent = TryGetEntityWithUUID(source.GetParentUUID());
				if (oldSource && entity && parent && oldSource.GetParentUUID() != source.GetParentUUID()
					&& entity.GetParentUUID() == oldSource.GetParentUUID())
					entity.SetParent(parent);
			}

			// Siblings follow the base's order; the variant's own children keep their slots.
			for (auto e : newBase->GetAllEntitiesWith<IDComponent>())
			{
				Entity source{ e, newBase.Raw() };
				Entity entity = TryGetEntityWithUUID(source.GetUUID());
				if (!entity)
					continue;
				std::vector<UUID> ordered;
				for (UUID childID : source.Children())
				{
					if (Entity child = TryGetEntityWithUUID(childID); child && child.GetParent() == entity)
						ordered.push_back(childID);
				}
				size_t next = 0;
				for (UUID& slot : entity.Children())
				{
					if (Contains(ordered, slot))
						slot = ordered[next++];
				}
			}
			SortEntities();
		}

		// A variant shares the base's UUIDs, so match entities directly (no PrefabComponent). Unlike
		// an instance, a variant isn't "placed", so the transform is treated like any other component.
		std::vector<UUID> entities;
		for (auto e : GetAllEntitiesWith<IDComponent>())
			entities.push_back(Entity{ e, this }.GetUUID());

		for (UUID id : entities)
		{
			Entity entity = TryGetEntityWithUUID(id);
			Entity oldSource = oldBase->TryGetEntityWithUUID(id);
			Entity newSource = newBase->TryGetEntityWithUUID(id);
			if (!entity || !oldSource || !newSource)
				continue;

			if (SceneSerializer::GetOverriddenComponentKeys(entity, oldSource).empty())
				ReconcilePrefabComponents(entity, newSource);
		}
	}

	Entity Scene::InstantiateMesh(Ref<Mesh> mesh)
	{
		if (!mesh)
			return {};

		Entity entity = CreateEntity("Mesh");
		entity.AddComponent<MeshComponent>(mesh->Handle);
		return entity;
	}

	Entity Scene::InstantiateStaticMesh(Ref<StaticMesh> mesh)
	{
		if (!mesh)
			return {};

		Entity entity = CreateEntity("Static Mesh");
		entity.AddComponent<StaticMeshComponent>(mesh->Handle);
		return entity;
	}

	Entity Scene::FindEntityByName(std::string_view name)
	{
		auto view = m_Registry.view<TagComponent>();
		for (auto entity : view)
		{
			const TagComponent& tc = view.get<TagComponent>(entity);
			if (tc.Tag == name)
				return Entity{ entity, this };
		}
		return {};
	}

	Entity Scene::GetEntityByUUID(UUID uuid) const
	{
		if (m_EntityMap.find(uuid) != m_EntityMap.end())
			return { m_EntityMap.at(uuid), const_cast<Scene*>(this) };

		return {};
	}

	Entity Scene::GetEntityWithUUID(UUID uuid) const
	{
		Entity entity = TryGetEntityWithUUID(uuid);
		LUX_CORE_ASSERT(entity, "Entity does not exist!");
		return entity;
	}

	Entity Scene::TryGetEntityWithUUID(UUID uuid) const
	{
		return GetEntityByUUID(uuid);
	}

	Entity Scene::TryGetEntityWithTag(const std::string& tag)
	{
		auto view = m_Registry.view<TagComponent>();
		for (auto entity : view)
		{
			if (view.get<TagComponent>(entity).Tag == tag)
				return { entity, this };
		}
		return {};
	}

	glm::mat4 Scene::GetWorldSpaceTransformMatrix(Entity entity) const
	{
		if (!entity || !entity.HasComponent<TransformComponent>())
			return glm::mat4(1.0f);

		glm::mat4 transform = entity.GetComponent<TransformComponent>().GetTransform();

		if (entity.HasComponent<RelationshipComponent>())
		{
			const auto& relationship = entity.GetComponent<RelationshipComponent>();
			if (relationship.ParentHandle != 0)
			{
				Entity parent = GetEntityByUUID(relationship.ParentHandle);
				if (parent)
					transform = GetWorldSpaceTransformMatrix(parent) * transform;
			}
		}

		return transform;
	}

	TransformComponent Scene::GetWorldSpaceTransform(Entity entity) const
	{
		TransformComponent transform;
		transform.SetTransform(GetWorldSpaceTransformMatrix(entity));
		return transform;
	}

	void Scene::ConvertToLocalSpace(Entity entity)
	{
		Entity parent = entity.GetParent();
		if (!parent)
			return;

		const glm::mat4 parentTransform = GetWorldSpaceTransformMatrix(parent);
		const glm::mat4 localTransform = glm::inverse(parentTransform) * GetWorldSpaceTransformMatrix(entity);
		entity.Transform().SetTransform(localTransform);
	}

	void Scene::ConvertToWorldSpace(Entity entity)
	{
		entity.Transform().SetTransform(GetWorldSpaceTransformMatrix(entity));
	}

	void Scene::ParentEntity(Entity entity, Entity parent)
	{
		if (!entity || !parent || entity == parent || parent.IsDescendantOf(entity))
			return;

		const glm::mat4 worldTransform = GetWorldSpaceTransformMatrix(entity);
		entity.SetParent(parent);
		entity.Transform().SetTransform(glm::inverse(GetWorldSpaceTransformMatrix(parent)) * worldTransform);
		SortEntities();
	}

	void Scene::UnparentEntity(Entity entity, bool convertToWorldSpace)
	{
		if (!entity)
			return;

		glm::mat4 worldTransform = GetWorldSpaceTransformMatrix(entity);
		entity.SetParent({});
		if (convertToWorldSpace)
			entity.Transform().SetTransform(worldTransform);
		SortEntities();
	}

	std::vector<UUID> Scene::GetAllChildren(Entity entity) const
	{
		std::vector<UUID> result;
		if (!entity || !entity.HasComponent<RelationshipComponent>())
			return result;

		for (UUID childID : entity.Children())
		{
			result.emplace_back(childID);
			Entity child = TryGetEntityWithUUID(childID);
			if (!child)
				continue;

			std::vector<UUID> grandchildren = GetAllChildren(child);
			result.insert(result.end(), grandchildren.begin(), grandchildren.end());
		}

		return result;
	}

	bool Scene::IsEntityActiveInHierarchy(Entity entity) const
	{
		for (Entity current = entity; current; current = current.GetParent())
		{
			if (!current.GetComponent<TagComponent>().Active)
				return false;
		}
		return true;
	}

	void Scene::SetEntityActive(Entity entity, bool active)
	{
		entity.GetComponent<TagComponent>().Active = active;
		RefreshInactiveEntities();
	}

	void Scene::RefreshInactiveEntities() const
	{
		m_InactiveEntities.clear();
		auto view = m_Registry.view<const TagComponent>();
		for (auto e : view)
		{
			if (view.get<const TagComponent>(e).Active)
				continue;

			m_InactiveEntities.insert(e);
			for (UUID childID : GetAllChildren(Entity{ e, const_cast<Scene*>(this) }))
			{
				if (Entity child = TryGetEntityWithUUID(childID))
					m_InactiveEntities.insert((entt::entity)child);
			}
		}
	}

	void Scene::CopyTo(Ref<Scene>& target)
	{
		if (!target)
			target = Ref<Scene>::Create();

		target->m_Registry.clear();
		target->m_EntityMap.clear();
		target->m_Name = m_Name;
		target->m_ViewportWidth = m_ViewportWidth;
		target->m_ViewportHeight = m_ViewportHeight;
		target->m_SoundBanks = m_SoundBanks;
		target->m_PostProcessSettings = m_PostProcessSettings;
		target->m_PathTracingSettings = m_PathTracingSettings;
		target->m_RayTracedGISettings = m_RayTracedGISettings;
		target->m_RayTracingSettings = m_RayTracingSettings;

		std::unordered_map<UUID, entt::entity> enttMap;
		// A view iterates newest-first, so create in reverse to keep this scene's iteration order.
		auto idView = m_Registry.view<IDComponent>();
		const std::vector<entt::entity> srcEntities(idView.begin(), idView.end());
		for (auto entity : srcEntities | std::views::reverse)
		{
			UUID uuid = m_Registry.get<IDComponent>(entity).ID;
			const auto& tag = m_Registry.get<TagComponent>(entity);
			Entity newEntity = target->CreateEntityWithID(uuid, tag.Tag, false);
			newEntity.GetComponent<TagComponent>().Active = tag.Active;
			newEntity.GetComponent<TagComponent>().UserTag = tag.UserTag;
			enttMap[uuid] = (entt::entity)newEntity;
		}

		CopyComponent(AllComponents{}, target->m_Registry, m_Registry, enttMap);
		m_ScriptStorage.CopyTo(target->m_ScriptStorage);
		target->SortEntities();
	}

	void Scene::SortEntities()
	{
		m_Registry.sort<IDComponent>([](const entt::entity lhs, const entt::entity rhs)
		{
			return (uint32_t)lhs < (uint32_t)rhs;
		});
	}

	void Scene::OnPhysics2DStart()
	{
		m_PhysicsScene2D = CreateScope<PhysicsScene2D>(this);
		m_PhysicsScene2D->Start();
	}

	void Scene::OnPhysics2DStop()
	{
		if (m_PhysicsScene2D)
		{
			m_PhysicsScene2D->Stop();
			m_PhysicsScene2D.reset();
		}
	}

	void Scene::OnPhysics3DStart()
	{
		m_PhysicsScene = PhysicsSystem::CreateScene(this);
		if (m_PhysicsScene)
			m_PhysicsScene->Start();
	}

	void Scene::OnPhysics3DStop()
	{
		if (m_PhysicsScene)
		{
			m_PhysicsScene->Stop();
			m_PhysicsScene.reset();
		}
	}

	void Scene::SyncAudioGeometry()
	{
		m_SceneAcoustics.Sync(*this);
		LUX_PROFILE_FUNCTION_AUTO;
		m_AudioGeometryInputs.clear();
		// These inputs feed only the physics-ray comparison; without it this per-collider capture is waste.
		if (!m_SceneAcoustics.GetKernel().IsRaycastComparisonEnabled())
			return;
		for (auto handle : m_Registry.view<TransformComponent, MeshColliderComponent>())
		{
			Entity entity{ handle, this };
			const auto& collider = entity.GetComponent<MeshColliderComponent>();
			if (!collider.Enabled)
				continue;
			if (collider.AcousticMotion == AcousticGeometryMode::Disabled)
				continue;
			AudioGeometryInput input;
			input.Entity = entity.GetUUID();
			input.Mode = collider.AcousticMotion;
			input.Mesh = ResolveMeshColliderHandle(entity, collider);
			input.Submesh = collider.SubmeshIndex;
			input.Material = ResolveAcousticMaterial(entity);
			input.Transform = GetWorldSpaceTransformMatrix(entity);
			m_AudioGeometryInputs.push_back(input);
		}
		for (auto handle : m_Registry.view<TransformComponent, AudioPortalComponent>())
		{
			Entity entity{ handle, this };
			const auto& portal = entity.GetComponent<AudioPortalComponent>();
			if (!portal.Enabled)
				continue;
			AudioGeometryInput input;
			input.Entity = entity.GetUUID();
			input.Portal = true;
			input.Mode = AcousticGeometryMode::Dynamic;
			input.Material = portal.Material;
			input.Transform = GetWorldSpaceTransformMatrix(entity);
			input.HalfExtents = portal.HalfExtents;
			input.Open = portal.Open;
			m_AudioGeometryInputs.push_back(input);
		}
	}

	void Scene::OnAcousticsStart()
	{
		const auto project = Project::GetActive();
		const AcousticMaterialSettings materials = project ? project->GetConfig().Audio.AcousticMaterials : AcousticMaterialSettings{};
		const AudioOcclusionSettings occlusion = project ? project->GetConfig().Audio.Occlusion : AudioOcclusionSettings{};
		LUX_CORE_VERIFY(m_SceneAcoustics.Start(materials, occlusion), "Cannot start Soundwave with invalid project settings");
		m_AudioOcclusion.Configure(materials, occlusion);
		SyncAudioGeometry();
	}

	AcousticMaterial Scene::ResolveAcousticMaterial(Entity entity) const
	{
		AcousticMaterial material = AcousticMaterial::Default;
		if (const auto* surface = entity.TryGetComponent<AudioSurfaceComponent>())
			material = surface->Material;
		else if (const auto* collider = entity.TryGetComponent<MeshColliderComponent>())
		{
			material = collider->Acoustic;
			if (collider->AcousticFromMaterial)
			{
				const int32_t inherited = GetRenderMaterialAcousticTag(entity, *collider);
				if (inherited >= 0)
					material = static_cast<AcousticMaterial>(inherited);
			}
		}
		return IsValidAcousticMaterial(material) ? material : AcousticMaterial::Default;
	}

	// The acoustic tag on the render material the collider's submesh draws with (the collider's
	// selected submesh, else the mesh's first), or -1. Uses the entity's own Static Mesh, since the
	// render material belongs to what is drawn, not to a separate collider asset.
	int32_t Scene::GetRenderMaterialAcousticTag(Entity entity, const MeshColliderComponent& collider) const
	{
		const auto* meshComponent = entity.TryGetComponent<StaticMeshComponent>();
		Ref<StaticMesh> staticMesh;
		Ref<MeshSource> meshSource;
		if (!meshComponent || !ResolveStaticMeshDebugAssets(meshComponent->StaticMesh, staticMesh, meshSource))
			return -1;

		const auto& submeshes = meshSource->GetSubmeshes();
		uint32_t submeshIndex = collider.SubmeshIndex;
		if (submeshIndex >= submeshes.size())
			submeshIndex = staticMesh->GetSubmeshes().empty() ? 0 : staticMesh->GetSubmeshes().front();
		if (submeshIndex >= submeshes.size())
			return -1;

		const AssetHandle materialHandle = ResolveStaticMeshMaterialHandle(meshComponent->MaterialTable, staticMesh, meshSource, submeshes[submeshIndex].MaterialIndex);
		if (!materialHandle || !AssetManager::IsAssetHandleValid(materialHandle) || AssetManager::GetAssetType(materialHandle) != AssetType::Material)
			return -1;
		const Ref<MaterialAsset> material = AssetManager::GetAsset<MaterialAsset>(materialHandle);
		return material ? material->GetAcousticTag() : -1;
	}

	// Reads the gain last applied to playback on main. Scripts never reach a pending
	// worker snapshot or an unfinished solve.
	float Scene::GetAudioSourceOcclusion(UUID source) const
	{
		const auto found = m_AppliedAudioOcclusion.find(source);
		return found != m_AppliedAudioOcclusion.end() ? found->second : 1.0f;
	}

	float Scene::GetAudioSourceReverbSend(UUID source) const
	{
		const auto found = m_AppliedAudioReverbSend.find(source);
		return found != m_AppliedAudioReverbSend.end() ? found->second : 0.0f;
	}

	void Scene::UpdateAudioOcclusion(float timestep, const glm::vec3& listener)
	{
		m_AudioOcclusion.SetGeometry(m_AudioGeometryInputs, {});

		m_AudioOcclusionSources.clear();
		m_Registry.view<TransformComponent, AudioSourceComponent>().each([&](entt::entity entityHandle, TransformComponent&, AudioSourceComponent& source)
			{
				Entity entity = { entityHandle, this };
				if (source.Event.IsValid() && source.Enabled && !IsInactive(entityHandle) && !IsAudioSourceCulled(entity.GetUUID()))
					m_AudioOcclusionSources.push_back({ entity.GetUUID(), glm::vec3(GetWorldSpaceTransformMatrix(entity)[3]) });
			});

		m_AudioOcclusion.Update(timestep, listener, m_AudioOcclusionSources,
			[this](UUID source, const glm::vec3& from, const glm::vec3& to, std::vector<AudioOcclusionHit>& hits)
			{
				if (!m_PhysicsScene)
					return;
				const glm::vec3 segment = to - from;
				const float length = glm::length(segment);
				if (length <= 0.0f)
					return;

				RayCastInfo ray;
				ray.Origin = from;
				ray.Direction = segment / length;
				ray.MaxDistance = length;
				m_PhysicsScene->CastRayAll(&ray, m_AudioOcclusionHits);
				for (const SceneQueryHit& hit : m_AudioOcclusionHits)
				{
					// A source inside its own collider must not occlude itself.
					if (hit.HitEntity != source)
						hits.push_back({ hit.HitEntity, hit.Distance, glm::dot(hit.Normal, ray.Direction) > 0.0f });
				}
			});
	}

	void Scene::OnAcousticsStop()
	{
		m_SceneAcoustics.Clear();
		m_AudioOcclusion.Clear();
		m_AppliedAudioOcclusion.clear();
		m_AppliedAudioReverbSend.clear();
		m_AudioGeometryInputs.clear();
		m_AudioPortalInputs.clear();
	}

	void Scene::StepPhysics(Timestep ts, bool runScripts)
	{
		// One fixed clock for both worlds, the 3D scene's when there is one and the 2D scene's otherwise (both
		// read the project's fixed timestep). A script's OnFixedUpdate runs once per step, before either world steps.
		uint32_t steps = 0;
		float fixedTimestep = 1.0f / 60.0f;
		if (m_PhysicsScene)
		{
			fixedTimestep = m_PhysicsScene->GetFixedTimestep();
			steps = m_PhysicsScene->AdvanceFixedClock(ts);
		}
		else if (m_PhysicsScene2D)
		{
			fixedTimestep = m_PhysicsScene2D->GetFixedTimestep();
			steps = m_PhysicsScene2D->AdvanceFixedClock(ts);
		}

		const WaterBodies water = steps && m_PhysicsScene ? GatherWater() : WaterBodies{};
		for (; steps > 0; steps--)
		{
			if (runScripts)
			{
				m_DebugLinesFixed.clear();
				m_DrawingFixedStep = true;
				InvokeScriptFixedUpdate(fixedTimestep);
				ScriptGlue::StepScheduler();
				m_DrawingFixedStep = false;
			}
			if (m_PhysicsScene)
			{
				ApplyWaterForces(water, fixedTimestep);
				m_PhysicsScene->SimulateStep(fixedTimestep);
			}
			if (m_PhysicsScene2D)
				m_PhysicsScene2D->SimulateStep(fixedTimestep);
		}
	}

	void Scene::DispatchCollisionEvents()
	{
		if (m_PhysicsScene)
			m_PhysicsScene->DrainCharacterContactEvents(m_CharacterContactEvents);
		else
			m_CharacterContactEvents.clear();

		const auto collision = [this](UUID a, UUID b, bool begin)
		{
			const char* method = begin ? "OnCollisionBeginInternal" : "OnCollisionEndInternal";
			InvokeCollisionHook(a, b, method);
			InvokeCollisionHook(b, a, method);
		};
		const auto trigger = [this](UUID a, UUID b, bool begin)
		{
			const char* method = begin ? "OnTriggerBeginInternal" : "OnTriggerEndInternal";
			InvokeCollisionHook(a, b, method);
			InvokeCollisionHook(b, a, method);
		};
		const auto handle = [&](const PhysicsContactEvent& event)
		{
			if (event.Trigger)
				m_ScriptTriggers.Apply(event, trigger);
			else
				m_ScriptContacts.Apply(event, collision);
		};
		for (const PhysicsContactEvent& event : m_PhysicsContactEvents)
			handle(event);
		for (const PhysicsContactEvent& event : m_CharacterContactEvents)
			handle(event);

		// Box2D contacts: collected during the step, told to scripts here, with the same enabled/active rules.
		m_PhysicsContactEvents2D.clear();
		if (m_PhysicsScene2D)
			m_PhysicsScene2D->DrainContactEvents(m_PhysicsContactEvents2D);
		for (const PhysicsContactEvent& event : m_PhysicsContactEvents2D)
			handle(event);
	}

	// Same rules as OnUpdate.
	void Scene::InvokeCollisionHook(UUID entityID, UUID other, const char* method)
	{
		if (Entity native = TryGetEntityWithUUID(entityID); native && native.HasComponent<NativeScriptComponent>() && !IsInactive(native))
		{
			const auto& nsc = native.GetComponent<NativeScriptComponent>();
			if (nsc.Enabled && nsc.Instance)
				nsc.Instance->Invoke(std::string_view(method) == "OnCollisionBeginInternal" ? "OnCollisionBegin"
					: std::string_view(method) == "OnCollisionEndInternal" ? "OnCollisionEnd" : method);
		}

		const auto instance = m_ScriptInstances.find(entityID);
		Entity entity = instance != m_ScriptInstances.end() ? TryGetEntityWithUUID(entityID) : Entity{};
		if (!entity || !entity.HasComponent<ScriptComponent>() || m_PendingScriptCreates.contains(entityID))
			return;
		if (!entity.GetComponent<ScriptComponent>().Enabled || IsInactive(entity))
			return;
		instance->second.Invoke(method, (uint64_t)other);
	}

	void Scene::ApplyBoneAttachments()
	{
		for (auto e : m_Registry.view<SkeletonComponent>())
		{
			SkeletonComponent& component = m_Registry.get<SkeletonComponent>(e);
			if (component.State.Attachments.empty() || component.State.ModelPose.empty())
				continue;
			const glm::mat4 owner = GetWorldSpaceTransformMatrix(Entity{ e, this });
			std::erase_if(component.State.Attachments, [&](const AnimatorAttachment& attachment)
			{
				Entity child = TryGetEntityWithUUID(attachment.Entity);
				if (!child || !child.HasComponent<TransformComponent>())
					return true; // the entity is gone: forget it
				if (attachment.Bone >= component.State.ModelPose.size())
					return true;
				glm::mat4 world = owner * component.State.ModelPose[attachment.Bone];
				if (const Entity parent = child.GetParent())
					world = glm::inverse(GetWorldSpaceTransformMatrix(parent)) * world;
				glm::vec3 translation, scale;
				glm::quat rotation;
				if (Math::DecomposeTransform(world, translation, rotation, scale))
				{
					TransformComponent& transform = child.GetComponent<TransformComponent>();
					transform.Translation = translation; // the child keeps its own scale
					transform.SetRotationEuler(glm::eulerAngles(rotation));
				}
				return false;
			});
		}
	}

	void Scene::DispatchAnimationEvent(Entity entity, const FiredAnimationEvent& event)
	{
		static thread_local std::unordered_set<std::string> reported; // one line per event name, not one per footstep
		if (reported.insert(event.Name).second)
			LUX_CORE_INFO("Animation: event '{}' ('{}')", event.Name, event.Argument);

		if (event.Sound)
		{
			AudioEventRef sound;
			sound.Sound = event.Sound;
			if (sound.IsValid())
			{
				const bool started = m_PhysicsAudio.OneShot(entity.GetUUID(), sound, glm::vec3(GetWorldSpaceTransformMatrix(entity)[3]));
				static thread_local std::unordered_set<std::string> heard; // one line per event name and outcome
				if (heard.insert(event.Name + (started ? "+" : "-")).second)
				{
					if (started)
						LUX_CORE_INFO("Animation: event '{}' started its sound", event.Name);
					else
						LUX_CORE_WARN("Animation: event '{}' could not start its sound {}", event.Name, static_cast<uint64_t>(event.Sound));
				}
			}
		}

		// Same rules as the collision hooks: an enabled, active, already created script.
		const UUID entityID = entity.GetUUID();
		const auto instance = m_ScriptInstances.find(entityID);
		if (instance == m_ScriptInstances.end() || !entity.HasComponent<ScriptComponent>() || m_PendingScriptCreates.contains(entityID))
			return;
		if (!entity.GetComponent<ScriptComponent>().Enabled || IsInactive(entity))
			return;
		Coral::String name = Coral::String::New(event.Name);
		Coral::String argument = Coral::String::New(event.Argument);
		instance->second.Invoke("OnAnimationEventInternal", name, argument);
		Coral::String::Free(name);
		Coral::String::Free(argument);
	}

	// Same rules as OnUpdate: enabled, active, and already created (OnUpdate ran OnCreate this frame).
	void Scene::InvokeScriptFixedUpdate(float fixedTimestep)
	{
		LUX_PROFILE_FUNC("Scene::InvokeScriptFixedUpdate");
		ScriptEngine& scriptEngine = ScriptEngine::GetMutable();
		m_Clock.FixedDelta = fixedTimestep;
		m_Clock.InFixedStep = true;
		for (auto e : m_Registry.view<ScriptComponent>())
		{
			Entity entity = { e, this };
			const UUID entityID = entity.GetUUID();
			auto it = m_ScriptInstances.find(entityID);
			if (it == m_ScriptInstances.end() || m_PendingScriptCreates.contains(entityID))
				continue;

			const auto& sc = entity.GetComponent<ScriptComponent>();
			if (!sc.Enabled || IsInactive(e))
				continue;

			if (scriptEngine.GetScriptMetadata(sc.ScriptID).HasMethod("OnFixedUpdate"))
				it->second.Invoke("OnFixedUpdate", fixedTimestep);
		}
		m_Clock.InFixedStep = false;
	}

	void Scene::RenderScene(EditorCamera& camera)
	{
		RefreshInactiveEntities();
		m_Renderer2D->BeginScene(camera.GetViewProjection(), camera.GetViewMatrix());

		// Draw sprites
		{
			auto group = m_Registry.group<TransformComponent>(entt::get<SpriteRendererComponent>);
			for (auto entity : group)
			{
				auto& sprite = group.get<SpriteRendererComponent>(entity);
				if (!sprite.Enabled || IsInactive(entity))
					continue;
				Ref<Texture2D> texture = AssetManager::GetAsset<Texture2D>(sprite.Texture);
				glm::mat4 worldTransform = GetWorldSpaceTransformMatrix(Entity{ entity, this });
				worldTransform = glm::scale(worldTransform, glm::vec3(sprite.FlipX ? -1.0f : 1.0f, sprite.FlipY ? -1.0f : 1.0f, 1.0f));
				if (texture)
					m_Renderer2D->DrawQuad(worldTransform, texture, sprite.TilingFactor, sprite.Color);
				else
					m_Renderer2D->DrawQuad(worldTransform, sprite.Color);
			}
		}

		// Draw circles
		{
			auto view = m_Registry.view<TransformComponent, CircleRendererComponent>();
			for (auto entity : view)
			{
				auto& circle = view.get<CircleRendererComponent>(entity);
				if (!circle.Enabled || IsInactive(entity))
					continue;
				m_Renderer2D->FillCircle(GetWorldSpaceTransformMatrix(Entity{ entity, this }), circle.Color, circle.Thickness, circle.Fade);
			}
		}
		// Draw text
		{
			auto view = m_Registry.view<TransformComponent, TextComponent>();
			for (auto entity : view)
			{
				auto& text = view.get<TextComponent>(entity);
				if (!text.Enabled || IsInactive(entity))
					continue;
				Ref<Font> font = Font::GetFontAssetForTextComponent(text);
				if (font)
				{
					m_Renderer2D->DrawString(Localization::Translate(text.TextString), font, GetWorldSpaceTransformMatrix(Entity{ entity, this }), text.MaxWidth, text.Color, text.LineSpacing, text.Kerning);
				}
			}
		}

		m_Renderer2D->EndScene();
	}

	// ============================================================================
	// 3D Rendering Support
	// ============================================================================

	LightEnvironment Scene::CollectLightEnvironment() const
	{
		LightEnvironment lightEnv;

		const SkyLightComponent* sky = nullptr;
		auto skyLights = m_Registry.view<const SkyLightComponent>();
		for (auto entity : skyLights)
		{
			const auto& skyLight = skyLights.get<const SkyLightComponent>(entity);
			if (!skyLight.Enabled || IsInactive(entity))
				continue;
			sky = &skyLight;
			lightEnv.Stars = skyLight.Stars;
			lightEnv.MoonSize = skyLight.MoonSize;
			break;
		}

		// Collect directional lights
		{
			auto view = m_Registry.view<const TransformComponent, const DirectionalLightComponent>();
			uint32_t dirLightIndex = 0;
			for (auto entity : view)
			{
				if (dirLightIndex >= LightEnvironment::MaxDirectionalLights)
					break;

				const auto& dirLight = view.get<const DirectionalLightComponent>(entity);
				if (!dirLight.Enabled || IsInactive(entity))
					continue;
				const glm::mat4 worldTransform = GetWorldSpaceTransformMatrix(Entity{ entity, const_cast<Scene*>(this) });

				// A directional light shines along its entity's forward (-Z); the renderer takes the direction
				// toward the light (shading's L, and where the shadow cascades put their eye). Until 2026-10-26
				// this passed the forward itself, so a sun pointing down lit nothing and its shadows were
				// built from the wrong side.
				const glm::vec3 axis(worldTransform[2]);
				const float length = glm::length(axis);
				if (length <= 1e-6f)
					continue;
				const glm::vec3 towardLight = axis / length;

				lightEnv.HasDirectionalLight = true;
				lightEnv.DirectionalLights[dirLightIndex].Direction = towardLight;
				lightEnv.DirectionalLights[dirLightIndex].Radiance = PhysicalLight::EffectiveRadiance(dirLight.Radiance, dirLight.UseColorTemperature, dirLight.ColorTemperature);
				lightEnv.DirectionalLights[dirLightIndex].Intensity = PhysicalLight::DirectionalIntensity(dirLight.Unit, dirLight.Intensity);
				lightEnv.DirectionalLights[dirLightIndex].ShadowAmount = dirLight.ShadowAmount;
				lightEnv.DirectionalLights[dirLightIndex].CastShadows = dirLight.CastShadows;
				lightEnv.DirectionalLights[dirLightIndex].SoftShadows = dirLight.SoftShadows;
				lightEnv.DirectionalLights[dirLightIndex].LightSize = dirLight.LightSize;
				lightEnv.DirectionalLights[dirLightIndex].ShadowDistance = dirLight.ShadowDistance;
				lightEnv.DirectionalLights[dirLightIndex].ShadowResolutionTier = dirLight.ShadowResolutionTier;

				if (dirLightIndex == 0 && sky && sky->DynamicSky && sky->SunFollowsLight && sky->AtmosphericSunlight && sky->MoonSize <= 0.0f)
				{
					lightEnv.AtmosphericSunlight = true;
					lightEnv.DirectionalLights[0].Radiance *= PhysicalLight::SunTransmittance(towardLight.y, sky->TurbidityAzimuthInclination.x, dirLight.LightSize);
				}

				dirLightIndex++;
			}
		}

		// Collect point lights
		{
			auto view = m_Registry.view<const TransformComponent, const PointLightComponent>();
			for (auto entity : view)
			{
				const auto& pointLight = view.get<const PointLightComponent>(entity);
				if (!pointLight.Enabled || IsInactive(entity))
					continue;
				const glm::mat4 worldTransform = GetWorldSpaceTransformMatrix(Entity{ entity, const_cast<Scene*>(this) });

				PointLight pl;
				pl.Position = glm::vec3(worldTransform[3]);
				pl.Radiance = PhysicalLight::EffectiveRadiance(pointLight.Radiance, pointLight.UseColorTemperature, pointLight.ColorTemperature);
				pl.Intensity = PhysicalLight::PointIntensity(pointLight.Unit, pointLight.Intensity);
				pl.Radius = pointLight.Radius;
				pl.LightSize = pointLight.LightSize;
				pl.ShadowFlags = (pointLight.CastsShadows ? PointLightShadowCasts : 0u)
					| (pointLight.SoftShadows ? PointLightShadowSoft : 0u);

				lightEnv.PointLights.push_back(pl);
				lightEnv.PointLightDistances.push_back(pointLight.MaxDrawDistance);
			}
		}

		// Lightning: each interval holds one strike at a moment picked from the entity and the interval's number.
		{
			const float time = Application::Get().GetTime();
			auto view = m_Registry.view<const TransformComponent, const LightningComponent>();
			for (auto entity : view)
			{
				const auto& lightning = view.get<const LightningComponent>(entity);
				if (!lightning.Enabled || lightning.Intensity <= 0.0f || IsInactive(entity))
					continue;
				const float interval = std::max(lightning.Interval, 0.1f);
				const float duration = glm::clamp(lightning.Duration, 0.05f, interval);
				const uint32_t cycle = static_cast<uint32_t>(time / interval);
				const uint32_t mixed = (cycle * 2654435761u) ^ (static_cast<uint32_t>(entity) * 40503u);
				const float random = static_cast<float>((mixed >> 8) & 0xffffu) / 65535.0f;
				const float age = time - (static_cast<float>(cycle) * interval + random * (interval - duration));
				if (age < 0.0f || age > duration)
					continue;

				PointLight pl;
				pl.Position = glm::vec3(GetWorldSpaceTransformMatrix(Entity{ entity, const_cast<Scene*>(this) })[3]);
				pl.Radiance = lightning.Colour;
				pl.Intensity = lightning.Intensity * std::exp(-3.0f * age / duration) * (0.35f + 0.65f * std::abs(std::sin(age * 55.0f + random * 6.3f)));
				pl.Radius = lightning.Radius;
				pl.LightSize = 1.0f;
				pl.ShadowFlags = 0u;
				lightEnv.PointLights.push_back(pl);
				if (lightning.BoltLength > 0.0f) // one bolt at a time: the last strike found
				{
					lightEnv.Bolt = { pl.Position, lightning.BoltLength };
					lightEnv.BoltColour = { pl.Radiance * (40.0f * pl.Intensity / lightning.Intensity), static_cast<float>(mixed & 0xffu) };
				}
			}
		}

		// Collect spot lights
		{
			auto view = m_Registry.view<const TransformComponent, const SpotLightComponent>();
			for (auto entity : view)
			{
				const auto& spotLight = view.get<const SpotLightComponent>(entity);
				if (!spotLight.Enabled || IsInactive(entity))
					continue;
				const glm::mat4 worldTransform = GetWorldSpaceTransformMatrix(Entity{ entity, const_cast<Scene*>(this) });

				SpotLight sl;
				sl.Position = glm::vec3(worldTransform[3]);
				sl.Direction = glm::normalize(glm::vec3(worldTransform * glm::vec4(0.0f, 0.0f, -1.0f, 0.0f)));
				sl.Radiance = PhysicalLight::EffectiveRadiance(spotLight.Radiance, spotLight.UseColorTemperature, spotLight.ColorTemperature);
				sl.Intensity = PhysicalLight::SpotIntensity(spotLight.Unit, spotLight.Intensity, spotLight.Angle);
				sl.Range = spotLight.Range;
				sl.Angle = spotLight.Angle;
				sl.AngleAttenuation = spotLight.AngleAttenuation;
				sl.LightSize = spotLight.Falloff;
				sl.SoftShadows = spotLight.SoftShadows ? 1u : 0u;
				sl.CastsShadows = spotLight.CastsShadows ? 1u : 0u;
				sl.ShadowDistance = spotLight.ShadowDistance;
				sl.ShadowResolutionTier = spotLight.ShadowResolutionTier;

				lightEnv.SpotLights.push_back(sl);
				lightEnv.SpotLightDistances.push_back(spotLight.MaxDrawDistance);
			}
		}

		// Collect area lights (the renderer keeps the nearest LightEnvironment::MaxAreaLights)
		{
			auto view = m_Registry.view<const TransformComponent, const AreaLightComponent>();
			for (auto entity : view)
			{
				const auto& areaLight = view.get<const AreaLightComponent>(entity);
				if (!areaLight.Enabled || IsInactive(entity))
					continue;
				const glm::mat4 worldTransform = GetWorldSpaceTransformMatrix(Entity{ entity, const_cast<Scene*>(this) });

				// HalfRight / HalfUp: the rect's or disk's half-extents; a sphere's radius along HalfRight;
				// a tube's half-length along HalfRight (its axis) and its radius along HalfUp.
				float halfRight = areaLight.Radius;
				float halfUp = areaLight.Radius;
				if (areaLight.Shape == AreaLightShape::Rect)
				{
					halfRight = areaLight.Width * 0.5f;
					halfUp = areaLight.Height * 0.5f;
				}
				else if (areaLight.Shape == AreaLightShape::Tube)
				{
					halfRight = areaLight.Length * 0.5f;
				}

				AreaLight al;
				al.Position = glm::vec3(worldTransform[3]);
				al.HalfRight = glm::vec3(worldTransform[0]) * halfRight;
				al.HalfUp = glm::vec3(worldTransform[1]) * halfUp;
				const float rightWorld = glm::length(al.HalfRight);
				const float upWorld = glm::length(al.HalfUp);
				// The emitting surface, for lumens -> luminance.
				float area = 4.0f * rightWorld * upWorld;
				if (areaLight.Shape == AreaLightShape::Disk)
					area = glm::pi<float>() * rightWorld * upWorld;
				else if (areaLight.Shape == AreaLightShape::Sphere)
					area = 4.0f * glm::pi<float>() * rightWorld * rightWorld;
				else if (areaLight.Shape == AreaLightShape::Tube)
					area = 2.0f * glm::pi<float>() * upWorld * (2.0f * rightWorld) + 4.0f * glm::pi<float>() * upWorld * upWorld;
				const bool oneSurface = areaLight.Shape == AreaLightShape::Rect || areaLight.Shape == AreaLightShape::Disk;
				const bool twoSided = oneSurface && areaLight.TwoSided;
				al.Radiance = PhysicalLight::EffectiveRadiance(areaLight.Radiance, areaLight.UseColorTemperature, areaLight.ColorTemperature);
				al.Intensity = PhysicalLight::AreaIntensity(areaLight.Unit, areaLight.Intensity, area, twoSided);
				al.Range = areaLight.Range;
				al.Shape = static_cast<uint32_t>(areaLight.Shape);
				al.Flags = twoSided ? AreaLightTwoSided : 0u;
				al.ShadowFlags = areaLight.CastsShadows ? (AreaLightShadowCasts | (areaLight.SoftShadows ? AreaLightShadowSoft : 0u)) : 0u;
				if (al.Intensity <= 0.0f || area <= 0.0f)
					continue;

				lightEnv.AreaLights.push_back(al);
				lightEnv.AreaLightDistances.push_back(areaLight.MaxDrawDistance);
			}
		}

		return lightEnv;
	}

	Ref<Environment> Scene::GetDynamicSky(const glm::vec3& sunDirection, float turbidity, bool atmosphericSunlight) const
	{
		// A sun that turns slowly need not rebuild the sky every frame: a twentieth of a degree cannot be seen.
		constexpr float sunTolerance = 0.0009f;
		if (m_DynamicSkyEnvironment && m_DynamicSkyEnvironment->Sky
			&& m_DynamicSkyEnvironment->Sky->Turbidity == turbidity
			&& m_DynamicSkyEnvironment->Sky->AtmosphericSunlight == atmosphericSunlight
			&& glm::distance(m_DynamicSkyEnvironment->Sky->SunDirection, sunDirection) < sunTolerance)
			return m_DynamicSkyEnvironment;

		m_DynamicSkyEnvironment = Renderer::CreateSkyEnvironment(sunDirection, turbidity, atmosphericSunlight);
		return m_DynamicSkyEnvironment;
	}

	Ref<Environment> Scene::CollectEnvironment(const LightEnvironment& lights, float& outIntensity, float& outLod, float& outRotation) const
	{
		outIntensity = 1.0f;
		outLod = 0.0f;
		outRotation = 0.0f;
		Ref<Environment> fallbackEnvironment = Renderer::GetDefaultEnvironment();
		if (!fallbackEnvironment)
			fallbackEnvironment = Renderer::GetEmptyEnvironment();

		auto view = m_Registry.view<const SkyLightComponent>();
		for (auto entity : view)
		{
			const auto& skyLight = view.get<const SkyLightComponent>(entity);
			if (!skyLight.Enabled || IsInactive(entity))
				continue;
			outIntensity = skyLight.Intensity;
			outLod = skyLight.Lod;
			outRotation = skyLight.Rotation;

			if (skyLight.DynamicSky)
			{
				const glm::vec3& parameters = skyLight.TurbidityAzimuthInclination;
				glm::vec3 sunDirection = Environment::SunDirectionFromAngles(parameters.y, parameters.z);
				if (skyLight.SunFollowsLight && lights.HasDirectionalLight)
				{
					// The sky is turned by Rotation when it is drawn; undo that so its sun lands on the light. The sign
					// matches RotateVectorAboutY in Common.glslh.
					sunDirection = glm::rotateY(lights.DirectionalLights[0].Direction, -glm::radians(skyLight.Rotation));
				}
				if (Ref<Environment> sky = GetDynamicSky(sunDirection, parameters.x, lights.AtmosphericSunlight))
				{
					if (lights.AtmosphericSunlight)
						outIntensity *= glm::max(lights.DirectionalLights[0].Intensity, 0.0f) / PhysicalLight::SkyReferenceIlluminance;
					return sky;
				}
			}

			if (skyLight.SceneEnvironment)
			{
				Ref<Asset> asset = AssetManager::GetAsset<Asset>(skyLight.SceneEnvironment);
				if (asset && asset->GetAssetType() != AssetType::EnvMap)
				{
					AssetManager::ReloadData(skyLight.SceneEnvironment);
					asset = AssetManager::GetAsset<Asset>(skyLight.SceneEnvironment);
				}

				if (!asset || asset->GetAssetType() != AssetType::EnvMap)
					continue;

				Ref<Environment> environment = asset.As<Environment>();
				if (environment && environment->RadianceMap && environment->IrradianceMap)
					return environment;
			}

			return fallbackEnvironment;
		}

		// No sky light: still put the sun of the default sky where the scene's light comes from.
		if (lights.HasDirectionalLight)
		{
			if (Ref<Environment> sky = GetDynamicSky(lights.DirectionalLights[0].Direction, SkyLightComponent().TurbidityAzimuthInclination.x))
				return sky;
		}

		return fallbackEnvironment;
	}

	Ref<::Lux::RenderScene> Scene::SyncRenderScene(const std::function<bool(Entity)>& isSelected) const
	{
		return SyncRenderSceneMirror(m_RenderScene, isSelected);
	}

	Ref<::Lux::RenderScene> Scene::SyncRenderSceneMirror(Ref<::Lux::RenderScene>& renderScene, const std::function<bool(Entity)>& isSelected) const
	{
		// The skin palette of a mesh entity with a SkeletonComponent, or false when it cannot be skinned (the
		// mesh has no skin data, or the mesh or skeleton has not loaded yet: it draws unskinned meanwhile).
		// A bone the skeleton lacks gets the identity (BuildSkinPalette).
		auto buildSkinPalette = [](const SkeletonComponent& component, AssetHandle staticMeshHandle, std::vector<glm::mat4>& palette)
		{
			Ref<StaticMesh> staticMesh = StaticMesh::GetOrCreateRuntime(staticMeshHandle);
			Ref<MeshSource> meshSource = staticMesh ? AssetManager::GetAsset<MeshSource>(staticMesh->GetMeshSource()) : nullptr;
			Ref<Skeleton> skeleton = AssetManager::GetAsset<Skeleton>(component.SkeletonAsset);
			if (!meshSource || !meshSource->HasSkin() || !skeleton || skeleton->IsEmpty())
				return false;

			if (component.Clip)
			{
				palette = BuildSkinPalette(*skeleton, component.State.ModelPose.empty() ? BuildModelPose(*skeleton) : component.State.ModelPose, meshSource->GetBoneInfo());
				return true;
			}
			const uint32_t bendBone = component.DebugBone.empty() ? Skeleton::NullIndex : skeleton->GetBoneIndex(component.DebugBone);
			palette = BuildSkinPalette(*skeleton, BuildModelPose(*skeleton, bendBone, component.DebugBendDegrees), meshSource->GetBoneInfo());
			return true;
		};
		// FNV-1a over the matrices' bytes: only compared with last frame's.
		auto hashSkinPalette = [](const std::vector<glm::mat4>& palette)
		{
			uint64_t hash = 1469598103934665603ull;
			const auto* bytes = reinterpret_cast<const uint8_t*>(palette.data());
			for (size_t i = 0; i < palette.size() * sizeof(glm::mat4); i++)
				hash = (hash ^ bytes[i]) * 1099511628211ull;
			return hash | 1ull; // never 0, which means unskinned
		};

		constexpr uint32_t noParentIndex = ~0u;
		struct StaticMeshSyncItem
		{
			UUID EntityID = 0;
			StaticMeshSyncInputs Inputs;
			const TransformComponent* Transform = nullptr;
			// Into parentWorlds below, or ~0u (noParentIndex).
			uint32_t ParentIndex = ~0u;
		};

		if (!renderScene)
			renderScene = Ref<::Lux::RenderScene>::Create();

		renderScene->BeginSync();

		// Per-call scratch: thread_local (not a Scene member) because Scene.h only
		// forward-declares the render types. Items hold no Ref<>s, so only raw capacity
		// is retained across frames.
		static thread_local std::vector<StaticMeshSyncItem> syncItems;
		syncItems.clear();
		// One palette per skinned entity; reserved to the most there can be so the sync items' pointers stay valid.
		static thread_local std::vector<std::vector<glm::mat4>> skinPalettes;
		skinPalettes.clear();
		// The world matrix of each distinct parent, built once however many children it has (a hierarchy's children
		// would otherwise each rebuild the whole chain). Children of one parent are usually adjacent.
		static thread_local std::vector<glm::mat4> parentWorlds;
		static thread_local std::unordered_map<uint64_t, uint32_t> parentIndexByHandle;
		parentWorlds.clear();
		parentIndexByHandle.clear();
		uint64_t lastParentHandle = 0;
		uint32_t lastParentIndex = noParentIndex;
		auto resolveParent = [&](UUID parentHandle) -> uint32_t
		{
			const uint64_t key = (uint64_t)parentHandle;
			if (key == lastParentHandle)
				return lastParentIndex;

			uint32_t index = noParentIndex;
			if (auto found = parentIndexByHandle.find(key); found != parentIndexByHandle.end())
			{
				index = found->second;
			}
			else
			{
				// A parent that does not resolve leaves its child in local space, as GetWorldSpaceTransformMatrix does.
				if (Entity parent = GetEntityByUUID(parentHandle))
				{
					index = (uint32_t)parentWorlds.size();
					parentWorlds.push_back(GetWorldSpaceTransformMatrix(parent));
				}
				parentIndexByHandle.emplace(key, index);
			}
			lastParentHandle = key;
			lastParentIndex = index;
			return index;
		};

		{
			auto view = m_Registry.view<const TransformComponent, const StaticMeshComponent, const IDComponent>();
			const auto skeletons = m_Registry.view<const SkeletonComponent>();
			const auto relationships = m_Registry.view<const RelationshipComponent>();
			const bool hasSkeletons = !skeletons.empty();
			// Keep palette pointers stable. Only meshes with skeletons can contribute a palette.
			skinPalettes.reserve(std::min(skeletons.size(), m_Registry.view<const StaticMeshComponent>().size()));
			for (auto e : view)
			{
				const auto& meshComp = view.get<const StaticMeshComponent>(e);
				if (!meshComp.StaticMesh)
					continue;

				StaticMeshSyncItem& syncItem = syncItems.emplace_back();
				syncItem.EntityID = view.get<const IDComponent>(e).ID;
				syncItem.Inputs.StaticMeshHandle = meshComp.StaticMesh;
				syncItem.Inputs.ComponentMaterialTable = &meshComp.MaterialTable;
				syncItem.Inputs.Visible = meshComp.Visible && !IsInactive(e);
				syncItem.Inputs.Selected = isSelected ? isSelected(Entity{ e, const_cast<Scene*>(this) }) : false;
				syncItem.Inputs.MaxDrawDistance = meshComp.MaxDrawDistance;
				if (const auto* skeleton = hasSkeletons && skeletons.contains(e) ? &skeletons.get(e) : nullptr; skeleton && skeleton->Enabled && skeleton->SkeletonAsset)
				{
					std::vector<glm::mat4>& palette = skinPalettes.emplace_back();
					if (buildSkinPalette(*skeleton, meshComp.StaticMesh, palette))
					{
						syncItem.Inputs.SkinPalette = &palette;
						syncItem.Inputs.SkinPaletteHash = hashSkinPalette(palette);
					}
					else
					{
						skinPalettes.pop_back();
					}
				}

				// Defer the world transform to the parallel pass below; only the parent's matrix is resolved here.
				syncItem.Transform = &view.get<const TransformComponent>(e);
				if (const auto* relationship = relationships.contains(e) ? &relationships.get(e) : nullptr; relationship && relationship->ParentHandle != 0)
					syncItem.ParentIndex = resolveParent(relationship->ParentHandle);
			}
		}

		// Bind the calling thread's vector explicitly: a lambda never captures a
		// thread_local, so naming syncItems inside it on a worker would resolve to
		// that worker's own (empty) instance.
		std::vector<StaticMeshSyncItem>& items = syncItems;
		const std::vector<glm::mat4>& parents = parentWorlds;
		if (m_SyncTransformCache.size() < items.size())
			m_SyncTransformCache.resize(items.size());
		std::vector<SyncTransformSnapshot>& transformCache = m_SyncTransformCache;
		auto computeItem = [&items, &parents, &transformCache](size_t index)
			{
				StaticMeshSyncItem& syncItem = items[index];
				const TransformComponent& transform = *syncItem.Transform;
				const glm::quat rotation = transform.GetRotation();
				const glm::mat4* parent = syncItem.ParentIndex != noParentIndex ? &parents[syncItem.ParentIndex] : nullptr;

				// Same local transform and parent matrix, bit for bit, as when the matrix was built: reuse it. Each
				// index reads and writes only its own entry. The registry is not written during the sync.
				SyncTransformSnapshot& snapshot = transformCache[index];
				if (snapshot.EntityID == (uint64_t)syncItem.EntityID
					&& snapshot.HasParent == (parent != nullptr)
					&& std::memcmp(&snapshot.Translation, &transform.Translation, sizeof(glm::vec3)) == 0
					&& std::memcmp(&snapshot.Rotation, &rotation, sizeof(glm::quat)) == 0
					&& std::memcmp(&snapshot.Scale, &transform.Scale, sizeof(glm::vec3)) == 0
					&& (!parent || std::memcmp(&snapshot.Parent, parent, sizeof(glm::mat4)) == 0))
				{
					syncItem.Inputs.WorldTransform = snapshot.World;
					return;
				}

				const glm::mat4 local = transform.GetTransform();
				syncItem.Inputs.WorldTransform = parent ? *parent * local : local;
				snapshot.EntityID = (uint64_t)syncItem.EntityID;
				snapshot.Translation = transform.Translation;
				snapshot.Rotation = rotation;
				snapshot.Scale = transform.Scale;
				snapshot.HasParent = parent != nullptr;
				if (parent)
					snapshot.Parent = *parent;
				snapshot.World = syncItem.Inputs.WorldTransform;
			};

		// Fan out the per-entity transform math across the job pool. Each index writes only its
		// own syncItem, so the indices are disjoint and safe to process concurrently. The minimum chunk
		// keeps small scenes on the calling thread (JobSystem runs inline when single-threaded anyway).
		constexpr size_t parallelTransformThreshold = 512;
		JobSystem::ParallelFor(syncItems.size(), computeItem, parallelTransformThreshold);

		// The render scene compares each entity with its retained proxy in place; an unchanged one
		// costs a few compares. Mesh resolution and bounds happen there, only when they changed.
		for (const StaticMeshSyncItem& syncItem : syncItems)
			renderScene->SyncStaticMesh(syncItem.EntityID, syncItem.Inputs);

		syncItems.clear();
		skinPalettes.clear();

		renderScene->SetWind(UpdateWind());

		// Trees are static meshes grown on demand, all asked for at once so that they grow in parallel.
		std::vector<entt::entity> trees;
		std::vector<TreeMeshDesc> treeDescs;
		for (auto e : m_Registry.view<const TransformComponent, const TreeComponent, const IDComponent>(entt::exclude<StaticMeshComponent>))
		{
			const auto& tree = m_Registry.get<TreeComponent>(e);
			const uint64_t id = m_Registry.get<IDComponent>(e).ID;
			const uint32_t seed = tree.Seed ? tree.Seed : std::max((uint32_t)(id ^ id >> 32), 1u);
			trees.push_back(e);
			TreeParameters parameters = VaryTreeParameters(GetTreeParameters(tree.Species, tree.Age, tree.Condition), seed);
			parameters.Level[1].Length *= tree.CrownWidth;
			parameters.Leaves *= tree.LeafDensity;
			parameters.Ratio *= tree.TrunkWidth;
			treeDescs.push_back({ parameters, tree.Species, seed, tree.Quality, tree.Age, tree.BarkMaterial, tree.LeafMaterial });
		}
		// Bin standing trees by position. Each neighbour occludes only the sectors facing it.
		std::vector<glm::mat4> worlds(trees.size());
		std::unordered_multimap<uint64_t, size_t> cells;
		auto cellKey = [](int x, int z) { return (static_cast<uint64_t>(static_cast<uint32_t>(x)) << 32) | static_cast<uint32_t>(z); };
		for (size_t i = 0; i < trees.size(); i++)
		{
			const entt::entity e = trees[i];
			const auto& tree = m_Registry.get<TreeComponent>(e);
			glm::mat4& world = worlds[i];
			world = GetWorldSpaceTransformMatrix(Entity{ e, const_cast<Scene*>(this) });
			// An automatic tree also stands its own way and size, so two that must share a shape still differ.
			if (!tree.Seed)
			{
				const float turn = float(treeDescs[i].Seed % 3600u) * 0.1f, wide = 0.9f + float(treeDescs[i].Seed / 7u % 201u) * 0.001f, tall = 0.9f + float(treeDescs[i].Seed / 1409u % 201u) * 0.001f;
				world = world * glm::rotate(glm::mat4(1.0f), glm::radians(turn), glm::vec3(0.0f, 1.0f, 0.0f)) * glm::scale(glm::mat4(1.0f), glm::vec3(wide, tall, wide));
				// Separate depth, width and lean even after the geometry budget forces reuse.
				if (tree.Condition == TreeCondition::Living)
				{
					const uint32_t shape = treeDescs[i].Seed * 2654435761u;
					world[2] *= 0.82f + float(shape & 255u) * (0.36f / 255.0f);
					world[1] += world[0] * ((float((shape >> 8) & 255u) - 127.5f) * 0.00032f);
				}
			}
			if (tree.Visible && !IsInactive(e) && tree.Condition == TreeCondition::Living)
				cells.emplace(cellKey(int(std::floor(world[3].x / 12.0f)), int(std::floor(world[3].z / 12.0f))), i);
		}
		for (const auto& [key, i] : cells)
		{
			if (!m_Registry.get<TreeComponent>(trees[i]).Competition)
				continue;
			TreeParameters& p = treeDescs[i].Parameters;
			const glm::vec3 here(worlds[i][3]);
			const glm::mat3 axes(worlds[i]);
			for (int x = -1; x <= 1; x++)
			{
				for (int z = -1; z <= 1; z++)
				{
					auto [it, end] = cells.equal_range(cellKey(int(std::floor(here.x / 12.0f)) + x, int(std::floor(here.z / 12.0f)) + z));
					for (; it != end; ++it)
					{
						const size_t j = it->second;
						const glm::vec3 delta = glm::vec3(worlds[j][3]) - here;
						const float distance = glm::length(glm::vec2(delta.x, delta.z));
						const float reach = glm::min(12.0f, 0.28f * (p.Scale + treeDescs[j].Parameters.Scale));
						if (distance < 0.001f || distance >= reach)
							continue;
						const float lightLoss = (1.0f - distance / reach) * glm::clamp((treeDescs[j].Parameters.Scale + delta.y) / p.Scale, 0.0f, 1.0f);
						const float direction = std::atan2(glm::dot(delta, axes[2]), glm::dot(delta, axes[0]));
						for (int k = 0; k < 8; k++)
						{
							const float shade = lightLoss * glm::max(0.0f, std::cos(direction - k * 0.78539816f));
							p.Shade[k] = glm::max(p.Shade[k], std::round(shade * 8.0f) / 8.0f);
						}
					}
				}
			}
		}
		const std::vector<AssetHandle> treeMeshes = trees.empty() ? std::vector<AssetHandle>{} : TreeMeshes::Get(treeDescs);
		for (size_t i = 0; i < trees.size(); i++)
		{
			const entt::entity e = trees[i];
			const auto& tree = m_Registry.get<TreeComponent>(e);
			StaticMeshSyncInputs inputs;
			inputs.StaticMeshHandle = treeMeshes[i];
			inputs.WorldTransform = worlds[i];
			inputs.Visible = tree.Visible && !IsInactive(e);
			inputs.Selected = isSelected ? isSelected(Entity{ e, const_cast<Scene*>(this) }) : false;
			inputs.Tree = true;
			// Quantize the view so that camera jitter does not continually rebuild caster groups.
			const glm::vec3 eye = glm::round(m_ViewPosition / 4.0f) * 4.0f;
			inputs.Sways = tree.Condition == TreeCondition::Living && m_HasViewPosition && m_Wind.Speed > 0.0f
				&& glm::distance(eye, glm::vec3(inputs.WorldTransform[3])) < 18.0f;
			renderScene->SyncStaticMesh(m_Registry.get<IDComponent>(e).ID, inputs);
		}

		// Terrain chunks are static meshes without entities of their own.
		std::vector<SceneGrassField> grassFields;
		for (auto e : m_Registry.view<const TransformComponent, const TerrainComponent, const IDComponent>())
		{
			const AssetHandle handle = m_Registry.get<TerrainComponent>(e).Terrain;
			if (!handle || AssetManager::GetAssetType(handle) != AssetType::Terrain)
				continue;
			Ref<Terrain> terrain = AssetManager::GetAsset<Terrain>(handle);
			if (!terrain)
				continue;
			std::optional<SceneGrassField> grassField;
			std::array<glm::vec3, Terrain::LayerCount> farGrass{};
			if (!IsInactive(e) && m_Registry.get<TerrainComponent>(e).BladeGrass)
			{
				SceneGrassField field{ terrain };
				for (size_t layer = 0; layer < field.Types.size(); layer++)
				{
					const AssetHandle grass = m_Registry.get<TerrainComponent>(e).GrassTypes[layer];
					if (grass && AssetManager::GetAssetType(grass) == AssetType::GrassType)
					{
						if (Ref<GrassType> type = AssetManager::GetAsset<GrassType>(grass))
						{
							field.Types[layer] = type->Data;
							if (type->BladeDetail && AssetManager::GetAssetType(type->BladeDetail) == AssetType::Texture)
								field.BladeDetails[layer] = AssetManager::GetAsset<Texture2D>(type->BladeDetail);
							if (type->Mesh && type->Data.Shape.w > 0.0f)
								field.Meshes[layer] = StaticMesh::GetOrCreateRuntime(type->Mesh);
							continue;
						}
					}
					field.Types[layer].Surface.w = layer == 0 ? 1.0f : 0.0f;
				}
				for (size_t layer = 0; layer < field.Types.size(); layer++)
				{
					const GrassTypeData& type = field.Types[layer];
					if (type.Surface.w > 0.0f)
						// Darker than the blades' own colour: a field shades itself.
						farGrass[layer] = 0.58f * glm::mix(glm::vec3(type.RootColor), glm::mix(glm::vec3(type.TipColor), glm::vec3(type.ClumpColor), 0.25f), 0.5f);
				}
				grassField = std::move(field);
			}
			terrain->SetFarGrass(farGrass);
			terrain->SetGroundDepth(m_Registry.get<TerrainComponent>(e).GroundDepth);

			const Entity entity{ e, const_cast<Scene*>(this) };
			// Where the view is, so a new world builds around it first and plants stand near it.
			std::optional<glm::vec3> viewer = m_PlantViewPosition;
			if (!viewer)
			{
				if (const Entity camera = const_cast<Scene*>(this)->GetPrimaryCameraEntity())
					viewer = glm::vec3(GetWorldSpaceTransformMatrix(camera)[3]);
			}
			const glm::mat4 terrainTransform = GetWorldSpaceTransformMatrix(entity);
			const glm::vec3 localViewer = terrain->UpdateRenderData(viewer.value_or(m_ViewPosition), terrainTransform);

			StaticMeshSyncInputs inputs;
			inputs.ComponentMaterialTable = &terrain->GetMaterialTable();
			inputs.WorldTransform = terrainTransform;
			inputs.Visible = !IsInactive(e);
			const UUID id = m_Registry.get<IDComponent>(e).ID;
			if (grassField)
			{
				grassField->Transform = inputs.WorldTransform;
				// Only the first field is drawn, so it alone has tracks.
				if (grassFields.empty())
				{
					StampGrass(*terrain, inputs.WorldTransform);
					grassField->Tracks = m_GrassTracks;
					grassField->Time = GetWaterTime();
				}
				grassFields.push_back(std::move(*grassField));
			}
			const std::vector<AssetHandle>& chunks = terrain->GetChunkMeshes();
			for (size_t chunk = 0; chunk < chunks.size(); chunk++)
			{
				const uint64_t chunkID = (uint64_t)id ^ (0x9E3779B97F4A7C15ull * (chunk + 1));
				if (!chunks[chunk])
					continue; // not built yet
				m_TerrainChunkOwners[chunkID] = id;
				inputs.StaticMeshHandle = chunks[chunk];
				inputs.RayTraced = !viewer || terrain->IsChunkRayTraced(chunk, localViewer);
				renderScene->SyncStaticMesh(chunkID, inputs);
			}
			// Roads draw with their own materials, not the ground's.
			inputs.ComponentMaterialTable = nullptr;
			const std::vector<uint8_t> farForest = terrain->GetFarForestFeatures();
			for (size_t road = 0; road < terrain->GetFeatureMeshes().size(); road++)
			{
				inputs.StaticMeshHandle = terrain->GetFeatureMeshes()[road];
				inputs.Visible = !IsInactive(e) && !terrain->IsFeatureHidden(road);
				inputs.RayTraced = !farForest[road];
				renderScene->SyncStaticMesh((uint64_t)id ^ (0xA24BAED4963EE407ull * (road + 1)), inputs);
			}
			inputs.Visible = !IsInactive(e);
			if (viewer)
				terrain->SyncPlants(*renderScene, inputs.WorldTransform, *viewer, (uint64_t)id, inputs.Visible);
		}
		renderScene->SetGrassFields(std::move(grassFields));
		SyncProbesAndDecals(*renderScene);

		renderScene->EndSync();
		return renderScene;
	}

	void Scene::SubmitStaticMeshes(Ref<SceneRenderer> renderer,
		const std::function<bool(Entity)>& isSelected) const
	{
		renderer->SubmitRenderScene(SyncRenderScene(isSelected));

		const SceneRendererOptions& rendererOptions = renderer->GetOptions();
		if (!rendererOptions.ShowPhysicsColliders)
			return;

		auto shouldSubmitCollider = [&](Entity entity)
		{
			if (rendererOptions.PhysicsColliderMode == SceneRendererOptions::PhysicsColliderView::All)
				return true;

			return isSelected ? isSelected(entity) : false;
		};

		auto submitDebugMesh = [&](AssetHandle handle, const glm::mat4& transform, bool isSimpleCollider)
		{
			Ref<StaticMesh> staticMesh;
			Ref<MeshSource> meshSource;
			if (!ResolveStaticMeshDebugAssets(handle, staticMesh, meshSource))
				return;

			renderer->SubmitPhysicsStaticDebugMesh(staticMesh, meshSource, transform, isSimpleCollider);
		};

		{
			auto colliderView = m_Registry.view<const TransformComponent, const BoxColliderComponent>();
			for (auto e : colliderView)
			{
				Entity entity = { e, const_cast<Scene*>(this) };
				if (!shouldSubmitCollider(entity))
					continue;

				const auto& collider = colliderView.get<const BoxColliderComponent>(e);
				const TransformComponent worldTransform = GetWorldSpaceTransform(entity);
				const glm::vec3 physicsScale = glm::max(glm::abs(worldTransform.Scale), glm::vec3(0.001f));
				const glm::vec3 size = glm::max(collider.HalfSize * 2.0f * physicsScale, glm::vec3(0.001f));
				const glm::mat4 transform = GetPhysicsColliderBodyTransform(worldTransform)
					* glm::translate(glm::mat4(1.0f), collider.Offset * physicsScale)
					* glm::scale(glm::mat4(1.0f), size);

				submitDebugMesh(GetColliderDebugPrimitiveMesh(ColliderDebugPrimitive::Box), transform, true);
			}
		}

		{
			auto colliderView = m_Registry.view<const TransformComponent, const SphereColliderComponent>();
			for (auto e : colliderView)
			{
				Entity entity = { e, const_cast<Scene*>(this) };
				if (!shouldSubmitCollider(entity))
					continue;

				const auto& collider = colliderView.get<const SphereColliderComponent>(e);
				const TransformComponent worldTransform = GetWorldSpaceTransform(entity);
				const glm::vec3 physicsScale = glm::max(glm::abs(worldTransform.Scale), glm::vec3(0.001f));
				const float radius = std::max(0.001f, collider.Radius * std::max({ physicsScale.x, physicsScale.y, physicsScale.z }));
				const glm::mat4 transform = GetPhysicsColliderBodyTransform(worldTransform)
					* glm::translate(glm::mat4(1.0f), collider.Offset * physicsScale)
					* glm::scale(glm::mat4(1.0f), glm::vec3(radius));

				submitDebugMesh(GetColliderDebugPrimitiveMesh(ColliderDebugPrimitive::Sphere), transform, true);
			}
		}

		{
			auto colliderView = m_Registry.view<const TransformComponent, const CapsuleColliderComponent>();
			for (auto e : colliderView)
			{
				Entity entity = { e, const_cast<Scene*>(this) };
				if (!shouldSubmitCollider(entity))
					continue;

				const auto& collider = colliderView.get<const CapsuleColliderComponent>(e);
				const TransformComponent worldTransform = GetWorldSpaceTransform(entity);
				const glm::vec3 physicsScale = glm::max(glm::abs(worldTransform.Scale), glm::vec3(0.001f));
				const float radius = std::max(0.001f, collider.Radius * std::max(physicsScale.x, physicsScale.z));
				const float halfHeight = std::max(0.001f, collider.HalfHeight * physicsScale.y);
				const glm::mat4 transform = GetPhysicsColliderBodyTransform(worldTransform)
					* glm::translate(glm::mat4(1.0f), collider.Offset * physicsScale);

				submitDebugMesh(GetCapsuleColliderDebugMesh(radius, halfHeight * 2.0f), transform, true);
			}
		}

		{
			auto controllerView = m_Registry.view<const TransformComponent, const CharacterControllerComponent>();
			for (auto e : controllerView)
			{
				Entity entity = { e, const_cast<Scene*>(this) };
				if (!shouldSubmitCollider(entity) || entity.HasComponent<CapsuleColliderComponent>())
					continue;

				const TransformComponent worldTransform = GetWorldSpaceTransform(entity);
				const glm::vec3 physicsScale = glm::max(glm::abs(worldTransform.Scale), glm::vec3(0.001f));
				const float radius = 0.5f * std::max(physicsScale.x, physicsScale.z);
				const float halfHeight = 0.5f * physicsScale.y;
				const glm::mat4 transform = GetPhysicsColliderBodyTransform(worldTransform);

				submitDebugMesh(GetCapsuleColliderDebugMesh(radius, halfHeight * 2.0f), transform, true);
			}
		}

		{
			auto colliderView = m_Registry.view<const TransformComponent, const MeshColliderComponent>();
			for (auto e : colliderView)
			{
				Entity entity = { e, const_cast<Scene*>(this) };
				if (!shouldSubmitCollider(entity))
					continue;

				const auto& collider = colliderView.get<const MeshColliderComponent>(e);
				const AssetHandle colliderHandle = ResolveMeshColliderHandle(entity, collider);
				if (!colliderHandle)
					continue;

				Ref<StaticMesh> staticMesh;
				Ref<MeshSource> meshSource;
				if (!ResolveStaticMeshDebugAssets(colliderHandle, staticMesh, meshSource))
					continue;

				if (collider.SubmeshIndex < meshSource->GetSubmeshes().size())
					staticMesh = Ref<StaticMesh>::Create(staticMesh->GetMeshSource(), std::vector<uint32_t>{ collider.SubmeshIndex }, false);

				const TransformComponent worldTransform = GetWorldSpaceTransform(entity);
				const glm::vec3 physicsScale = glm::max(glm::abs(worldTransform.Scale), glm::vec3(0.001f));
				const glm::mat4 transform = GetPhysicsColliderBodyTransform(worldTransform)
					* glm::scale(glm::mat4(1.0f), physicsScale);

				renderer->SubmitPhysicsStaticDebugMesh(staticMesh, meshSource, transform, false);
			}
		}
	}

	WaterBodies Scene::GatherWater() const
	{
		WaterBodies water;
		for (auto handle : m_Registry.view<const TransformComponent, const WaterComponent>())
		{
			const auto& component = m_Registry.get<WaterComponent>(handle);
			if (!component.Enabled || IsInactive(handle) || water.Bodies.size() == MaxWaterBodies)
				continue;
			Entity entity{ handle, const_cast<Scene*>(this) };

			const float index = static_cast<float>(water.Bodies.size());
			GPUWaterBody body;
			body.Colour = { glm::clamp(component.Colour, 0.0f, 1.0f), std::max(component.Clarity, 0.01f) };
			body.Waves = { std::max(component.WaveHeight, 0.0f), std::max(component.WaveLength, 0.1f), component.WaveSpeed, glm::radians(component.WindDirection) };
			body.Surface = { glm::clamp(component.Roughness, 0.0f, 1.0f), std::max(component.ShoreFoam, 0.0f), glm::clamp(component.CrestFoam, 0.0f, 1.0f), std::max(component.Caustics, 0.0f) };

			const size_t before = water.Patches.size();
			if (component.Shape == WaterShape::River)
			{
				const float halfWidth = std::max(component.RiverWidth * 0.5f, 0.05f);
				float distance = 0.0f;
				std::optional<glm::vec3> previous;
				float previousHalf = halfWidth;
				for (const UUID child : entity.Children())
				{
					const Entity point = TryGetEntityWithUUID(child);
					if (!point)
						continue;
					const glm::vec3 position = glm::vec3(GetWorldSpaceTransformMatrix(point)[3]);
					// A point's X scale widens or narrows the river there.
					const float half = std::max(halfWidth * point.GetComponent<TransformComponent>().Scale.x, 0.05f);
					if (previous && water.Patches.size() < MaxWaterPatches)
					{
						const glm::vec3 delta = position - *previous;
						const float length = glm::length(glm::vec2(delta.x, delta.z));
						if (length > 0.01f)
						{
							GPUWaterPatch patch;
							patch.Center = { (*previous + position) * 0.5f, index };
							// The overlap closes the wedge a bend would leave open.
							const float wider = std::max(half, previousHalf); // the banks trim what is too wide
							patch.Axis = { delta.x / length, delta.z / length, length * 0.5f + wider * 0.3f, wider };
							float slope = delta.y / length;
							// A river patch is told from a lake by a nonzero rise, so a level one rises imperceptibly.
							if (slope == 0.0f)
								slope = 1e-6f;
							patch.Shape = { slope, component.FlowSpeed, 0.0f, distance + length * 0.5f };
							water.Patches.push_back(patch);
							distance += length;
						}
					}
					previous = position;
					previousHalf = half;
				}
			}
			else if (water.Patches.size() < MaxWaterPatches)
			{
				const glm::mat4 world = GetWorldSpaceTransformMatrix(entity);
				const glm::vec2 scale{ glm::length(glm::vec3(world[0])), glm::length(glm::vec3(world[2])) };
				const glm::vec2 half = glm::max(component.Size * scale * 0.5f, glm::vec2(0.01f));
				glm::vec2 axis{ world[0].x, world[0].z };
				axis = glm::length(axis) > 1e-4f ? glm::normalize(axis) : glm::vec2(1.0f, 0.0f);
				GPUWaterPatch patch;
				patch.Center = { glm::vec3(world[3]), index };
				patch.Axis = { axis, half };
				patch.Shape.z = component.Shape == WaterShape::Ellipse ? 1.0f : 0.0f;
				water.Patches.push_back(patch);
			}
			if (water.Patches.size() != before)
			{
				water.Bodies.push_back(body);
				water.Physics.push_back({ component.Density, component.Drag, component.Buoyancy });
			}
		}
		const float now = GetWaterTime();
		for (const glm::vec4& ripple : m_WaterRipples)
			if (now >= ripple.z && now - ripple.z <= 4.0f)
				water.Ripples.push_back(ripple);
		return water;
	}

	namespace {

		struct ColliderExtent
		{
			glm::vec3 Half;
			glm::vec3 Offset; // from the entity, before its rotation
			float Fill;       // the part of the box the shape fills
		};

		// A body as a box: from its collider, else its scale.
		ColliderExtent ColliderBox(const entt::registry& registry, entt::entity handle, const glm::vec3& scale)
		{
			if (const auto* box = registry.try_get<BoxColliderComponent>(handle))
				return { box->HalfSize * scale, box->Offset * scale, 1.0f };
			if (const auto* sphere = registry.try_get<SphereColliderComponent>(handle))
				return { glm::vec3(sphere->Radius * glm::compMax(scale)), sphere->Offset * scale, 0.52f };
			if (const auto* capsule = registry.try_get<CapsuleColliderComponent>(handle))
				return { glm::vec3(capsule->Radius, capsule->HalfHeight + capsule->Radius, capsule->Radius) * scale, capsule->Offset * scale, 0.65f };
			return { scale * 0.5f, glm::vec3(0.0f), 1.0f };
		}

	}

	void Scene::StampGrass(const Terrain& terrain, const glm::mat4& transform) const
	{
		if (!m_GrassTracks)
			m_GrassTracks = Ref<GrassTracks>::Create();

		const glm::mat4 toLocal = glm::inverse(transform);
		const float scale = std::max(glm::length(glm::vec3(transform[0])), 1e-4f);
		const float time = GetWaterTime();
		std::unordered_map<UUID, glm::vec2> now;
		auto push = [&](entt::entity handle, const glm::vec3& centre, float below, float radius, float strength, bool stays)
		{
			if (radius <= 0.0f || strength <= 0.0f)
				return;
			const glm::vec3 local = glm::vec3(toLocal * glm::vec4(centre, 1.0f));
			float ground;
			// Only what stands in the grass: not what flies over it, nor what passes under a bridge of it.
			if (!terrain.GetHeight(local.x, local.z, ground))
				return;
			const float height = (local.y - ground) * scale;
			if (height - below > 0.8f || height + below < -0.5f)
				return;
			const UUID id = m_Registry.get<IDComponent>(handle).ID;
			const glm::vec2 to(local.x, local.z);
			const auto last = m_GrassPushers.find(id);
			// A jump of more than 4 m is a teleport, not a drive across the field.
			const glm::vec2 from = last != m_GrassPushers.end() && glm::distance(last->second, to) * scale < 4.0f ? last->second : to;
			m_GrassTracks->Stamp(from, to, radius / scale, strength, stays, time);
			now[id] = to;
		};
		auto box = [&](entt::entity handle, float strength, bool stays, float radius)
		{
			const Entity entity{ handle, const_cast<Scene*>(this) };
			if (IsInactive(handle))
				return;
			const glm::mat4 world = const_cast<Scene*>(this)->GetWorldSpaceTransformMatrix(entity);
			const glm::vec3 size{ glm::length(glm::vec3(world[0])), glm::length(glm::vec3(world[1])), glm::length(glm::vec3(world[2])) };
			const auto [half, offset, fill] = ColliderBox(m_Registry, handle, size);
			const glm::vec3 centre = glm::vec3(world[3]) + glm::mat3(world) * offset;
			// A pusher's own radius also says how far below its centre it reaches.
			push(handle, centre, radius >= 0.0f ? std::max(radius, half.y) : half.y, radius >= 0.0f ? radius : std::max(half.x, half.z), strength, stays);
		};

		for (auto handle : m_Registry.view<const GrassPusherComponent, const TransformComponent, const IDComponent>())
		{
			const auto& pusher = m_Registry.get<GrassPusherComponent>(handle);
			box(handle, pusher.Strength, pusher.LeavesTracks, pusher.Radius);
		}
		for (auto handle : m_Registry.view<const CharacterControllerComponent, const TransformComponent, const IDComponent>(entt::exclude<GrassPusherComponent>))
			box(handle, 1.0f, false, -1.0f);
		for (auto handle : m_Registry.view<const RigidBodyComponent, const TransformComponent, const IDComponent>(entt::exclude<GrassPusherComponent, CharacterControllerComponent>))
			if (m_Registry.get<RigidBodyComponent>(handle).BodyType != EBodyType::Static)
				box(handle, 1.0f, false, -1.0f);
		m_GrassPushers = std::move(now);
	}

	void Scene::ApplyWaterForces(const WaterBodies& water, float fixedTimestep)
	{
		if (std::none_of(water.Physics.begin(), water.Physics.end(), [](const WaterPhysics& body) { return body.Buoyancy; }))
			return;

		const float time = GetWaterTime();
		for (auto handle : m_Registry.view<const RigidBodyComponent>())
		{
			Entity entity{ handle, this };
			Ref<PhysicsBody> body = m_PhysicsScene->GetBody(entity);
			if (!body || !body->IsDynamic())
				continue;

			// The body as a box: from its collider, else its scale.
			const glm::mat4 world = GetWorldSpaceTransformMatrix(entity);
			const glm::vec3 scale{ glm::length(glm::vec3(world[0])), glm::length(glm::vec3(world[1])), glm::length(glm::vec3(world[2])) };
			const auto [half, offset, fill] = ColliderBox(m_Registry, handle, scale);

			const glm::quat rotation = body->GetRotation();
			const glm::vec3 centre = body->GetTranslation() + rotation * offset;
			const glm::mat3 axes = glm::mat3_cast(rotation);
			const float volume = 8.0f * half.x * half.y * half.z * fill;
			const float mass = body->GetMass();
			const glm::vec3 velocity = body->GetLinearVelocity(), spin = body->GetAngularVelocity();

			float submerged = 0.0f;
			const WaterPhysics* in = nullptr;
			std::optional<WaterSample> surface;
			for (int corner = 0; corner < 8; corner++)
			{
				const glm::vec3 local = half * 0.5f * glm::vec3(corner & 1 ? 1.0f : -1.0f, corner & 2 ? 1.0f : -1.0f, corner & 4 ? 1.0f : -1.0f);
				const glm::vec3 point = centre + axes * local;
				const auto sample = SampleWater(water, { point.x, point.z }, time);
				if (!sample || !water.Physics[sample->Body].Buoyancy)
					continue;
				// Each corner stands for an eighth of the box, as tall as half of it.
				const float height = std::max(std::abs(axes[0].y) * half.x + std::abs(axes[1].y) * half.y + std::abs(axes[2].y) * half.z, 0.01f);
				const float wet = glm::clamp((sample->Height - point.y) / height + 0.5f, 0.0f, 1.0f);
				if (wet <= 0.0f)
					continue;
				in = &water.Physics[sample->Body];
				surface = sample;
				submerged += wet / 8.0f;

				// Never more than four times its weight, so a light, large body cannot be shot out of the water.
				const float lift = std::min(in->Density * 9.81f * volume, mass * 9.81f * 4.0f) * wet / 8.0f;
				const glm::vec3 pointVelocity = velocity + glm::cross(spin, point - body->GetTranslation());
				const float drag = std::min(in->Drag * 2.0f, 0.5f / fixedTimestep) * mass * wet / 8.0f;
				body->AddForce(glm::vec3(0.0f, lift, 0.0f) - (pointVelocity - sample->Flow) * drag, point, EForceMode::Force);
			}
			if (!in)
			{
				m_WaterRippleTimes.erase(entity.GetUUID());
				continue;
			}
			body->AddTorque(-spin * std::min(in->Drag, 0.5f / fixedTimestep) * mass * glm::dot(half, half) * 0.3f * submerged);

			// A ring when it hits the water, then while it moves through the surface.
			const float speed = glm::length(velocity - surface->Flow);
			const auto last = m_WaterRippleTimes.find(entity.GetUUID());
			if (submerged < 0.98f && speed > 0.25f && (last == m_WaterRippleTimes.end() || time - last->second > 0.35f))
			{
				if (m_WaterRipples.size() >= MaxWaterRipples)
					m_WaterRipples.erase(m_WaterRipples.begin());
				m_WaterRipples.push_back({ centre.x, centre.z, time, std::min(speed * glm::compMax(half) * (last == m_WaterRippleTimes.end() ? 2.0f : 1.0f), 4.0f) });
				m_WaterRippleTimes[entity.GetUUID()] = time;
			}
		}
	}

	float Scene::GetWaterTime() const
	{
		// Waves move in the editor too; while playing they follow the game clock, so pausing freezes them.
		return m_IsRunning || m_PhysicsScene ? m_WaterClock : Application::Get().GetTime();
	}

	const WindState& Scene::UpdateWind() const
	{
		const WindComponent* settings = nullptr;
		for (auto entity : m_Registry.view<const WindComponent>())
		{
			const auto& wind = m_Registry.get<WindComponent>(entity);
			if (wind.Enabled && !IsInactive(entity))
			{
				settings = &wind;
				break;
			}
		}
		m_Wind.Speed = settings ? std::max(settings->Speed, 0.0f) : 0.0f;
		if (settings)
		{
			const float direction = glm::radians(settings->Direction);
			m_Wind.Direction = { std::cos(direction), std::sin(direction) };
			m_Wind.GustSize = std::max(settings->GustSize, 1.0f);
			m_Wind.Gustiness = glm::clamp(settings->Gustiness, 0.0f, 1.0f);
		}
		// The waves' clock, so pausing Play stills the wind too. A second call at the same moment moves nothing.
		const float now = GetWaterTime();
		AdvanceWind(m_Wind, glm::clamp(now - m_WindClock, 0.0f, 0.25f));
		m_WindClock = now;
		m_Wind.Time = std::fmod(now, 3600.0f);
		return m_Wind;
	}

	static GPUFogVolume MakeFogVolume(const glm::mat4& world, const FogVolumeComponent& volume)
	{
		GPUFogVolume data;
		data.WorldToVolume = glm::inverse(world * glm::scale(glm::mat4(1.0f), glm::max(volume.Size, glm::vec3(0.01f))));
		const float density = std::max(volume.Density, 0.0f);
		data.Scattering = { glm::clamp(volume.Albedo, 0.0f, 1.0f) * density, density };
		data.Medium = { glm::clamp(volume.Anisotropy, -0.95f, 0.95f), std::max(volume.EmissiveIntensity, 0.0f),
			std::max(volume.AmbientIntensity, 0.0f), 0.0f };
		data.Shape = { static_cast<float>(volume.Shape), static_cast<float>(volume.Blend), glm::clamp(volume.Softness, 0.001f, 1.0f),
			glm::clamp(volume.NoiseStrength, 0.0f, 1.0f) };
		data.Wind = { volume.Wind, std::max(volume.NoiseScale, 0.05f) };
		return data;
	}

	void Scene::SyncProbesAndDecals(::Lux::RenderScene& renderScene) const
	{
		std::vector<SceneReflectionProbe> probes;
		for (auto entity : m_Registry.view<const TransformComponent, const ReflectionProbeComponent>())
		{
			const auto& probe = m_Registry.get<ReflectionProbeComponent>(entity);
			if (!probe.Enabled || !probe.BakedEnvironment || IsInactive(entity))
				continue;
			Ref<Environment> environment = AssetManager::GetAsset<Environment>(probe.BakedEnvironment);
			if (!environment)
				continue;

			const glm::mat4 world = GetWorldSpaceTransformMatrix(Entity{ entity, const_cast<Scene*>(this) });
			probes.push_back(MakeReflectionProbe(world, probe.Size, probe.BlendDistance, probe.Intensity, environment));
		}
		renderScene.SetReflectionProbes(std::move(probes));

		std::vector<SceneDecal> decals;
		for (auto entity : m_Registry.view<const TransformComponent, const DecalComponent>())
		{
			const auto& decal = m_Registry.get<DecalComponent>(entity);
			if (!decal.Enabled || !decal.Material || decal.Opacity <= 0.0f || IsInactive(entity))
				continue;
			const glm::mat4 world = GetWorldSpaceTransformMatrix(Entity{ entity, const_cast<Scene*>(this) });
			const float fade = m_HasViewPosition
				? DrawDistanceFade(glm::vec3(world[3]), glm::length(decal.Size) * 0.5f, m_ViewPosition, decal.MaxDrawDistance) : 1.0f;
			if (fade <= 0.0f)
				continue;
			decals.push_back(MakeDecal(world, decal.Size, decal.Opacity * fade, decal.NormalStrength, decal.AffectSurface, decal.AngleLimit, decal.SortOrder, decal.Material));
		}
		renderScene.SetDecals(std::move(decals));

		std::vector<GPUFogVolume> volumes;
		for (auto entity : m_Registry.view<const TransformComponent, const FogVolumeComponent>())
		{
			const auto& volume = m_Registry.get<FogVolumeComponent>(entity);
			if (!volume.Enabled || IsInactive(entity))
				continue;
			const glm::mat4 world = GetWorldSpaceTransformMatrix(Entity{ entity, const_cast<Scene*>(this) });
			volumes.push_back(MakeFogVolume(world, volume));
		}
		// Additive volumes first, so that an alpha one can carve an interior out of them.
		std::stable_partition(volumes.begin(), volumes.end(), [](const GPUFogVolume& v) { return v.Shape.y == 0.0f; });
		renderScene.SetFogVolumes(std::move(volumes));

		renderScene.SetWater(GatherWater(), GetWaterTime());

		SceneFogTerrain fogTerrain;
		for (auto entity : m_Registry.view<const TransformComponent, const TerrainComponent>())
		{
			const AssetHandle handle = m_Registry.get<TerrainComponent>(entity).Terrain;
			if (!handle || IsInactive(entity) || AssetManager::GetAssetType(handle) != AssetType::Terrain)
				continue;
			fogTerrain.Asset = AssetManager::GetAsset<Terrain>(handle);
			fogTerrain.World = GetWorldSpaceTransformMatrix(Entity{ entity, const_cast<Scene*>(this) });
			if (fogTerrain.Asset)
				break;
		}
		renderScene.SetFogTerrain(std::move(fogTerrain));
	}

	void Scene::RenderProbeView(Ref<SceneRenderer> renderer, const SceneRendererCamera& camera)
	{
		if (!renderer || !renderer->IsReady())
			return;

		FrameRenderPacket packet;
		packet.Camera = camera;
		RefreshInactiveEntities();
		packet.Lights = CollectLightEnvironment();
		// A probe is captured whole, wherever the last view was.
		packet.Lights.PointLightDistances.clear();
		packet.Lights.SpotLightDistances.clear();
		packet.Lights.AreaLightDistances.clear();
		const bool hadViewPosition = std::exchange(m_HasViewPosition, false);
		packet.SkyEnvironment = CollectEnvironment(packet.Lights, packet.EnvironmentIntensity, packet.EnvironmentLod, packet.EnvironmentRotation);
		packet.PostProcess = m_PostProcessSettings;
		packet.Meshes = SyncRenderSceneMirror(m_ProbeRenderScene, nullptr);
		packet.Valid = true;
		SubmitRenderPacket(renderer, packet);
		m_HasViewPosition = hadViewPosition;
	}

	void Scene::Render3D(const EditorCamera& camera, Ref<SceneRenderer> renderer,
		const std::function<bool(Entity)>& isSelected)
	{
		if (!renderer || !renderer->IsReady())
			return;

		FrameRenderPacket packet;
		{
			LUX_PROFILE_SCOPE("Scene::BuildRenderPacket");
			BuildRenderPacketEditor(packet, camera, renderer, isSelected);
		}
		SubmitRenderPacket(renderer, packet);
	}

	void Scene::EnsureCloudLayer()
	{
		if (m_Registry.view<CloudLayerComponent>().empty())
			CreateEntity("Environment Clouds").AddComponent<CloudLayerComponent>();
	}

	void Scene::CaptureClouds(FrameRenderPacket& packet)
	{
		for (auto entity : m_Registry.view<const CloudLayerComponent>())
		{
			if (!IsInactive(entity))
				packet.CloudLayer = m_Registry.get<CloudLayerComponent>(entity);
			break;
		}

		for (auto entity : m_Registry.view<const TransformComponent, const VolumetricCloudComponent>())
		{
			const auto& component = m_Registry.get<VolumetricCloudComponent>(entity);
			if (!component.Enabled || IsInactive(entity))
				continue;
			if (packet.Clouds.size() == MaxClouds)
				break;

			CloudShapeCache& cache = m_CloudShapes[entity];
			if (!cache.Ellipsoids || cache.Params != component.Shape)
				cache = { component.Shape, std::make_shared<const std::vector<CloudEllipsoid>>(GenerateCloudShape(component.Shape)) };

			const Entity wrapped{ entity, this };
			SceneRendererCloud cloud;
			cloud.Transform = GetWorldSpaceTransformMatrix(wrapped);
			cloud.Extents = glm::max(component.Shape.Extents, glm::vec3(0.1f));
			cloud.Ellipsoids = cache.Ellipsoids;
			cloud.Softness = component.Softness;
			cloud.Fluid = component.Fluid;
			cloud.Seed = component.Shape.Seed;
			cloud.Erosion = component.Erosion;
			cloud.NoiseScale = component.NoiseScale;
			cloud.Wind = component.Wind;
			cloud.Material = component.Material;
			cloud.ShadowDensityScale = component.ShadowDensityScale;
			cloud.EntityID = static_cast<uint64_t>(m_Registry.get<IDComponent>(entity).ID);
			packet.Clouds.push_back(std::move(cloud));
		}
	}

	void Scene::BuildRenderPacketEditor(FrameRenderPacket& packet, const EditorCamera& camera,
		Ref<SceneRenderer> renderer, const std::function<bool(Entity)>& isSelected)
	{
		// Set up the SceneRendererCamera from the EditorCamera
		SceneRendererCamera& sceneCamera = packet.Camera;
		sceneCamera.Camera.SetProjectionMatrix(camera.GetProjectionMatrix(), camera.GetUnReversedProjectionMatrix());
		sceneCamera.ViewMatrix = camera.GetViewMatrix();
		sceneCamera.Near = camera.GetNearClip();
		sceneCamera.Far = camera.GetFarClip();
		sceneCamera.FOV = camera.GetVerticalFOV();

		packet.Overlay2DView = camera.GetViewMatrix();
		packet.Overlay2DViewProjection = camera.GetViewProjection();

		// Collect light / environment / volumes (all read-only on the registry)
		RefreshInactiveEntities();
		m_ViewPosition = glm::vec3(glm::inverse(packet.Camera.ViewMatrix)[3]);
		m_HasViewPosition = true;
		packet.Lights = CollectLightEnvironment();
		packet.SkyEnvironment = CollectEnvironment(packet.Lights, packet.EnvironmentIntensity, packet.EnvironmentLod, packet.EnvironmentRotation);
		packet.PostProcess = m_PostProcessSettings;

		// Mesh proxies, 2D overlay items and physics-collider debug meshes
		Timer meshSyncTimer;
		packet.Meshes = SyncRenderScene(isSelected);
		packet.MeshSyncMs = meshSyncTimer.ElapsedMillis();
		CaptureDraw2D(packet);
		CaptureClouds(packet);
		CaptureParticles(packet);
		CaptureColliderDebug(packet, renderer, isSelected);
		CaptureAudioZones(packet, isSelected);
		CaptureSkeletonLines(packet, isSelected);
		CaptureScriptDebugLines(packet);

		packet.Valid = true;
	}

	void Scene::AddDebugLine(const glm::vec3& start, const glm::vec3& end, const glm::vec4& color, float duration, bool depthTest)
	{
		const ScriptDebugLine line{ start, end, color, !depthTest, duration };
		if (duration > 0.0f)
			m_DebugLinesTimed.push_back(line);
		else
			(m_DrawingFixedStep ? m_DebugLinesFixed : m_DebugLinesFrame).push_back(line);
	}

	void Scene::CaptureScriptDebugLines(FrameRenderPacket& packet) const
	{
#ifndef LUX_DIST
		for (const auto* lines : { &m_DebugLinesFrame, &m_DebugLinesFixed, &m_DebugLinesTimed })
		{
			for (const ScriptDebugLine& line : *lines)
				packet.ScriptLines.push_back({ line.Start, line.End, line.Color, line.OnTop });
		}
#else
		(void)packet;
#endif
	}

	void Scene::CaptureSkeletonLines(FrameRenderPacket& packet, const std::function<bool(Entity)>& isSelected)
	{
		if (!isSelected)
			return;
		constexpr glm::vec4 boneColor{ 0.2f, 0.9f, 0.8f, 1.0f };
		for (auto handle : m_Registry.view<SkeletonComponent>())
		{
			Entity entity{ handle, this };
			const SkeletonComponent& component = entity.GetComponent<SkeletonComponent>();
			if (!component.Enabled || !isSelected(entity) || IsInactive(entity))
				continue;
			Ref<Skeleton> skeleton = AssetManager::GetAsset<Skeleton>(component.SkeletonAsset);
			if (!skeleton || skeleton->IsEmpty())
				continue;
			// The animated pose when a clip has produced one, else the rest pose.
			const std::vector<glm::mat4>& pose = component.State.ModelPose.size() == skeleton->GetNumBones() ? component.State.ModelPose : skeleton->GetModelSpaceRestPose();
			const glm::mat4 world = GetWorldSpaceTransformMatrix(entity);
			for (uint32_t bone = 0; bone < skeleton->GetNumBones() && bone < pose.size(); bone++)
			{
				const uint32_t parent = skeleton->GetParentBoneIndex(bone);
				if (parent == Skeleton::NullIndex || parent >= pose.size())
					continue;
				packet.ScriptLines.push_back({ glm::vec3(world * pose[parent][3]), glm::vec3(world * pose[bone][3]), boneColor, true });
			}
		}
	}

	void Scene::CaptureAudioZones(FrameRenderPacket& packet, const std::function<bool(Entity)>& isSelected)
	{
		if (!isSelected)
			return;
		constexpr glm::vec4 boundaryColor{ 0.35f, 0.75f, 1.0f, 1.0f };
		constexpr glm::vec4 blendColor{ 0.35f, 0.75f, 1.0f, 0.4f };
		ForEachAudioZoneLine(isSelected, [&](Entity, const glm::vec3& a, const glm::vec3& b, bool secondary)
			{
				packet.AudioZoneLines.push_back({ a, b, secondary ? blendColor : boundaryColor });
			});
	}

	// Zones draw their boundary and, when BlendDistance > 0, the inner full-weight margin
	// (secondary). Portals draw the full opening (secondary) and the remaining shutter.
	void Scene::ForEachAudioZoneLine(const std::function<bool(Entity)>& include, const AudioZoneLineVisitor& visit)
	{
		constexpr int segments = 48;
		for (auto handle : m_Registry.view<TransformComponent, AudioPortalComponent>())
		{
			Entity entity{ handle, this };
			if (!include(entity))
				continue;
			const auto& portal = entity.GetComponent<AudioPortalComponent>();
			AudioGeometryInput input;
			input.Entity = entity.GetUUID();
			input.Portal = true;
			input.Open = portal.Open;
			input.HalfExtents = portal.HalfExtents;
			input.Transform = GetWorldSpaceTransformMatrix(entity);
			if (!AudioGeometrySystem::Validate(input))
				continue;
			for (int shutter = 0; shutter < 2; ++shutter)
			{
				if (shutter && (!portal.Enabled || portal.Open == 1))
					continue;
				const auto transform = shutter ? AudioGeometrySystem::PortalTransform(input) : glm::scale(input.Transform, portal.HalfExtents);
				glm::vec3 corners[8];
				for (int i = 0; i < 8; ++i)
					corners[i] = glm::vec3(transform * glm::vec4(i & 1 ? 1 : -1, i & 2 ? 1 : -1, i & 4 ? 1 : -1, 1));
				for (int i = 0; i < 8; ++i)
					for (int axis = 0; axis < 3; ++axis)
						if (!(i & (1 << axis)))
							visit(entity, corners[i], corners[i | (1 << axis)], !shutter);
			}
		}
		for (auto handle : m_Registry.view<TransformComponent, AudioZoneComponent>())
		{
			Entity entity{ handle, this };
			if (!include(entity))
				continue;
			const auto& component = entity.GetComponent<AudioZoneComponent>();
			const auto volume = GetAudioZoneVolume(entity);
			if (!volume.Valid || !AudioZoneSystem::Validate(component))
				continue;
			for (int margin = 0; margin < 2; ++margin)
			{
				const float inset = margin ? component.BlendDistance : 0.0f;
				if (margin && inset == 0.0f)
					continue;
				auto line = [&](glm::vec3 a, glm::vec3 b) { visit(entity, a, b, margin != 0); };
				if (volume.Type == AudioZoneVolume::Shape::Box)
				{
					const glm::mat4 inverse = glm::inverse(volume.Transform);
					glm::vec3 half = volume.HalfExtents;
					for (int axis = 0; axis < 3; ++axis)
						half[axis] -= inset * glm::length(glm::vec3(inverse[0][axis], inverse[1][axis], inverse[2][axis]));
					if (glm::any(glm::lessThanEqual(half, glm::vec3(0.0f))))
						continue;
					glm::vec3 corners[8];
					for (int i = 0; i < 8; ++i)
						corners[i] = glm::vec3(volume.Transform * glm::vec4(half * glm::vec3(i & 1 ? 1 : -1, i & 2 ? 1 : -1, i & 4 ? 1 : -1), 1.0f));
					for (int i = 0; i < 8; ++i)
						for (int axis = 0; axis < 3; ++axis)
							if (!(i & (1 << axis)))
								line(corners[i], corners[i | (1 << axis)]);
				}
				else
				{
					const glm::vec3 scale(glm::length(glm::vec3(volume.Transform[0])), glm::length(glm::vec3(volume.Transform[1])), glm::length(glm::vec3(volume.Transform[2])));
					const bool capsule = volume.Type == AudioZoneVolume::Shape::Capsule;
					const float radius = volume.Radius * (capsule ? std::max(scale.x, scale.z) : std::max({ scale.x, scale.y, scale.z })) - inset;
					if (radius <= 0.0f)
						continue;
					const float height = capsule ? volume.HalfHeight * scale.y : 0.0f;
					const glm::vec3 up = glm::vec3(volume.Transform[1]) / scale.y;
					const glm::vec3 seed = std::abs(up.x) < 0.9f ? glm::vec3(1, 0, 0) : glm::vec3(0, 0, 1);
					const glm::vec3 right = glm::normalize(glm::cross(seed, up));
					const glm::vec3 forward = glm::cross(up, right);
					const glm::vec3 center(volume.Transform[3]);
					for (int plane = 0; plane < 3; ++plane)
					{
						auto point = [&](float angle)
						{
							const float c = std::cos(angle), s = std::sin(angle);
							return plane == 0 ? center + radius * (right * c + forward * s)
								: center + (plane == 1 ? right : forward) * (radius * c) + up * (radius * s + (s >= 0 ? height : -height));
						};
						for (int i = 0; i < segments; ++i)
						{
							const auto a = point(glm::two_pi<float>() * static_cast<float>(i) / segments);
							const auto b = point(glm::two_pi<float>() * static_cast<float>(i + 1) / segments);
							if (plane == 0 && capsule)
							{
								line(a + up * height, b + up * height);
								line(a - up * height, b - up * height);
							}
							else
								line(a, b);
						}
					}
				}
			}
		}
	}

	void Scene::UpdateUI(Timestep ts)
	{
		m_UIEvents = std::move(m_UIQueued);
		m_UIQueued.clear();
		if (m_Registry.view<UICanvasComponent>().empty())
		{
			m_UITyped.clear();
			m_UIPointer.Scroll = 0.0f;
			UIScriptBindings::Dispatch(*this);
			return;
		}

		UI::FrameInput input;
		input.Mouse = m_UIPointer;
		input.Typed = std::move(m_UITyped);
		m_UITyped.clear();
		input.DeltaTime = static_cast<float>(ts);
		// A rebind screen is listening: what it waits for must not also click or move the focus.
		const bool rebinding = InputActions::IsCapturing();
		if (rebinding)
			input.Mouse.Present = false;
		if (m_UIKeyboard && !rebinding)
		{
			input.Edit = UI::ReadEditKeys(input.DeltaTime, m_UIKeyHeld);
			input.Navigate = UI::ReadNavigation(input.DeltaTime, m_UINavHeld);
		}
		else
		{
			input.Typed.clear();
		}
		std::vector<UI::Event> fromInput = UI::UpdateInteraction(*this, m_UIState, { (float)m_ViewportWidth, (float)m_ViewportHeight }, input);
		m_UIEvents.insert(m_UIEvents.end(), fromInput.begin(), fromInput.end());
		m_UIPointer.Scroll = 0.0f;
		UIScriptBindings::Dispatch(*this);
	}

	// The part of the collider list a system reads: none without Collision, the 2D ones for a 2D system.
	static void SetParticleColliderRange(Particles::GPUHeader& header, const Particles::Settings& settings, const std::shared_ptr<const std::vector<Particles::Collider>>& colliders, uint32_t count3D)
	{
		if (!settings.Collision || !colliders)
			return;
		const bool planar = settings.Mode == Particles::RenderMode::Sprite2D;
		header[34].y = static_cast<float>(planar ? count3D : 0u);
		header[34].z = static_cast<float>(planar ? static_cast<uint32_t>(colliders->size()) - count3D : count3D);
	}

	void Scene::CaptureDraw2D(FrameRenderPacket& packet)
	{
		using Draw2DItem = FrameRenderPacket::Draw2DItem;

		// A 2D camera's solid background is the first item, so everything else draws over it. It is the
		// view rectangle unprojected at mid depth, which only makes sense for an orthographic view.
		{
			const glm::mat4& viewProjection = packet.Overlay2DViewProjection;
			const bool orthographic = std::abs(viewProjection[0][3]) + std::abs(viewProjection[1][3]) + std::abs(viewProjection[2][3]) < 1e-6f;
			const Entity cameraEntity = orthographic ? GetPrimaryCameraEntity() : Entity{};
			if (cameraEntity && cameraEntity.GetComponent<CameraComponent>().SolidBackground)
			{
				const glm::mat4 inverse = glm::inverse(viewProjection);
				const auto unproject = [&inverse](float x, float y)
				{
					const glm::vec4 point = inverse * glm::vec4(x, y, 0.5f, 1.0f);
					return glm::vec3(point) / point.w;
				};
				const glm::vec3 center = unproject(0.0f, 0.0f);
				const glm::vec3 right = unproject(1.0f, 0.0f) - center;
				const glm::vec3 up = unproject(0.0f, 1.0f) - center;

				Draw2DItem item;
				item.Type = Draw2DItem::Kind::Quad;
				item.Transform = glm::mat4(glm::vec4(right * 2.0f, 0.0f), glm::vec4(up * 2.0f, 0.0f),
					glm::vec4(glm::normalize(glm::cross(right, up)), 0.0f), glm::vec4(center, 1.0f));
				item.Color = cameraEntity.GetComponent<CameraComponent>().BackgroundColor;
				packet.Draw2D.push_back(std::move(item));
			}
		}

		// Sprites, circles and text are sorted together by sorting layer, order in layer, then depth (farthest
		// first). The renderer batches quads, text and circles separately, so the order holds within each kind.
		struct SortedItem
		{
			uint32_t Rank;
			int32_t Order;
			float Depth;
			Draw2DItem Item;
		};
		std::vector<SortedItem> sorted;
		const Ref<Project> project = Project::GetActive();
		const auto rankOf = [&project](uint32_t layer) { return project ? project->GetSortingLayerRank(layer) : 0u; };
		const auto depthOf = [&packet](const glm::mat4& transform) { return (packet.Overlay2DView * transform[3]).z; };

		// Draw sprites
		{
			auto group = m_Registry.group<TransformComponent>(entt::get<SpriteRendererComponent>);
			for (auto entity : group)
			{
				auto& sprite = group.get<SpriteRendererComponent>(entity);
				if (!sprite.Enabled || IsInactive(entity))
					continue;

				Draw2DItem item;
				item.Transform = GetWorldSpaceTransformMatrix(Entity{ entity, this });
				item.Color = sprite.Color;
				item.TilingFactor = sprite.TilingFactor;
				item.UV0 = sprite.UVStart;
				item.UV1 = sprite.UVEnd;
				if (const Ref<SpriteSheet> sheet = sprite.Sheet ? AssetManager::GetAsset<SpriteSheet>(sprite.Sheet) : nullptr; sheet && !sheet->Frames.empty())
				{
					// A sheet frame: the sheet's texture, the frame's rectangle, sized and anchored by the frame.
					const uint32_t frame = static_cast<uint32_t>(std::clamp<int32_t>(sprite.SpriteIndex, 0, static_cast<int32_t>(sheet->Frames.size()) - 1));
					item.Texture = AssetManager::GetAsset<Texture2D>(sheet->Texture);
					item.TilingFactor = 1.0f;
					if (item.Texture)
						sheet->GetFrameUV(frame, glm::ivec2(item.Texture->GetSourceSize()), item.UV0, item.UV1);
				}
				else
					item.Texture = AssetManager::GetAsset<Texture2D>(sprite.Texture);
				item.Transform = GetSpriteQuadTransform(item.Transform, sprite);
				item.Type = item.Texture ? Draw2DItem::Kind::TexturedQuad : Draw2DItem::Kind::Quad;
				item.PointFilter = sprite.PointFilter;
				const float depth = depthOf(item.Transform);
				sorted.push_back({ rankOf(sprite.SortingLayer), sprite.OrderInLayer, depth, std::move(item) });
			}
		}

		// Draw tilemaps: one item per visible layer, with only the tiles the view can see.
		{
			auto view = m_Registry.view<TransformComponent, TilemapComponent>();
			for (auto entity : view)
			{
				auto& tilemap = view.get<TilemapComponent>(entity);
				if (!tilemap.Enabled || IsInactive(entity))
					continue;

				const Ref<SpriteSheet> tileSet = tilemap.TileSet ? AssetManager::GetAsset<SpriteSheet>(tilemap.TileSet) : nullptr;
				if (!tileSet)
					continue;
				const Ref<Texture2D> texture = AssetManager::GetAsset<Texture2D>(tileSet->Texture);
				const glm::ivec2 textureSize = texture ? glm::ivec2(texture->GetSourceSize()) : glm::ivec2(0);

				const glm::mat4 world = GetWorldSpaceTransformMatrix(Entity{ entity, this });
				Tilemap::CellRect view2D;
				const bool culled = Tilemap::ComputeVisibleCells(packet.Overlay2DViewProjection, world, tilemap.CellSize, view2D);
				for (const TilemapLayer& layer : tilemap.Layers)
				{
					if (!layer.Visible || layer.Cells.empty())
						continue;

					Draw2DItem item;
					item.Type = Draw2DItem::Kind::Tiles;
					item.Transform = world * glm::scale(glm::mat4(1.0f), glm::vec3(tilemap.CellSize, 1.0f));
					item.Texture = texture;
					item.PointFilter = tilemap.PointFilter;

					const auto addTile = [&](int32_t x, int32_t y, int32_t tile)
					{
						Draw2DItem::Tile entry;
						entry.Cell = { static_cast<float>(x), static_cast<float>(y) };
						if (tile < 0 || static_cast<size_t>(tile) >= tileSet->Frames.size())
							return; // a tile the sheet no longer has draws nothing
						if (texture) // without one the tile is a plain coloured quad, like a sprite with no texture
							tileSet->GetFrameUV(static_cast<uint32_t>(tile), textureSize, entry.UV0, entry.UV1);
						item.Tiles.push_back(entry);
					};
					// A small view walks its cells; a small map walks its tiles.
					if (culled && static_cast<int64_t>(view2D.Width) * view2D.Height < static_cast<int64_t>(layer.Cells.size()))
					{
						for (int32_t y = view2D.Y; y < view2D.Y + view2D.Height; y++)
						{
							for (int32_t x = view2D.X; x < view2D.X + view2D.Width; x++)
							{
								if (const int32_t tile = Tilemap::GetTile(layer, x, y); tile >= 0)
									addTile(x, y, tile);
							}
						}
					}
					else
					{
						for (const auto& [key, tile] : layer.Cells)
						{
							const int32_t x = Tilemap::KeyX(key), y = Tilemap::KeyY(key);
							if (!culled || view2D.Contains(x, y))
								addTile(x, y, tile);
						}
					}
					if (item.Tiles.empty())
						continue;
					const float depth = depthOf(item.Transform);
					sorted.push_back({ rankOf(tilemap.SortingLayer), tilemap.OrderInLayer, depth, std::move(item) });
				}
			}
		}

		// Draw particles: one item per 2D system, its particles older first.
		{
			auto view = m_Registry.view<TransformComponent, ParticleSystemComponent>();
			for (auto entity : view)
			{
				const auto& particles = view.get<ParticleSystemComponent>(entity);
				if (!particles.Enabled || IsInactive(entity) || particles.Settings.Mode != Particles::RenderMode::Sprite2D)
					continue;
				const Entity owner{ entity, this };
				const auto found = m_ParticleStates.find(owner.GetUUID());
				if (found == m_ParticleStates.end() || found->second.Count() == 0)
					continue;

				Draw2DItem item;
				item.Type = Draw2DItem::Kind::Particles;
				item.Transform = GetWorldSpaceTransformMatrix(owner);
				item.Texture = AssetManager::GetAsset<Texture2D>(particles.Texture);
				if (!IsParticleSystemNear(particles, glm::vec3(item.Transform[3])))
					continue;
				const bool gpu = found->second.GPU != nullptr;
				packet.ParticleColliders = m_ParticleColliders;
				// Renderer2D only blends with alpha: GPU systems and the other blend modes are drawn by the particle shader.
				if (gpu || particles.Settings.BlendMode != Particles::Blend::Alpha)
				{
					auto batch = std::make_shared<SceneRendererParticleBatch>();
					if (gpu)
					{
						batch->GPU = found->second.GPU;
						batch->Header = Particles::MakeGPUHeader(*found->second.GPU, particles.Settings, item.Transform, found->second.Program.get());
						SetParticleColliderRange(batch->Header, particles.Settings, m_ParticleColliders, m_ParticleColliders3D);
						[[maybe_unused]] static const bool s_Logged = (LUX_CORE_INFO_TAG("Renderer", "GPU 2D particles: drawing from the GPU ring"), true);
					}
					else
						Particles::Fill(found->second, particles.Settings, item.Transform, glm::vec3(0.0f), batch->Instances);
					batch->BlendMode = particles.Settings.BlendMode;
					batch->Texture = item.Texture;
					batch->SoftDistance = -1.0f; // the 2D pass tests depth itself
					item.GPUParticles = std::move(batch);
				}
				else
					Particles::Fill(found->second, particles.Settings, item.Transform, glm::vec3(0.0f), item.ParticleInstances);
				const float depth = depthOf(item.Transform);
				sorted.push_back({ rankOf(particles.SortingLayer), particles.OrderInLayer, depth, std::move(item) });
			}
		}

		// Draw circles
		{
			auto view = m_Registry.view<TransformComponent, CircleRendererComponent>();
			for (auto entity : view)
			{
				auto& circle = view.get<CircleRendererComponent>(entity);
				if (!circle.Enabled || IsInactive(entity))
					continue;

				Draw2DItem item;
				item.Type = Draw2DItem::Kind::Circle;
				item.Thickness = circle.Thickness;
				item.Fade = circle.Fade;
				item.Transform = GetWorldSpaceTransformMatrix(Entity{ entity, const_cast<Scene*>(this) });
				item.Color = circle.Color;
				const float depth = depthOf(item.Transform);
				sorted.push_back({ rankOf(circle.SortingLayer), circle.OrderInLayer, depth, std::move(item) });
			}
		}

		// Draw text
		{
			auto view = m_Registry.view<TransformComponent, TextComponent>();
			for (auto entity : view)
			{
				auto& text = view.get<TextComponent>(entity);
				if (!text.Enabled || IsInactive(entity))
					continue;

				Ref<Font> font = Font::GetFontAssetForTextComponent(text);
				if (!font)
					continue;

				Draw2DItem item;
				item.Type = Draw2DItem::Kind::Text;
				item.Transform = GetWorldSpaceTransformMatrix(Entity{ entity, const_cast<Scene*>(this) });
				item.Color = text.Color;
				item.FontAsset = font;
				item.Text = Localization::Translate(text.TextString);
				item.MaxWidth = text.MaxWidth;
				item.LineSpacing = text.LineSpacing;
				item.Kerning = text.Kerning;
				const float depth = depthOf(item.Transform);
				sorted.push_back({ rankOf(text.SortingLayer), text.OrderInLayer, depth, std::move(item) });
			}
		}

		std::stable_sort(sorted.begin(), sorted.end(), [](const SortedItem& a, const SortedItem& b)
		{
			return std::tie(a.Rank, a.Order, a.Depth) < std::tie(b.Rank, b.Order, b.Depth);
		});
		packet.Draw2D.reserve(packet.Draw2D.size() + sorted.size());
		for (SortedItem& entry : sorted)
			packet.Draw2D.push_back(std::move(entry.Item));
	}

	void Scene::CaptureParticles(FrameRenderPacket& packet)
	{
		packet.ParticleColliders = m_ParticleColliders;
		auto view = m_Registry.view<TransformComponent, ParticleSystemComponent>();
		if (view.empty())
			return;

		const glm::vec3 viewPosition = glm::vec3(glm::inverse(packet.Camera.ViewMatrix)[3]);
		struct SortedBatch
		{
			float Distance;
			SceneRendererParticleBatch Batch;
		};
		std::vector<SortedBatch> batches;
		for (auto entity : view)
		{
			const auto& particles = view.get<ParticleSystemComponent>(entity);
			if (!particles.Enabled || IsInactive(entity) || particles.Settings.Mode == Particles::RenderMode::Sprite2D)
				continue;
			const Entity owner{ entity, this };
			const auto found = m_ParticleStates.find(owner.GetUUID());
			if (found == m_ParticleStates.end())
				continue;
			// An empty GPU mesh system stays submitted: dropping its mesh would rebuild the path tracer's BLASes at each burst.
			if (found->second.Count() == 0 && !(found->second.GPU && particles.Settings.Mode == Particles::RenderMode::Mesh))
				continue;

			SceneRendererParticleBatch batch;
			batch.Texture = AssetManager::GetAsset<Texture2D>(particles.Texture);
			batch.BlendMode = particles.Settings.BlendMode;
			batch.SoftDistance = particles.Settings.SoftDistance;
			const glm::mat4 world = GetWorldSpaceTransformMatrix(owner);
			if (!IsParticleSystemNear(particles, glm::vec3(world[3])))
				continue;
			if (found->second.GPU)
			{
				batch.GPU = found->second.GPU;
				batch.Header = Particles::MakeGPUHeader(*found->second.GPU, particles.Settings, world, found->second.Program.get());
				SetParticleColliderRange(batch.Header, particles.Settings, m_ParticleColliders, m_ParticleColliders3D);
				// Mesh particles need the GPU ring; without it (or a mesh) they draw as billboards.
				if (particles.Settings.Mode == Particles::RenderMode::Mesh && particles.Mesh)
				{
					if (const Ref<StaticMesh> mesh = StaticMesh::GetOrCreateRuntime(particles.Mesh))
					{
						batch.MeshSource = AssetManager::GetAsset<MeshSource>(mesh->GetMeshSource());
						batch.Submeshes = mesh->GetSubmeshes();
						batch.Roughness = particles.Settings.MeshRoughness;
						batch.Metalness = particles.Settings.MeshMetalness;
					}
				}
			}
			Particles::Fill(found->second, particles.Settings, world, viewPosition, batch.Instances);
			batches.push_back({ glm::length(glm::vec3(world[3]) - viewPosition), std::move(batch) });
		}

		// Systems far to near, so a nearer system's alpha blends over a farther one.
		std::stable_sort(batches.begin(), batches.end(), [](const SortedBatch& a, const SortedBatch& b) { return a.Distance > b.Distance; });
		for (SortedBatch& sorted : batches)
			packet.ParticleBatches.push_back(std::move(sorted.Batch));
	}

	int64_t Scene::GetDrawOrder(Entity entity)
	{
		const Ref<Project> project = Project::GetActive();
		const auto key = [&project](uint32_t layer, int32_t order)
		{
			return (static_cast<int64_t>(project ? project->GetSortingLayerRank(layer) : 0u) << 32) + order;
		};
		if (entity.HasComponent<SpriteRendererComponent>())
		{
			const auto& sprite = entity.GetComponent<SpriteRendererComponent>();
			return key(sprite.SortingLayer, sprite.OrderInLayer);
		}
		if (entity.HasComponent<CircleRendererComponent>())
		{
			const auto& circle = entity.GetComponent<CircleRendererComponent>();
			return key(circle.SortingLayer, circle.OrderInLayer);
		}
		if (entity.HasComponent<TextComponent>())
		{
			const auto& text = entity.GetComponent<TextComponent>();
			return key(text.SortingLayer, text.OrderInLayer);
		}
		if (entity.HasComponent<TilemapComponent>())
		{
			const auto& tilemap = entity.GetComponent<TilemapComponent>();
			return key(tilemap.SortingLayer, tilemap.OrderInLayer);
		}
		if (entity.HasComponent<ParticleSystemComponent>())
		{
			const auto& particles = entity.GetComponent<ParticleSystemComponent>();
			return key(particles.SortingLayer, particles.OrderInLayer);
		}
		return 0;
	}

	glm::mat4 Scene::GetSpriteQuadTransform(const glm::mat4& world, const SpriteRendererComponent& sprite)
	{
		// Mirrored about the entity's origin, which is the frame's pivot.
		glm::mat4 quad = glm::scale(world, glm::vec3(sprite.FlipX ? -1.0f : 1.0f, sprite.FlipY ? -1.0f : 1.0f, 1.0f));
		if (const Ref<SpriteSheet> sheet = sprite.Sheet ? AssetManager::GetAsset<SpriteSheet>(sprite.Sheet) : nullptr; sheet && !sheet->Frames.empty())
		{
			const uint32_t frame = static_cast<uint32_t>(std::clamp<int32_t>(sprite.SpriteIndex, 0, static_cast<int32_t>(sheet->Frames.size()) - 1));
			const glm::vec2 size = sheet->GetFrameWorldSize(frame);
			const glm::vec2 pivot = sheet->Frames[frame].Pivot;
			quad = glm::scale(glm::translate(quad, glm::vec3((0.5f - pivot.x) * size.x, (0.5f - pivot.y) * size.y, 0.0f)), glm::vec3(size, 1.0f));
		}
		return quad;
	}

	void Scene::SubmitRenderPacket(Ref<SceneRenderer> renderer, const FrameRenderPacket& packet) const
	{
		LUX_PROFILE_FUNCTION("Scene::SubmitRenderPacket");
		if (!renderer || !renderer->IsReady() || !packet.Valid)
			return;

		renderer->SetLightEnvironment(packet.Lights);
		renderer->SetEnvironment(packet.SkyEnvironment, packet.EnvironmentIntensity, packet.EnvironmentLod, packet.EnvironmentRotation);
		renderer->SetPostProcessSettings(packet.PostProcess);

		renderer->BeginScene(packet.Camera);
		// The sync ran while the packet was built, before BeginScene reset the frame's profiles.
		renderer->RecordStageCPUProfile("RenderSceneSync", packet.MeshSyncMs);

		{
			LUX_PROFILE_SCOPE("Scene::SubmitMeshes");
			renderer->SubmitRenderScene(packet.Meshes);
			for (const FrameRenderPacket::ColliderDebugItem& collider : packet.ColliderDebug)
				renderer->SubmitPhysicsStaticDebugMesh(collider.Mesh, collider.Source, collider.Transform, collider.SimpleCollider, collider.DebugCategory);
		}

		renderer->SetClouds(packet.Clouds);
		renderer->SetCloudLayer(packet.CloudLayer);
		renderer->SetParticleColliders(packet.ParticleColliders);
		for (const SceneRendererParticleBatch& batch : packet.ParticleBatches)
			renderer->SubmitParticles(batch);

		// The 2D overlay runs as a deferred render-graph pass (possibly off the submitting thread), so the
		// callback owns its own copy of the captured draw items - it never touches the live registry.
		std::vector<FrameRenderPacket::Draw2DItem> draw2D = packet.Draw2D;
		for (FrameRenderPacket::Draw2DItem& item : draw2D)
		{
			if (item.GPUParticles)
				item.ParticleDraw = renderer->SubmitParticles(*item.GPUParticles, /*overlay=*/true);
		}
		auto audioZoneLines = packet.AudioZoneLines;
		audioZoneLines.insert(audioZoneLines.end(), packet.ScriptLines.begin(), packet.ScriptLines.end());
		std::vector<FrameRenderPacket::Draw2DItem> uiItems = packet.UI;
		const glm::vec2 uiScreenSize = packet.UIScreenSize;
		const glm::mat4 overlayView = packet.Overlay2DView;
		const glm::mat4 overlayViewProjection = packet.Overlay2DViewProjection;
		renderer->SetWorldOverlayRenderCallback([renderer, draw2D = std::move(draw2D), audioZoneLines = std::move(audioZoneLines), uiItems = std::move(uiItems), uiScreenSize, overlayView, overlayViewProjection]() mutable
		{
			Ref<Renderer2D> renderer2D = renderer->GetRenderer2D();
			if (!renderer2D)
				return;

			renderer2D->ResetStats();
			renderer2D->SetGlassMask(renderer->GetGlassMask());
			renderer2D->BeginScene(overlayViewProjection, overlayView, true);
			renderer2D->SetTargetFramebuffer(renderer->GetDepthCompositeFramebuffer());

			for (const FrameRenderPacket::Draw2DItem& item : draw2D)
			{
				switch (item.Type)
				{
					case FrameRenderPacket::Draw2DItem::Kind::TexturedQuad:
						// A negative tiling factor tells Renderer2D.glsl to sample with the point sampler.
						renderer2D->DrawQuad(item.Transform, item.Texture, item.PointFilter ? -item.TilingFactor : item.TilingFactor, item.Color, item.UV0, item.UV1);
						break;
					case FrameRenderPacket::Draw2DItem::Kind::Quad:
						renderer2D->DrawQuad(item.Transform, item.Color);
						break;
						case FrameRenderPacket::Draw2DItem::Kind::Circle:
						renderer2D->FillCircle(item.Transform, item.Color, item.Thickness, item.Fade);
						break;
					case FrameRenderPacket::Draw2DItem::Kind::Particles:
							if (item.ParticleDraw >= 0)
							{
								renderer2D->DrawCustom([renderer, draw = item.ParticleDraw, overlayViewProjection, overlayView](const Ref<RenderCommandBuffer>& commandBuffer) mutable
									{ renderer->DrawOverlayParticles(commandBuffer, draw, overlayViewProjection, overlayView); });
							}
							for (const Particles::Instance& particle : item.ParticleInstances)
							{
								const glm::vec4 color = particle.GetColor();
								const glm::mat4 quad = glm::translate(glm::mat4(1.0f), particle.Position)
									* glm::rotate(glm::mat4(1.0f), particle.Rotation, glm::vec3(0.0f, 0.0f, 1.0f))
									* glm::scale(glm::mat4(1.0f), glm::vec3(particle.Size, 1.0f));
								if (item.Texture)
									renderer2D->DrawQuad(quad, item.Texture, 1.0f, color, glm::vec2(particle.UVRect.x, particle.UVRect.y), glm::vec2(particle.UVRect.z, particle.UVRect.w));
								else
									renderer2D->DrawQuad(quad, color);
							}
							break;
						case FrameRenderPacket::Draw2DItem::Kind::Tiles:
						for (const FrameRenderPacket::Draw2DItem::Tile& tile : item.Tiles)
						{
							const glm::mat4 quad = item.Transform * glm::translate(glm::mat4(1.0f), glm::vec3(tile.Cell + glm::vec2(0.5f), 0.0f));
							if (item.Texture)
								renderer2D->DrawQuad(quad, item.Texture, item.PointFilter ? -1.0f : 1.0f, item.Color, tile.UV0, tile.UV1);
							else
								renderer2D->DrawQuad(quad, item.Color);
						}
						break;
					case FrameRenderPacket::Draw2DItem::Kind::Text:
						if (item.FontAsset)
							renderer2D->DrawString(item.Text, item.FontAsset, item.Transform, item.MaxWidth, item.Color, item.LineSpacing, item.Kerning);
						break;
				}
			}

			for (const auto& line : audioZoneLines)
				renderer2D->DrawLine(line.Start, line.End, line.Color, line.OnTop);
			renderer2D->EndScene();

			// Game UI: its own pixel-space projection, drawn over everything above, no depth test, on the screen-space
			// Renderer2D (one Renderer2D shares its vertex buffers between a frame's passes, so the world items above
			// would be overwritten). Renderer2D draws a pass's quads before its text: a quad never covers the text of an
			// element drawn before it.
			if (!uiItems.empty())
			{
				Ref<Renderer2D> uiRenderer = renderer->GetScreenSpaceRenderer2D();
				uiRenderer->SetGlassMask(nullptr);
				uiRenderer->BeginScene(glm::ortho(0.0f, uiScreenSize.x, 0.0f, uiScreenSize.y), glm::mat4(1.0f), false);
				uiRenderer->SetTargetFramebuffer(renderer->GetDepthCompositeFramebuffer());
				for (const FrameRenderPacket::Draw2DItem& item : uiItems)
				{
					switch (item.Type)
					{
						case FrameRenderPacket::Draw2DItem::Kind::TexturedQuad:
							uiRenderer->DrawQuad(item.Transform, item.Texture, item.PointFilter ? -1.0f : 1.0f, item.Color, item.UV0, item.UV1);
							break;
						case FrameRenderPacket::Draw2DItem::Kind::Quad:
							uiRenderer->DrawQuad(item.Transform, item.Color);
							break;
						case FrameRenderPacket::Draw2DItem::Kind::Text:
							uiRenderer->DrawString(item.Text, item.FontAsset, item.Transform, item.MaxWidth, item.Color, item.LineSpacing, item.Kerning);
							break;
						default:
							break;
					}
				}
				uiRenderer->EndScene();
			}
		});

		// End the frame and execute the render passes
		renderer->EndScene();
	}

	void Scene::Render3DRuntime(Ref<SceneRenderer> renderer)
	{
		if (!renderer || !renderer->IsReady())
			return;

		FrameRenderPacket packet;
		if (!BuildRenderPacketRuntime(packet, renderer))
			return;
		SubmitRenderPacket(renderer, packet);
	}

	bool Scene::BuildRenderPacketRuntime(FrameRenderPacket& packet, Ref<SceneRenderer> renderer)
	{
		// Find the primary camera entity
		Entity cameraEntity = GetPrimaryCameraEntity();

		// A scene with no primary camera but a canvas (a main menu) shows its user interface over an empty frame,
		// seen by a default camera at the origin.
		CameraComponent fallbackCamera;
		if (!cameraEntity)
		{
			if (m_Registry.view<UICanvasComponent>().empty() || m_ViewportWidth == 0 || m_ViewportHeight == 0)
				return false;
			fallbackCamera.Camera.SetViewportSize(m_ViewportWidth, m_ViewportHeight);
		}

		const CameraComponent& cameraComp = cameraEntity ? cameraEntity.GetComponent<CameraComponent>() : fallbackCamera;

		// Set up the SceneRendererCamera from the runtime camera
		SceneRendererCamera& sceneCamera = packet.Camera;
		sceneCamera.Camera.SetProjectionMatrix(cameraComp.Camera.GetProjectionMatrix(), cameraComp.Camera.GetUnReversedProjectionMatrix());
		glm::mat4 cameraTransform = cameraEntity ? GetWorldSpaceTransformMatrix(cameraEntity) : glm::mat4(1.0f);
		// A pixel-perfect camera sits on the pixel grid, so a camera that moves does not shimmer the sprites.
		if (const float snapUnit = cameraComp.Camera.GetPixelSnapUnit(); snapUnit > 0.0f)
		{
			cameraTransform[3].x = std::round(cameraTransform[3].x / snapUnit) * snapUnit;
			cameraTransform[3].y = std::round(cameraTransform[3].y / snapUnit) * snapUnit;
		}
		sceneCamera.ViewMatrix = glm::inverse(cameraTransform);
		// The sun's shadow cascades and the light clusters are built from these, so they must be the projection's.
		const bool orthographic = cameraComp.Camera.GetProjectionType() == SceneCamera::ProjectionType::Orthographic;
		sceneCamera.Near = orthographic ? cameraComp.Camera.GetOrthographicNearClip() : cameraComp.Camera.GetPerspectiveNearClip();
		sceneCamera.Far = orthographic ? cameraComp.Camera.GetOrthographicFarClip() : cameraComp.Camera.GetPerspectiveFarClip();
		sceneCamera.FOV = cameraComp.Camera.GetDegPerspectiveVerticalFOV();

		packet.Overlay2DView = sceneCamera.ViewMatrix;
		packet.Overlay2DViewProjection = cameraComp.Camera.GetProjectionMatrix() * sceneCamera.ViewMatrix;

		RefreshInactiveEntities();
		m_ViewPosition = glm::vec3(glm::inverse(packet.Camera.ViewMatrix)[3]);
		m_HasViewPosition = true;
		packet.Lights = CollectLightEnvironment();
		packet.SkyEnvironment = CollectEnvironment(packet.Lights, packet.EnvironmentIntensity, packet.EnvironmentLod, packet.EnvironmentRotation);
		packet.PostProcess = m_PostProcessSettings;

		// Submit all static meshes (no selection highlight in runtime)
		Timer meshSyncTimer;
		packet.Meshes = SyncRenderSceneMirror(m_RuntimeRenderScene, nullptr);
		packet.MeshSyncMs = meshSyncTimer.ElapsedMillis();
		CaptureDraw2D(packet);
		CaptureClouds(packet);
		CaptureParticles(packet);
		{
			const glm::vec2 screen{ (float)m_ViewportWidth, (float)m_ViewportHeight };
			UI::CaptureDrawItems(UI::ResolveLayout(*this, screen), screen, packet);
			UI::CaptureAccessibility(screen, packet);
		}
		CaptureColliderDebug(packet, renderer, nullptr);
		CaptureScriptDebugLines(packet);

		packet.Valid = true;
		return true;
	}

	void Scene::CaptureColliderDebug(FrameRenderPacket& packet, Ref<SceneRenderer> renderer,
		const std::function<bool(Entity)>& isSelected)
	{
		const SceneRendererOptions& rendererOptions = renderer->GetOptions();
		// The category view takes over the collider list: acoustic geometry only, tinted by tag.
		if (rendererOptions.ShowDebugCategories)
		{
			CaptureAcousticMaterialDebug(packet);
			return;
		}
		if (!rendererOptions.ShowPhysicsColliders)
			return;

		auto shouldSubmitCollider = [&](Entity entity)
		{
			if (rendererOptions.PhysicsColliderMode == SceneRendererOptions::PhysicsColliderView::All)
				return true;

			return isSelected ? isSelected(entity) : false;
		};

		auto pushDebugMesh = [&](AssetHandle handle, const glm::mat4& transform, bool isSimpleCollider)
		{
			Ref<StaticMesh> staticMesh;
			Ref<MeshSource> meshSource;
			if (!ResolveStaticMeshDebugAssets(handle, staticMesh, meshSource))
				return;

			FrameRenderPacket::ColliderDebugItem item;
			item.Mesh = staticMesh;
			item.Source = meshSource;
			item.Transform = transform;
			item.SimpleCollider = isSimpleCollider;
			packet.ColliderDebug.push_back(std::move(item));
		};

		{
			auto colliderView = m_Registry.view<const TransformComponent, const BoxColliderComponent>();
			for (auto e : colliderView)
			{
				Entity entity = { e, const_cast<Scene*>(this) };
				if (!shouldSubmitCollider(entity))
					continue;

				const auto& collider = colliderView.get<const BoxColliderComponent>(e);
				const TransformComponent worldTransform = GetWorldSpaceTransform(entity);
				const glm::vec3 physicsScale = glm::max(glm::abs(worldTransform.Scale), glm::vec3(0.001f));
				const glm::vec3 size = glm::max(collider.HalfSize * 2.0f * physicsScale, glm::vec3(0.001f));
				const glm::mat4 transform = GetPhysicsColliderBodyTransform(worldTransform)
					* glm::translate(glm::mat4(1.0f), collider.Offset * physicsScale)
					* glm::scale(glm::mat4(1.0f), size);

				pushDebugMesh(GetColliderDebugPrimitiveMesh(ColliderDebugPrimitive::Box), transform, true);
			}
		}

		{
			auto colliderView = m_Registry.view<const TransformComponent, const SphereColliderComponent>();
			for (auto e : colliderView)
			{
				Entity entity = { e, const_cast<Scene*>(this) };
				if (!shouldSubmitCollider(entity))
					continue;

				const auto& collider = colliderView.get<const SphereColliderComponent>(e);
				const TransformComponent worldTransform = GetWorldSpaceTransform(entity);
				const glm::vec3 physicsScale = glm::max(glm::abs(worldTransform.Scale), glm::vec3(0.001f));
				const float radius = std::max(0.001f, collider.Radius * std::max({ physicsScale.x, physicsScale.y, physicsScale.z }));
				const glm::mat4 transform = GetPhysicsColliderBodyTransform(worldTransform)
					* glm::translate(glm::mat4(1.0f), collider.Offset * physicsScale)
					* glm::scale(glm::mat4(1.0f), glm::vec3(radius));

				pushDebugMesh(GetColliderDebugPrimitiveMesh(ColliderDebugPrimitive::Sphere), transform, true);
			}
		}

		{
			auto colliderView = m_Registry.view<const TransformComponent, const CapsuleColliderComponent>();
			for (auto e : colliderView)
			{
				Entity entity = { e, const_cast<Scene*>(this) };
				if (!shouldSubmitCollider(entity))
					continue;

				const auto& collider = colliderView.get<const CapsuleColliderComponent>(e);
				const TransformComponent worldTransform = GetWorldSpaceTransform(entity);
				const glm::vec3 physicsScale = glm::max(glm::abs(worldTransform.Scale), glm::vec3(0.001f));
				const float radius = std::max(0.001f, collider.Radius * std::max(physicsScale.x, physicsScale.z));
				const float halfHeight = std::max(0.001f, collider.HalfHeight * physicsScale.y);
				const glm::mat4 transform = GetPhysicsColliderBodyTransform(worldTransform)
					* glm::translate(glm::mat4(1.0f), collider.Offset * physicsScale);

				pushDebugMesh(GetCapsuleColliderDebugMesh(radius, halfHeight * 2.0f), transform, true);
			}
		}

		{
			auto controllerView = m_Registry.view<const TransformComponent, const CharacterControllerComponent>();
			for (auto e : controllerView)
			{
				Entity entity = { e, const_cast<Scene*>(this) };
				if (!shouldSubmitCollider(entity) || entity.HasComponent<CapsuleColliderComponent>())
					continue;

				const TransformComponent worldTransform = GetWorldSpaceTransform(entity);
				const glm::vec3 physicsScale = glm::max(glm::abs(worldTransform.Scale), glm::vec3(0.001f));
				const float radius = 0.5f * std::max(physicsScale.x, physicsScale.z);
				const float halfHeight = 0.5f * physicsScale.y;
				const glm::mat4 transform = GetPhysicsColliderBodyTransform(worldTransform);

				pushDebugMesh(GetCapsuleColliderDebugMesh(radius, halfHeight * 2.0f), transform, true);
			}
		}

		{
			auto colliderView = m_Registry.view<const TransformComponent, const MeshColliderComponent>();
			for (auto e : colliderView)
			{
				Entity entity = { e, const_cast<Scene*>(this) };
				if (!shouldSubmitCollider(entity))
					continue;

				FrameRenderPacket::ColliderDebugItem item;
				if (!ResolveMeshColliderDebug(entity, colliderView.get<const MeshColliderComponent>(e), item.Mesh, item.Source, item.Transform))
					continue;
				item.SimpleCollider = false;
				packet.ColliderDebug.push_back(std::move(item));
			}
		}
	}

	bool Scene::ResolveMeshColliderDebug(Entity entity, const MeshColliderComponent& collider, Ref<StaticMesh>& staticMesh, Ref<MeshSource>& meshSource, glm::mat4& transform) const
	{
		const AssetHandle colliderHandle = ResolveMeshColliderHandle(entity, collider);
		if (!colliderHandle || !ResolveStaticMeshDebugAssets(colliderHandle, staticMesh, meshSource))
			return false;

		if (collider.SubmeshIndex < meshSource->GetSubmeshes().size())
			staticMesh = Ref<StaticMesh>::Create(staticMesh->GetMeshSource(), std::vector<uint32_t>{ collider.SubmeshIndex }, false);

		const TransformComponent worldTransform = GetWorldSpaceTransform(entity);
		const glm::vec3 physicsScale = glm::max(glm::abs(worldTransform.Scale), glm::vec3(0.001f));
		transform = GetPhysicsColliderBodyTransform(worldTransform) * glm::scale(glm::mat4(1.0f), physicsScale);
		return true;
	}

	// Every surface the acoustics see, tinted by its effective tag: mesh colliders that are not
	// Disabled, plus enabled portal shutters at their current Open (the box Soundwave clips against).
	void Scene::CaptureAcousticMaterialDebug(FrameRenderPacket& packet) const
	{
		Scene* scene = const_cast<Scene*>(this);
		for (auto e : m_Registry.view<const TransformComponent, const MeshColliderComponent>())
		{
			Entity entity = { e, scene };
			const auto& collider = entity.GetComponent<MeshColliderComponent>();
			if (collider.AcousticMotion == AcousticGeometryMode::Disabled)
				continue;

			FrameRenderPacket::ColliderDebugItem item;
			if (!ResolveMeshColliderDebug(entity, collider, item.Mesh, item.Source, item.Transform))
				continue;
			item.SimpleCollider = false;
			item.DebugCategory = static_cast<int32_t>(ResolveAcousticMaterial(entity));
			packet.ColliderDebug.push_back(std::move(item));
		}

		for (auto e : m_Registry.view<const TransformComponent, const AudioPortalComponent>())
		{
			Entity entity = { e, scene };
			const auto& portal = entity.GetComponent<AudioPortalComponent>();
			if (!portal.Enabled)
				continue;

			AudioGeometryInput input;
			input.Portal = true;
			input.Mode = AcousticGeometryMode::Dynamic;
			input.Transform = GetWorldSpaceTransformMatrix(entity);
			input.HalfExtents = portal.HalfExtents;
			input.Open = portal.Open;
			if (!AudioGeometrySystem::Validate(input) || input.Open >= 1.0f)
				continue;

			FrameRenderPacket::ColliderDebugItem item;
			if (!ResolveStaticMeshDebugAssets(GetColliderDebugPrimitiveMesh(ColliderDebugPrimitive::Box), item.Mesh, item.Source))
				continue;
			// The shutter is the unit box [-1, 1] under PortalTransform; the debug box is [-0.5, 0.5].
			item.Transform = AudioGeometrySystem::PortalTransform(input) * glm::scale(glm::mat4(1.0f), glm::vec3(2.0f));
			item.SimpleCollider = true;
			item.DebugCategory = static_cast<int32_t>(IsValidAcousticMaterial(portal.Material) ? portal.Material : AcousticMaterial::Default);
			packet.ColliderDebug.push_back(std::move(item));
		}
	}

	void Scene::OnRenderEditor(Ref<SceneRenderer> renderer, const EditorCamera& camera, const std::function<bool(Entity)>& isSelected)
	{
		FinishGeneratedWorlds(false);
		m_PlantViewPosition = camera.GetPosition();
		m_EditorViewPosition = camera.GetPosition(); // Simulate: rain follows the editor camera
		AdvanceAnimators(m_Registry, 0.0f, false, true, true);
		Render3D(camera, renderer, isSelected);
	}

	void Scene::OnRenderSimulation(Ref<SceneRenderer> renderer, const EditorCamera& camera, const std::function<bool(Entity)>& isSelected)
	{
		m_PlantViewPosition = camera.GetPosition();
		AdvanceAnimators(m_Registry, 0.0f, true, true, true);
		Render3D(camera, renderer, isSelected);
	}

	void Scene::OnRenderRuntime(Ref<SceneRenderer> renderer)
	{
		FinishGeneratedWorlds(false);
		// In edit mode the Game View keeps the Scene View's plants: growing them again for each view every frame is slow.
		if (m_IsRunning)
			m_PlantViewPosition.reset();
		AdvanceAnimators(m_Registry, 0.0f, true, true, true);
		Render3DRuntime(renderer);
	}

	bool Scene::CanUpdateOnSimulationThread() const
	{
		const Ref<Project> project = Project::GetActive();
		return project && project->GetConfig().EnableSimulationThread && !m_IsPaused && m_Clock.FrameCount > 0
			&& Application::Get().GetSpecification().CoreThreadingPolicy == ThreadingPolicy::MultiThreaded;
	}

	std::function<void()> Scene::PrepareRenderEditor(Ref<SceneRenderer> renderer, const EditorCamera& camera, const std::function<bool(Entity)>& isSelected)
	{
		m_PlantViewPosition = camera.GetPosition();
		AdvanceAnimators(m_Registry, 0.0f, false, true, true);
		if (!renderer || !renderer->IsReady())
			return {};

		auto packet = std::make_shared<FrameRenderPacket>();
		BuildRenderPacketEditor(*packet, camera, renderer, isSelected);
		return [this, renderer, packet]() { SubmitRenderPacket(renderer, *packet); };
	}

	std::function<void()> Scene::PrepareRenderRuntime(Ref<SceneRenderer> renderer)
	{
		// In edit mode the Game View keeps the Scene View's plants: growing them again for each view every frame is slow.
		if (m_IsRunning)
			m_PlantViewPosition.reset();
		AdvanceAnimators(m_Registry, 0.0f, true, true, true);
		if (!renderer || !renderer->IsReady())
			return {};

		auto packet = std::make_shared<FrameRenderPacket>();
		if (!BuildRenderPacketRuntime(*packet, renderer))
			return {};
		return [this, renderer, packet]() { SubmitRenderPacket(renderer, *packet); };
	}

	std::unordered_set<AssetHandle> Scene::GetAssetList()
	{
		std::unordered_set<AssetHandle> assets;
		auto addIfValid = [&assets](AssetHandle handle)
		{
			if (handle && !AssetManager::GetMemoryAsset(handle))
				assets.insert(handle);
		};

		auto addMaterialDependencies = [&addIfValid](AssetHandle materialHandle)
		{
			addIfValid(materialHandle);

			if (!materialHandle || AssetManager::GetAssetType(materialHandle) != AssetType::Material)
				return;

			Ref<MaterialAsset> materialAsset = AssetManager::GetAsset<MaterialAsset>(materialHandle);
			if (!materialAsset)
				return;

			addIfValid(materialAsset->GetAlbedoMapHandle());
			addIfValid(materialAsset->GetNormalMapHandle());
			addIfValid(materialAsset->GetMetalnessMapHandle());
			addIfValid(materialAsset->GetRoughnessMapHandle());
		};

		auto addMaterialTableDependencies = [&addMaterialDependencies](const Ref<MaterialTable>& materialTable)
		{
			if (!materialTable)
				return;

			for (const auto& [index, material] : materialTable->GetMaterials())
			{
				(void)index;
				addMaterialDependencies(material);
			}
		};

		// A sprite sheet ships with its texture.
		auto addSheetDependencies = [&addIfValid](AssetHandle sheetHandle)
		{
			addIfValid(sheetHandle);

			if (!sheetHandle || AssetManager::GetAssetType(sheetHandle) != AssetType::SpriteSheet)
				return;

			if (Ref<SpriteSheet> sheet = AssetManager::GetAsset<SpriteSheet>(sheetHandle))
				addIfValid(sheet->Texture);
		};

		auto addMeshSourceDependencies = [&addIfValid, &addMaterialDependencies](AssetHandle meshSourceHandle)
		{
			addIfValid(meshSourceHandle);

			if (!meshSourceHandle || AssetManager::GetAssetType(meshSourceHandle) != AssetType::MeshSource)
				return;

			Ref<MeshSource> meshSource = AssetManager::GetAsset<MeshSource>(meshSourceHandle);
			if (!meshSource)
				return;

			for (AssetHandle material : meshSource->GetMaterials())
				addMaterialDependencies(material);
		};

		auto addMeshDependencies = [&addIfValid, &addMaterialTableDependencies, &addMeshSourceDependencies](AssetHandle meshHandle)
		{
			addIfValid(meshHandle);

			if (!meshHandle)
				return;

			const AssetType assetType = AssetManager::GetAssetType(meshHandle);
			if (assetType == AssetType::MeshSource)
			{
				addMeshSourceDependencies(meshHandle);
			}
			else if (assetType == AssetType::Mesh)
			{
				Ref<Mesh> mesh = AssetManager::GetAsset<Mesh>(meshHandle);
				if (!mesh)
					return;

				addMeshSourceDependencies(mesh->GetMeshSource());
				addMaterialTableDependencies(mesh->GetMaterials());
			}
			else if (assetType == AssetType::StaticMesh)
			{
				Ref<StaticMesh> staticMesh = AssetManager::GetAsset<StaticMesh>(meshHandle);
				if (!staticMesh)
					return;

				addMeshSourceDependencies(staticMesh->GetMeshSource());
				addMaterialTableDependencies(staticMesh->GetMaterials());
			}
		};

		auto prefabView = m_Registry.view<PrefabComponent>();
		for (auto entity : prefabView)
			addIfValid(prefabView.get<PrefabComponent>(entity).PrefabID);

		// A terrain ships with its layer textures.
		for (auto entity : m_Registry.view<TerrainComponent>())
		{
			const AssetHandle handle = m_Registry.get<TerrainComponent>(entity).Terrain;
			addIfValid(handle);
			addIfValid(m_Registry.get<TerrainComponent>(entity).Recipe);
			for (const AssetHandle grass : m_Registry.get<TerrainComponent>(entity).GrassTypes)
			{
				addIfValid(grass);
				if (grass && AssetManager::GetAssetType(grass) == AssetType::GrassType)
					if (Ref<GrassType> type = AssetManager::GetAsset<GrassType>(grass))
					{
						addMeshDependencies(type->Mesh);
						addIfValid(type->BladeDetail);
					}
			}
			if (!handle || AssetManager::GetAssetType(handle) != AssetType::Terrain)
				continue;
			if (Ref<Terrain> terrain = AssetManager::GetAsset<Terrain>(handle))
			{
				for (const TerrainLayer& layer : terrain->GetLayers())
				{
					addIfValid(layer.Albedo);
					addIfValid(layer.Normal);
					addIfValid(layer.SurfaceMap);
				}
			}
		}

		for (auto entity : m_Registry.view<TilemapComponent>())
			addSheetDependencies(m_Registry.get<TilemapComponent>(entity).TileSet);

		auto spriteView = m_Registry.view<SpriteRendererComponent>();
		for (auto entity : spriteView)
		{
			const SpriteRendererComponent& sprite = spriteView.get<SpriteRendererComponent>(entity);
			addIfValid(sprite.Texture);
			addSheetDependencies(sprite.Sheet);
		}

		auto textView = m_Registry.view<TextComponent>();
		for (auto entity : textView)
			addIfValid(textView.get<TextComponent>(entity).FontHandle);

		for (auto entity : m_Registry.view<UIImageComponent>())
			addIfValid(m_Registry.get<UIImageComponent>(entity).Texture);
		for (auto entity : m_Registry.view<UITextComponent>())
			addIfValid(m_Registry.get<UITextComponent>(entity).FontHandle);

		auto meshView = m_Registry.view<MeshComponent>();
		for (auto entity : meshView)
			addMeshDependencies(meshView.get<MeshComponent>(entity).Mesh);

		for (auto entity : m_Registry.view<ParticleSystemComponent>())
		{
			const auto& particles = m_Registry.get<ParticleSystemComponent>(entity);
			addIfValid(particles.Texture);
			addMeshDependencies(particles.Mesh);
			addIfValid(particles.Graph);
		}

		auto submeshView = m_Registry.view<SubmeshComponent>();
		for (auto entity : submeshView)
		{
			const auto& submesh = submeshView.get<SubmeshComponent>(entity);
			addMeshDependencies(submesh.Mesh);
			addMaterialTableDependencies(submesh.MaterialTable);
		}

		auto staticMeshView = m_Registry.view<StaticMeshComponent>();
		for (auto entity : staticMeshView)
		{
			const auto& staticMesh = staticMeshView.get<StaticMeshComponent>(entity);
			addMeshDependencies(staticMesh.StaticMesh);
			addMaterialTableDependencies(staticMesh.MaterialTable);
		}

		auto skeletonView = m_Registry.view<SkeletonComponent>();
		for (auto entity : skeletonView)
		{
			const auto& skeleton = skeletonView.get<SkeletonComponent>(entity);
			addIfValid(skeleton.SkeletonAsset);
			// A packed clip never ships without the skeleton it was authored against; a graph ships every clip it plays.
			const auto addClip = [&](AssetHandle handle)
			{
				addIfValid(handle);
				if (handle)
				{
					if (Ref<Animation> clip = AssetManager::GetAsset<Animation>(handle))
					{
						addIfValid(clip->GetSkeletonHandle());
						for (const AnimationEvent& event : clip->GetEvents())
							addIfValid(event.Sound); // an event's sound ships with the clip that plays it
					}
				}
			};
			addClip(skeleton.Clip);
			addIfValid(skeleton.Graph);
			if (skeleton.Graph)
			{
				if (Ref<AnimationGraph> graph = AssetManager::GetAsset<AnimationGraph>(skeleton.Graph))
				{
					for (const AssetHandle clip : GetGraphClips(*graph))
						addClip(clip);
				}
			}
		}

		auto meshColliderView = m_Registry.view<MeshColliderComponent>();
		for (auto entity : meshColliderView)
			addMeshDependencies(meshColliderView.get<MeshColliderComponent>(entity).ColliderAsset);

		auto skyLightView = m_Registry.view<SkyLightComponent>();
		for (auto entity : skyLightView)
			addIfValid(skyLightView.get<SkyLightComponent>(entity).SceneEnvironment);

		auto probeView = m_Registry.view<ReflectionProbeComponent>();
		for (auto entity : probeView)
			addIfValid(probeView.get<ReflectionProbeComponent>(entity).BakedEnvironment);

		auto decalView = m_Registry.view<DecalComponent>();
		for (auto entity : decalView)
			addMaterialDependencies(decalView.get<DecalComponent>(entity).Material);

		// Assets script fields hold (a Prefab to spawn, a Material to swap), arrays included. A Scene field
		// names a level to load, which ships as a scene of its own.
		auto addScriptField = [&](DataType type, const Buffer& value)
		{
			if (!FieldUtils::IsAssetType(type) || type == DataType::Scene || !value.Data)
				return;
			for (uint64_t offset = 0; offset + sizeof(uint64_t) <= value.Size; offset += sizeof(uint64_t))
			{
				uint64_t handle = 0;
				std::memcpy(&handle, static_cast<const uint8_t*>(value.Data) + offset, sizeof(handle));
				if (type == DataType::Material)
					addMaterialDependencies(handle);
				else if (type == DataType::Mesh || type == DataType::StaticMesh)
					addMeshDependencies(handle);
				else
					addIfValid(handle);
			}
		};
		for (const auto& [entityID, storage] : m_ScriptStorage.EntityStorage)
		{
			for (const auto& [fieldID, field] : storage.Fields)
				addScriptField(field.GetType(), field.ValueBuffer());
		}
		for (const auto& [entityID, storage] : m_ScriptStorage.UnresolvedStorage)
		{
			for (const StoredField& field : storage.Fields)
				addScriptField(field.GetType(), field.ValueBuffer());
		}

		return assets;
	}

	// ============================================================================

	template<typename T>
	void Scene::OnComponentAdded(Entity entity, T& component)
	{
		static_assert(sizeof(T) == 0);
	}

	template<>
	void Scene::OnComponentAdded<IDComponent>(Entity entity, IDComponent& component)
	{

	}

	template<>
	void Scene::OnComponentAdded<FolderComponent>(Entity entity, FolderComponent& component)
	{

	}

	template<>
	void Scene::OnComponentAdded<TransformComponent>(Entity entity, TransformComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<RelationshipComponent>(Entity entity, RelationshipComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<CameraComponent>(Entity entity, CameraComponent& component)
	{
		if (m_ViewportWidth > 0 && m_ViewportHeight > 0)
			component.Camera.SetViewportSize(m_ViewportWidth, m_ViewportHeight);
	}

	template<>
	void Scene::OnComponentAdded<ScriptComponent>(Entity entity, ScriptComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<SpriteRendererComponent>(Entity entity, SpriteRendererComponent& component)
	{

	}

	template<>
	void Scene::OnComponentAdded<SpriteAnimatorComponent>(Entity entity, SpriteAnimatorComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<TilemapComponent>(Entity entity, TilemapComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<TerrainComponent>(Entity entity, TerrainComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<CircleRendererComponent>(Entity entity, CircleRendererComponent& component)
	{

	}

	template<>
	void Scene::OnComponentAdded<TagComponent>(Entity entity, TagComponent& component)
	{

	}

	template<>
	void Scene::OnComponentAdded<NativeScriptComponent>(Entity entity, NativeScriptComponent& component)
	{

	}

	template<>
	void Scene::OnComponentAdded<RigidBody2DComponent>(Entity entity, RigidBody2DComponent& component)
	{

	}

	template<>
	void Scene::OnComponentAdded<BoxCollider2DComponent>(Entity entity, BoxCollider2DComponent& component)
	{

	}

	template<>
	void Scene::OnComponentAdded<PolygonCollider2DComponent>(Entity entity, PolygonCollider2DComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<CapsuleCollider2DComponent>(Entity entity, CapsuleCollider2DComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<EdgeCollider2DComponent>(Entity entity, EdgeCollider2DComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<JointComponent>(Entity entity, JointComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<Joint2DComponent>(Entity entity, Joint2DComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<CircleCollider2DComponent>(Entity entity, CircleCollider2DComponent& component)
	{

	}

	template<>
	void Scene::OnComponentAdded<RigidBodyComponent>(Entity entity, RigidBodyComponent& component)
	{
		(void)component;
		if (m_PhysicsScene && !m_SpawningPrefab)
			m_PhysicsScene->CreateBody(entity);
	}

	template<>
	void Scene::OnComponentAdded<CharacterControllerComponent>(Entity entity, CharacterControllerComponent& component)
	{
		(void)component;
		if (m_PhysicsScene && !m_SpawningPrefab)
			m_PhysicsScene->CreateCharacterController(entity);
	}

	template<>
	void Scene::OnComponentAdded<CompoundColliderComponent>(Entity entity, CompoundColliderComponent& component)
	{
		(void)entity;
		(void)component;
	}

	template<>
	void Scene::OnComponentAdded<BoxColliderComponent>(Entity entity, BoxColliderComponent& component)
	{

	}

	template<>
	void Scene::OnComponentAdded<SphereColliderComponent>(Entity entity, SphereColliderComponent& component)
	{

	}

	template<>
	void Scene::OnComponentAdded<CapsuleColliderComponent>(Entity entity, CapsuleColliderComponent& component)
	{

	}

	template<>
	void Scene::OnComponentAdded<MeshColliderComponent>(Entity entity, MeshColliderComponent& component)
	{

	}

	template<>
	void Scene::OnComponentAdded<TextComponent>(Entity entity, TextComponent& component)
	{

	}

	template<>
	void Scene::OnComponentAdded<ParticleSystemComponent>(Entity entity, ParticleSystemComponent& component)
	{

	}

	template<>
	void Scene::OnComponentAdded<UICanvasComponent>(Entity entity, UICanvasComponent& component)
	{

	}

	template<>
	void Scene::OnComponentAdded<UIElementComponent>(Entity entity, UIElementComponent& component)
	{

	}

	template<>
	void Scene::OnComponentAdded<UIImageComponent>(Entity entity, UIImageComponent& component)
	{

	}

	template<>
	void Scene::OnComponentAdded<UITextComponent>(Entity entity, UITextComponent& component)
	{

	}

	template<>
	void Scene::OnComponentAdded<UIWidgetComponent>(Entity entity, UIWidgetComponent& component)
	{

	}

	template<>
	void Scene::OnComponentAdded<AudioSourceComponent>(Entity entity, AudioSourceComponent& component)
	{
		component.ScriptPaused = false;
		ReleaseRuntimeAudio(entity);
	}

	template<>
	void Scene::OnComponentAdded<MusicDirectorComponent>(Entity entity, MusicDirectorComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<AudioPortalComponent>(Entity entity, AudioPortalComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<AudioZoneComponent>(Entity entity, AudioZoneComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<AudioSurfaceComponent>(Entity entity, AudioSurfaceComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<AudioListenerComponent>(Entity entity, AudioListenerComponent& component)
	{
	}

	// 3D Component specializations

	template<>
	void Scene::OnComponentAdded<MeshComponent>(Entity entity, MeshComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<MeshTagComponent>(Entity entity, MeshTagComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<PrefabComponent>(Entity entity, PrefabComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<StaticMeshComponent>(Entity entity, StaticMeshComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<SkeletonComponent>(Entity entity, SkeletonComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<SubmeshComponent>(Entity entity, SubmeshComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<DirectionalLightComponent>(Entity entity, DirectionalLightComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<PointLightComponent>(Entity entity, PointLightComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<SpotLightComponent>(Entity entity, SpotLightComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<AreaLightComponent>(Entity entity, AreaLightComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<ReflectionProbeComponent>(Entity entity, ReflectionProbeComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<CloudLayerComponent>(Entity entity, CloudLayerComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<VolumetricCloudComponent>(Entity entity, VolumetricCloudComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<WindComponent>(Entity entity, WindComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<TreeComponent>(Entity entity, TreeComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<GrassPusherComponent>(Entity entity, GrassPusherComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<WaterComponent>(Entity entity, WaterComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<FogVolumeComponent>(Entity entity, FogVolumeComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<LightningComponent>(Entity entity, LightningComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<DecalComponent>(Entity entity, DecalComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<SkyLightComponent>(Entity entity, SkyLightComponent& component)
	{
	}

}

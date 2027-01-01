// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "Lux/Scene/Prefab.h"

#include "Lux/Scene/Components.h"
#include "Lux/Scene/Entity.h"
#include "Lux/Scene/Scene.h"

namespace Lux {

	template<typename... Component>
	static void CopyComponentIfExists(Entity dst, Entity src)
	{
		([&]()
		{
			if (src.HasComponent<Component>())
				dst.AddOrReplaceComponent<Component>(src.GetComponent<Component>());
		}(), ...);
	}

	template<typename... Component>
	static void CopyComponentIfExists(ComponentGroup<Component...>, Entity dst, Entity src)
	{
		CopyComponentIfExists<Component...>(dst, src);
	}

	using PrefabCloneComponents =
		ComponentGroup<TransformComponent, SpriteRendererComponent, SpriteAnimatorComponent, PolygonCollider2DComponent, CapsuleCollider2DComponent, EdgeCollider2DComponent, Joint2DComponent, JointComponent, TilemapComponent, TerrainComponent, CircleRendererComponent, CameraComponent, ScriptComponent,
		NativeScriptComponent, RigidBody2DComponent, BoxCollider2DComponent, CircleCollider2DComponent,
		RigidBodyComponent, CharacterControllerComponent, CompoundColliderComponent, BoxColliderComponent, SphereColliderComponent, CapsuleColliderComponent, MeshColliderComponent, TextComponent, UICanvasComponent, UIElementComponent, UIImageComponent, UITextComponent, UIWidgetComponent, ParticleSystemComponent,
		MeshComponent, MeshTagComponent, StaticMeshComponent, SkeletonComponent, SubmeshComponent,
		DirectionalLightComponent, PointLightComponent, SpotLightComponent, AreaLightComponent, SkyLightComponent, ReflectionProbeComponent, DecalComponent, FogVolumeComponent, WaterComponent, WindComponent, GrassPusherComponent, TreeComponent, LightningComponent, VolumetricCloudComponent, AudioSourceComponent, AudioListenerComponent, AudioSurfaceComponent, AudioZoneComponent, AudioPortalComponent, MusicDirectorComponent>;

	Prefab::Prefab()
	{
		m_Scene = Ref<Scene>::Create();
	}

	void Prefab::Create(Entity entity, bool serialize, std::unordered_map<UUID, UUID>* outSourceToPrefab)
	{
		(void)serialize;
		m_Entity = CreatePrefabFromEntity(entity, outSourceToPrefab);
	}

	UUID Prefab::GetRootEntityID() const
	{
		return m_Entity ? m_Entity.GetUUID() : UUID(0);
	}

	std::unordered_set<AssetHandle> Prefab::GetAssetList(bool recursive)
	{
		(void)recursive;
		return m_Scene ? m_Scene->GetAssetList() : std::unordered_set<AssetHandle>{};
	}

	Entity Prefab::CreatePrefabFromEntity(Entity entity, std::unordered_map<UUID, UUID>* outSourceToPrefab)
	{
		LUX_CORE_ASSERT(entity, "Cannot create prefab from null entity!");

		m_Scene = Ref<Scene>::Create();
		m_Entity = {};

		std::unordered_map<UUID, UUID> entityMap;
		std::function<Entity(Entity, Entity)> duplicateHierarchy;
		duplicateHierarchy = [&](Entity source, Entity parent) -> Entity
		{
			Entity destination = m_Scene->CreateEntity(source.GetName());
			CopyComponentIfExists(PrefabCloneComponents{}, destination, source);
			destination.GetComponent<TagComponent>().Active = source.GetComponent<TagComponent>().Active;
			destination.GetComponent<TagComponent>().UserTag = source.GetComponent<TagComponent>().UserTag;
			source.GetScene()->GetScriptStorage().CopyEntityFields(source.GetUUID(), m_Scene->GetScriptStorage(), destination.GetUUID());

			entityMap[source.GetUUID()] = destination.GetUUID();

			if (parent)
				destination.SetParent(parent);

			if (source.HasComponent<RelationshipComponent>())
			{
				for (const UUID childID : source.Children())
				{
					Entity child = source.GetScene()->GetEntityByUUID(childID);
					if (child)
						duplicateHierarchy(child, destination);
				}
			}

			return destination;
		};

		Entity root = duplicateHierarchy(entity, {});
		m_Scene->RemapAudioListenerTargets(entityMap, true);
		if (outSourceToPrefab)
		{
			for (const auto& [sourceID, destinationID] : entityMap)
				outSourceToPrefab->insert_or_assign(sourceID, destinationID);
		}
		m_Entity = root;
		return root;
	}

}

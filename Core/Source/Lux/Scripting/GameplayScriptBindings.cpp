// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "GameplayScriptBindings.h"
#include "ScriptEngine.h"

#include "Lux/Asset/AssetManager.h"
#include "Lux/Core/Application.h"
#include "Lux/Core/Input.h"
#include "Lux/Physics/CharacterController.h"
#include "Lux/Physics/PhysicsBody.h"
#include "Lux/Physics/PhysicsScene.h"
#include "Lux/Physics2D/PhysicsScene2D.h"
#include "Lux/Scene/Entity.h"
#include "Lux/Scene/Scene.h"

#include <Coral/Assembly.hpp>

#include <box2d/b2_body.h>

#include <glm/gtc/quaternion.hpp>

#include <cmath>

namespace Lux
{
	namespace
	{
		// The values of the C# enum of the same name, in the same order.
		enum class Property : int32_t
		{
			// Scene wide (the entity is ignored)
			Gravity = 0, Gravity2D,
			ExposureMode, Aperture, ShutterSpeed, ISO, ExposureEV100, ExposureCompensation, Saturation, Contrast, Gamma,
			ColorFilter, Tonemap, WhiteTemperature, WhiteTint, Lift, GradeGamma, Gain,
			FogEnabled, FogDensity, FogHeight, FogHeightFalloff, FogStart, FogMaxDistance, FogColor,
			// Entity
			WorldTranslation,
			CameraSolidBackground, CameraBackgroundColor,
			BodyType, BodyLayer, BodyLinearDrag, BodyAngularDrag, BodyGravityDisabled, BodyTrigger, BodyLockedAxes,
			BodyMaxLinearVelocity, BodyMaxAngularVelocity, BodyCollisionDetection,
			BoxFriction, BoxRestitution, SphereFriction, SphereRestitution, CapsuleFriction, CapsuleRestitution,
			MeshColliderFriction, MeshColliderRestitution,
			CharacterSlopeLimit, CharacterStepOffset,
			Body2DFixedRotation, Body2DLinearDrag, Body2DAngularDrag, Body2DBullet,
			PolygonOffset, PolygonDensity, PolygonFriction, PolygonRestitution, PolygonTrigger,
			CapsuleOffset2D, CapsuleRadius2D, CapsuleHeight2D, CapsuleDirection2D, CapsuleDensity2D, CapsuleFriction2D, CapsuleRestitution2D, CapsuleTrigger2D,
			EdgeLoop, EdgeOffset, EdgeFriction, EdgeRestitution, EdgeTrigger,
			JointType, JointConnected, JointAnchor, JointConnectedAnchor, JointAutoLength, JointLength, JointStiffness, JointDamping,
			JointLimitEnabled, JointLowerLimit, JointUpperLimit, JointMotorEnabled, JointMotorSpeed, JointMaxMotorForce,
			CanvasSortOrder, CanvasMatch, CanvasScaleFactor,
			ImagePointFilter, ImageSliceBorder, ImageSliceScale,
			UITextAlignHorizontal, UITextAlignVertical, UITextWrap, UITextLineSpacing, WidgetMaxLength,
			TextScreenSpace, TextDropShadow, TextShadowDistance, TextShadowColor,
			MeshVisible,
			SkyDynamic, SkyFollowsSun, SkyParameters, SkyLod,
			// Placed clouds; the material values follow VolumeMaterialProperty's order.
			CloudSeed, CloudEllipsoidCount, CloudExtents, CloudSoftness, CloudErosion, CloudNoiseScale, CloudWind, CloudShadowDensity,
			CloudDensityScale, CloudScattering, CloudScatteringStrength, CloudAbsorption, CloudAbsorptionStrength, CloudAnisotropy,
			// Sky clouds. Each layer's values start at CloudLayerFirst + layer * CloudLayerStride.
			SkyCloudsWeatherScale, SkyCloudsSeed, SkyCloudsShadowDensity,
			CloudFluid, CloudFluidGrowth, CloudFluidTurbulence,
			// Water, in WaterComponent's order.
			WaterShape, WaterSize, WaterRiverWidth, WaterFlowSpeed, WaterColour, WaterClarity, WaterWaveHeight, WaterWaveLength, WaterWaveSpeed, WaterWindDirection, WaterRoughness, WaterShoreFoam, WaterCrestFoam, WaterCaustics, WaterBuoyancy, WaterDensity, WaterDrag,
			SkyAtmosphericSunlight,
			WindEnabled, WindDirection, WindSpeed, WindGustSize, WindGustiness,
			GrassPusherRadius, GrassPusherStrength, GrassPusherLeavesTracks,
			TreeSpecies, TreeSeed, TreeQuality, TreeVisible, TreeAge, TreeCondition,
			CloudLayerFirst = 1000
		};
		constexpr int32_t CloudLayerStride = 32;
		constexpr int32_t CloudLayerMaterial = 11; // the first material value of a layer

		enum class PointList : int32_t { Polygon = 0, Edge };

		Scene* CurrentScene()
		{
			if (!Application::IsGameThread())
			{
				LUX_CORE_ERROR_TAG("ScriptEngine", "Gameplay scripting calls must run on the main thread");
				return nullptr;
			}
			return ScriptEngine::GetInstance().GetCurrentScene().Raw();
		}

		Entity EntityOf(uint64_t id)
		{
			Scene* scene = CurrentScene();
			if (!scene)
				return {};
			Entity entity = scene->TryGetEntityWithUUID(id);
			if (!entity)
				LUX_CONSOLE_LOG_ERROR("A script used entity {} after it was destroyed (or it never existed)", id);
			return entity;
		}

		template<typename TComponent>
		TComponent* ComponentOf(uint64_t id)
		{
			Entity entity = EntityOf(id);
			if (!entity)
				return nullptr;
			TComponent* component = entity.TryGetComponent<TComponent>();
			if (!component)
				LUX_CONSOLE_LOG_ERROR("Entity {} ({}) does not have that component", id, entity.GetName());
			return component;
		}

		bool IsFinite(const glm::vec4& v)
		{
			return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::isfinite(v.w);
		}

		// One property read into `value`, or written from it.
		struct Access
		{
			bool Set;
			glm::vec4& Value;

			bool operator()(float& field, float minimum = -FLT_MAX) const
			{
				if (Set) field = std::max(Value.x, minimum);
				else Value.x = field;
				return true;
			}
			bool operator()(bool& field) const
			{
				if (Set) field = Value.x != 0.0f;
				else Value.x = field ? 1.0f : 0.0f;
				return true;
			}
			// Integers and enums, clamped to [0, last] so a script cannot store a value the engine has no case for.
			template<typename T>
			bool Integer(T& field, int64_t first, int64_t last) const
			{
				if (Set) field = static_cast<T>(std::clamp(static_cast<int64_t>(Value.x), first, last));
				else Value.x = static_cast<float>(static_cast<int64_t>(field));
				return true;
			}
			bool operator()(glm::vec2& field) const
			{
				if (Set) field = glm::vec2(Value);
				else Value = glm::vec4(field, 0.0f, 0.0f);
				return true;
			}
			bool operator()(glm::vec3& field) const
			{
				if (Set) field = glm::vec3(Value);
				else Value = glm::vec4(field, 0.0f);
				return true;
			}
			bool operator()(glm::vec4& field) const
			{
				if (Set) field = Value;
				else Value = field;
				return true;
			}
		};

		bool SceneProperty(Scene& scene, Property property, const Access& access)
		{
			if (property == Property::Gravity)
			{
				Ref<PhysicsScene> physics = scene.GetPhysicsScene();
				if (!physics)
					return false;
				glm::vec3 gravity = physics->GetGravity();
				access(gravity);
				if (access.Set)
					physics->SetGravity(gravity);
				return true;
			}
			if (property == Property::Gravity2D)
			{
				PhysicsScene2D* physics = scene.GetPhysicsScene2D();
				if (!physics)
					return false;
				glm::vec2 gravity = physics->GetGravity();
				access(gravity);
				if (access.Set)
					physics->SetGravity(gravity);
				return true;
			}

			PostProcessSettings& post = scene.GetPostProcessSettings();
			switch (property)
			{
				case Property::ExposureMode: return access.Integer(post.ExposureControl, 0, 3);
				case Property::Aperture: return access(post.Aperture, 0.1f);
				case Property::ShutterSpeed: return access(post.ShutterSpeed, 0.000001f);
				case Property::ISO: return access(post.ISO, 1.0f);
				case Property::ExposureEV100: return access(post.ExposureEV100);
				case Property::ExposureCompensation: return access(post.ExposureCompensation);
				case Property::Saturation: return access(post.Saturation, 0.0f);
				case Property::Contrast: return access(post.Contrast, 0.0f);
				case Property::Gamma: return access(post.Gamma, 0.1f);
				case Property::ColorFilter: return access(post.ColorFilter);
				case Property::Tonemap: return access.Integer(post.Tonemap, 0, 2);
				case Property::WhiteTemperature: return access(post.WhiteTemperature);
				case Property::WhiteTint: return access(post.WhiteTint);
				case Property::Lift: return access(post.Lift);
				case Property::GradeGamma: return access(post.GradeGamma);
				case Property::Gain: return access(post.Gain);
				case Property::FogEnabled: return access(post.HeightFog.Enabled);
				case Property::FogDensity: return access(post.HeightFog.Density, 0.0f);
				case Property::FogHeight: return access(post.HeightFog.ReferenceHeight);
				case Property::FogHeightFalloff: return access(post.HeightFog.HeightFalloff, 0.0f);
				case Property::FogStart: return access(post.HeightFog.StartDistance, 0.0f);
				case Property::FogMaxDistance: return access(post.HeightFog.MaxDistance, 0.0f);
				case Property::FogColor: return access(post.HeightFog.Colour);
				default: return false;
			}
		}

		// Runs `use(component)` when the entity has it; says so when it does not.
		template<typename TComponent, typename Use>
		bool With(Entity entity, Use&& use)
		{
			TComponent* component = ComponentOf<TComponent>(entity.GetUUID());
			return component && use(*component);
		}

		bool BodyProperty(Scene& scene, Entity entity, RigidBodyComponent& body, Property property, const Access& access)
		{
			Ref<PhysicsScene> physics = scene.GetPhysicsScene();
			Ref<PhysicsBody> live = physics ? physics->GetBody(entity) : nullptr;
			switch (property)
			{
				case Property::BodyType:
				{
					EBodyType type = body.BodyType;
					access.Integer(type, 0, 2);
					if (!access.Set)
						return true;
					// Jolt gives a body created static no motion data, so it can never start moving.
					if (live && live->IsStatic() && type != EBodyType::Static && !body.EnableDynamicTypeChange)
					{
						LUX_CONSOLE_LOG_ERROR("{}: tick Enable Dynamic Type Change to make a static body move", entity.GetName());
						return false;
					}
					body.BodyType = type;
					if (live)
						physics->SetBodyType(entity, type);
					return true;
				}
				case Property::BodyLayer:
					access.Integer(body.LayerID, 0, 31);
					if (access.Set && live) live->SetCollisionLayer(body.LayerID);
					return true;
				case Property::BodyLinearDrag:
					access(body.LinearDrag, 0.0f);
					if (access.Set && live && !live->IsStatic()) live->SetLinearDrag(body.LinearDrag);
					return true;
				case Property::BodyAngularDrag:
					access(body.AngularDrag, 0.0f);
					if (access.Set && live && !live->IsStatic()) live->SetAngularDrag(body.AngularDrag);
					return true;
				case Property::BodyGravityDisabled:
					access(body.DisableGravity);
					if (access.Set && live && !live->IsStatic()) live->SetGravityEnabled(!body.DisableGravity);
					return true;
				case Property::BodyTrigger:
					access(body.IsTrigger);
					if (access.Set && live) live->ChangeTriggerState(body.IsTrigger);
					return true;
				case Property::BodyLockedAxes:
				{
					access.Integer(body.LockedAxes, 0, 63);
					if (access.Set && live && !live->IsStatic())
					{
						for (uint32_t axis = 0; axis < 6; axis++)
							live->SetAxisLock(static_cast<EActorAxis>(BIT(axis)), (static_cast<uint32_t>(body.LockedAxes) & BIT(axis)) != 0, true);
					}
					return true;
				}
				case Property::BodyMaxLinearVelocity:
					access(body.MaxLinearVelocity, 0.0f);
					if (access.Set && live && !live->IsStatic()) live->SetMaxLinearVelocity(body.MaxLinearVelocity);
					return true;
				case Property::BodyMaxAngularVelocity:
					access(body.MaxAngularVelocity, 0.0f);
					if (access.Set && live && !live->IsStatic()) live->SetMaxAngularVelocity(body.MaxAngularVelocity);
					return true;
				case Property::BodyCollisionDetection:
					access.Integer(body.CollisionDetection, 0, 1);
					if (access.Set && live && !live->IsStatic()) live->SetCollisionDetectionMode(body.CollisionDetection);
					return true;
				default: return false;
			}
		}

		bool Material(Scene& scene, Entity entity, float& field, const Access& access)
		{
			access(field, 0.0f);
			if (access.Set)
			{
				if (Ref<PhysicsScene> physics = scene.GetPhysicsScene())
					physics->RefreshShape(entity);
			}
			return true;
		}

		// A 2D collider field: in Play or Simulate the body's fixtures are made again from the component.
		template<typename Use>
		bool Fixture(Scene& scene, Entity entity, const Access& access, Use&& use)
		{
			use();
			if (access.Set)
			{
				if (PhysicsScene2D* physics = scene.GetPhysicsScene2D())
					physics->RebuildColliders(entity);
			}
			return true;
		}

		bool VolumeMaterialProperty(VolumeMaterial& material, int32_t field, const Access& access)
		{
			switch (field)
			{
				case 0: return access(material.DensityScale, 0.0f);
				case 1: return access(material.ScatteringColor);
				case 2: return access(material.ScatteringStrength, 0.0f);
				case 3: return access(material.AbsorptionColor);
				case 4: return access(material.AbsorptionStrength, 0.0f);
				case 5: return access(material.Anisotropy, -0.95f);
				default: return false;
			}
		}

		bool CloudLayerProperty(Entity entity, int32_t offset, const Access& access)
		{
			return With<CloudLayerComponent>(entity, [&](auto& sky)
			{
				const int32_t layer = offset / CloudLayerStride;
				if (offset < 0 || layer >= static_cast<int32_t>(sky.Layers.size()))
					return false;
				CloudLayer& sheet = sky.Layers[layer];
				const int32_t field = offset % CloudLayerStride;
				switch (field)
				{
					case 0: return access(sheet.Enabled);
					case 1: return access(sheet.BaseAltitude, 0.0f);
					case 2: return access(sheet.Thickness, 1.0f);
					case 3: return access(sheet.CoverageMin, 0.0f);
					case 4: return access(sheet.CoverageMax, 0.0f);
					case 5: return access(sheet.CloudType, 0.0f);
					case 6: return access(sheet.NoiseScale, 1.0f);
					case 7: return access(sheet.DetailScale, 1.0f);
					case 8: return access(sheet.Erosion, 0.0f);
					case 9: return access(sheet.Stretch, 1.0f);
					case 10: return access(sheet.Wind);
					default: return VolumeMaterialProperty(sheet.Material, field - CloudLayerMaterial, access);
				}
			});
		}

		bool EntityProperty(Scene& scene, Entity entity, Property property, const Access& access)
		{
			auto body = [&] { return With<RigidBodyComponent>(entity, [&](auto& c) { return BodyProperty(scene, entity, c, property, access); }); };
			auto box = [&](auto use) { return With<BoxColliderComponent>(entity, [&](auto& c) { return Material(scene, entity, use(c.Material), access); }); };
			auto sphere = [&](auto use) { return With<SphereColliderComponent>(entity, [&](auto& c) { return Material(scene, entity, use(c.Material), access); }); };
			auto capsule = [&](auto use) { return With<CapsuleColliderComponent>(entity, [&](auto& c) { return Material(scene, entity, use(c.Material), access); }); };
			auto mesh = [&](auto use) { return With<MeshColliderComponent>(entity, [&](auto& c) { return Material(scene, entity, use(c.Material), access); }); };
			auto friction = [](ColliderMaterial& m) -> float& { return m.Friction; };
			auto restitution = [](ColliderMaterial& m) -> float& { return m.Restitution; };

			auto body2D = [&](auto use)
			{
				return With<RigidBody2DComponent>(entity, [&](auto& c)
				{
					use(c);
					if (b2Body* live = static_cast<b2Body*>(c.RuntimeBody); live && access.Set && scene.GetPhysicsScene2D())
					{
						live->SetFixedRotation(c.FixedRotation);
						live->SetLinearDamping(c.LinearDrag);
						live->SetAngularDamping(c.AngularDrag);
						live->SetBullet(c.IsBullet);
					}
					return true;
				});
			};
			auto polygon = [&](auto use) { return With<PolygonCollider2DComponent>(entity, [&](auto& c) { return Fixture(scene, entity, access, [&] { use(c); }); }); };
			auto capsule2D = [&](auto use) { return With<CapsuleCollider2DComponent>(entity, [&](auto& c) { return Fixture(scene, entity, access, [&] { use(c); }); }); };
			auto edge = [&](auto use) { return With<EdgeCollider2DComponent>(entity, [&](auto& c) { return Fixture(scene, entity, access, [&] { use(c); }); }); };
			auto joint = [&](auto use)
			{
				return With<Joint2DComponent>(entity, [&](auto& c)
				{
					use(c);
					if (PhysicsScene2D* physics = scene.GetPhysicsScene2D(); physics && access.Set)
					{
						// The motor, the limits and the spring change on the live joint; the rest makes it again.
						const bool live = property >= Property::JointLength;
						physics->UpdateJoint(entity, !live);
					}
					return true;
				});
			};

			switch (property)
			{
				case Property::WorldTranslation:
				{
					glm::vec3 position = scene.GetWorldSpaceTransform(entity).Translation;
					access(position);
					if (access.Set)
					{
						if (Entity parent = entity.GetParent())
							position = glm::vec3(glm::inverse(scene.GetWorldSpaceTransformMatrix(parent)) * glm::vec4(position, 1.0f));
						entity.Transform().Translation = position;
					}
					return true;
				}
				case Property::CameraSolidBackground: return With<CameraComponent>(entity, [&](auto& c) { return access(c.SolidBackground); });
				case Property::CameraBackgroundColor: return With<CameraComponent>(entity, [&](auto& c) { return access(c.BackgroundColor); });

				case Property::BodyType:
				case Property::BodyLayer:
				case Property::BodyLinearDrag:
				case Property::BodyAngularDrag:
				case Property::BodyGravityDisabled:
				case Property::BodyTrigger:
				case Property::BodyLockedAxes:
				case Property::BodyMaxLinearVelocity:
				case Property::BodyMaxAngularVelocity:
				case Property::BodyCollisionDetection:
					return body();

				case Property::BoxFriction: return box(friction);
				case Property::BoxRestitution: return box(restitution);
				case Property::SphereFriction: return sphere(friction);
				case Property::SphereRestitution: return sphere(restitution);
				case Property::CapsuleFriction: return capsule(friction);
				case Property::CapsuleRestitution: return capsule(restitution);
				case Property::MeshColliderFriction: return mesh(friction);
				case Property::MeshColliderRestitution: return mesh(restitution);

				case Property::CharacterSlopeLimit:
				case Property::CharacterStepOffset:
					return With<CharacterControllerComponent>(entity, [&](auto& c)
					{
						const bool slope = property == Property::CharacterSlopeLimit;
						access(slope ? c.SlopeLimitDeg : c.StepOffset, 0.0f);
						Ref<PhysicsScene> physics = scene.GetPhysicsScene();
						if (Ref<CharacterController> live = physics && access.Set ? physics->GetCharacterController(entity) : nullptr)
							slope ? live->SetSlopeLimit(c.SlopeLimitDeg) : live->SetStepOffset(c.StepOffset);
						return true;
					});

				case Property::Body2DFixedRotation: return body2D([&](auto& c) { access(c.FixedRotation); });
				case Property::Body2DLinearDrag: return body2D([&](auto& c) { access(c.LinearDrag, 0.0f); });
				case Property::Body2DAngularDrag: return body2D([&](auto& c) { access(c.AngularDrag, 0.0f); });
				case Property::Body2DBullet: return body2D([&](auto& c) { access(c.IsBullet); });

				case Property::PolygonOffset: return polygon([&](auto& c) { access(c.Offset); });
				case Property::PolygonDensity: return polygon([&](auto& c) { access(c.Density, 0.0f); });
				case Property::PolygonFriction: return polygon([&](auto& c) { access(c.Friction, 0.0f); });
				case Property::PolygonRestitution: return polygon([&](auto& c) { access(c.Restitution, 0.0f); });
				case Property::PolygonTrigger: return polygon([&](auto& c) { access(c.IsTrigger); });

				case Property::CapsuleOffset2D: return capsule2D([&](auto& c) { access(c.Offset); });
				case Property::CapsuleRadius2D: return capsule2D([&](auto& c) { access(c.Radius, 0.01f); });
				case Property::CapsuleHeight2D: return capsule2D([&](auto& c) { access(c.Height, 0.0f); });
				case Property::CapsuleDirection2D: return capsule2D([&](auto& c) { access.Integer(c.CapsuleDirection, 0, 1); });
				case Property::CapsuleDensity2D: return capsule2D([&](auto& c) { access(c.Density, 0.0f); });
				case Property::CapsuleFriction2D: return capsule2D([&](auto& c) { access(c.Friction, 0.0f); });
				case Property::CapsuleRestitution2D: return capsule2D([&](auto& c) { access(c.Restitution, 0.0f); });
				case Property::CapsuleTrigger2D: return capsule2D([&](auto& c) { access(c.IsTrigger); });

				case Property::EdgeLoop: return edge([&](auto& c) { access(c.Loop); });
				case Property::EdgeOffset: return edge([&](auto& c) { access(c.Offset); });
				case Property::EdgeFriction: return edge([&](auto& c) { access(c.Friction, 0.0f); });
				case Property::EdgeRestitution: return edge([&](auto& c) { access(c.Restitution, 0.0f); });
				case Property::EdgeTrigger: return edge([&](auto& c) { access(c.IsTrigger); });

				case Property::JointType: return joint([&](auto& c) { access.Integer(c.JointType, 0, 3); });
				case Property::JointAnchor: return joint([&](auto& c) { access(c.Anchor); });
				case Property::JointConnectedAnchor: return joint([&](auto& c) { access(c.ConnectedAnchor); });
				case Property::JointAutoLength: return joint([&](auto& c) { access(c.AutoLength); });
				case Property::JointLength: return joint([&](auto& c) { access(c.Length, 0.0f); });
				case Property::JointStiffness: return joint([&](auto& c) { access(c.Stiffness, 0.0f); });
				case Property::JointDamping: return joint([&](auto& c) { access(c.Damping, 0.0f); });
				case Property::JointLimitEnabled: return joint([&](auto& c) { access(c.EnableLimit); });
				case Property::JointLowerLimit: return joint([&](auto& c) { access(c.LowerLimit); });
				case Property::JointUpperLimit: return joint([&](auto& c) { access(c.UpperLimit); });
				case Property::JointMotorEnabled: return joint([&](auto& c) { access(c.EnableMotor); });
				case Property::JointMotorSpeed: return joint([&](auto& c) { access(c.MotorSpeed); });
				case Property::JointMaxMotorForce: return joint([&](auto& c) { access(c.MaxMotorForce, 0.0f); });

				case Property::CanvasSortOrder: return With<UICanvasComponent>(entity, [&](auto& c) { return access.Integer(c.SortOrder, -32768, 32767); });
				case Property::CanvasMatch: return With<UICanvasComponent>(entity, [&](auto& c) { return access(c.Match, 0.0f); });
				case Property::CanvasScaleFactor: return With<UICanvasComponent>(entity, [&](auto& c) { return access(c.ScaleFactor, 0.01f); });
				case Property::ImagePointFilter: return With<UIImageComponent>(entity, [&](auto& c) { return access(c.PointFilter); });
				case Property::ImageSliceBorder: return With<UIImageComponent>(entity, [&](auto& c) { return access(c.SliceBorder); });
				case Property::ImageSliceScale: return With<UIImageComponent>(entity, [&](auto& c) { return access(c.SliceScale, 0.0f); });
				case Property::UITextAlignHorizontal: return With<UITextComponent>(entity, [&](auto& c) { return access.Integer(c.AlignH, 0, 2); });
				case Property::UITextAlignVertical: return With<UITextComponent>(entity, [&](auto& c) { return access.Integer(c.AlignV, 0, 2); });
				case Property::UITextWrap: return With<UITextComponent>(entity, [&](auto& c) { return access(c.Wrap); });
				case Property::UITextLineSpacing: return With<UITextComponent>(entity, [&](auto& c) { return access(c.LineSpacing); });
				case Property::WidgetMaxLength: return With<UIWidgetComponent>(entity, [&](auto& c) { return access.Integer(c.MaxLength, 0, 4096); });
				case Property::TextScreenSpace: return With<TextComponent>(entity, [&](auto& c) { return access(c.ScreenSpace); });
				case Property::TextDropShadow: return With<TextComponent>(entity, [&](auto& c) { return access(c.DropShadow); });
				case Property::TextShadowDistance: return With<TextComponent>(entity, [&](auto& c) { return access(c.ShadowDistance, 0.0f); });
				case Property::TextShadowColor: return With<TextComponent>(entity, [&](auto& c) { return access(c.ShadowColor); });
				case Property::MeshVisible: return With<StaticMeshComponent>(entity, [&](auto& c) { return access(c.Visible); });
				case Property::SkyDynamic: return With<SkyLightComponent>(entity, [&](auto& c) { return access(c.DynamicSky); });
				case Property::SkyAtmosphericSunlight: return With<SkyLightComponent>(entity, [&](auto& c) { return access(c.AtmosphericSunlight); });
				case Property::SkyFollowsSun: return With<SkyLightComponent>(entity, [&](auto& c) { return access(c.SunFollowsLight); });
				case Property::SkyParameters: return With<SkyLightComponent>(entity, [&](auto& c) { return access(c.TurbidityAzimuthInclination); });
				case Property::SkyLod: return With<SkyLightComponent>(entity, [&](auto& c) { return access(c.Lod, 0.0f); });
				case Property::CloudSeed: return With<VolumetricCloudComponent>(entity, [&](auto& c) { return access.Integer(c.Shape.Seed, 0, 1000000); });
				case Property::CloudEllipsoidCount: return With<VolumetricCloudComponent>(entity, [&](auto& c) { return access.Integer(c.Shape.EllipsoidCount, 0, MaxCloudEllipsoids); });
				case Property::CloudExtents: return With<VolumetricCloudComponent>(entity, [&](auto& c) { return access(c.Shape.Extents); });
				case Property::CloudSoftness: return With<VolumetricCloudComponent>(entity, [&](auto& c) { return access(c.Softness, 0.01f); });
				case Property::CloudErosion: return With<VolumetricCloudComponent>(entity, [&](auto& c) { return access(c.Erosion, 0.0f); });
				case Property::CloudNoiseScale: return With<VolumetricCloudComponent>(entity, [&](auto& c) { return access(c.NoiseScale, 1.0f); });
				case Property::CloudWind: return With<VolumetricCloudComponent>(entity, [&](auto& c) { return access(c.Wind); });
				case Property::CloudFluid: return With<VolumetricCloudComponent>(entity, [&](auto& c) { return access(c.Fluid.Enabled); });
				case Property::CloudFluidGrowth: return With<VolumetricCloudComponent>(entity, [&](auto& c) { return access(c.Fluid.Growth, 0.0f); });
				case Property::CloudFluidTurbulence: return With<VolumetricCloudComponent>(entity, [&](auto& c) { return access(c.Fluid.Turbulence, 0.0f); });
				case Property::WaterShape: return With<WaterComponent>(entity, [&](auto& c)
				{
					int shape = static_cast<int>(c.Shape);
					const bool done = access.Integer(shape, 0, 2);
					c.Shape = static_cast<WaterShape>(shape);
					return done;
				});
				case Property::WaterSize: return With<WaterComponent>(entity, [&](auto& c) { return access(c.Size); });
				case Property::WaterRiverWidth: return With<WaterComponent>(entity, [&](auto& c) { return access(c.RiverWidth, 0.1f); });
				case Property::WaterFlowSpeed: return With<WaterComponent>(entity, [&](auto& c) { return access(c.FlowSpeed); });
				case Property::WaterColour: return With<WaterComponent>(entity, [&](auto& c) { return access(c.Colour); });
				case Property::WaterClarity: return With<WaterComponent>(entity, [&](auto& c) { return access(c.Clarity, 0.01f); });
				case Property::WaterWaveHeight: return With<WaterComponent>(entity, [&](auto& c) { return access(c.WaveHeight, 0.0f); });
				case Property::WaterWaveLength: return With<WaterComponent>(entity, [&](auto& c) { return access(c.WaveLength, 0.1f); });
				case Property::WaterWaveSpeed: return With<WaterComponent>(entity, [&](auto& c) { return access(c.WaveSpeed, 0.0f); });
				case Property::WaterWindDirection: return With<WaterComponent>(entity, [&](auto& c) { return access(c.WindDirection); });
				case Property::WaterRoughness: return With<WaterComponent>(entity, [&](auto& c) { return access(c.Roughness, 0.0f); });
				case Property::WaterShoreFoam: return With<WaterComponent>(entity, [&](auto& c) { return access(c.ShoreFoam, 0.0f); });
				case Property::WaterCrestFoam: return With<WaterComponent>(entity, [&](auto& c) { return access(c.CrestFoam, 0.0f); });
				case Property::WaterCaustics: return With<WaterComponent>(entity, [&](auto& c) { return access(c.Caustics, 0.0f); });
				case Property::WaterBuoyancy: return With<WaterComponent>(entity, [&](auto& c) { return access(c.Buoyancy); });
				case Property::WaterDensity: return With<WaterComponent>(entity, [&](auto& c) { return access(c.Density, 1.0f); });
				case Property::WaterDrag: return With<WaterComponent>(entity, [&](auto& c) { return access(c.Drag, 0.0f); });
				case Property::CloudShadowDensity: return With<VolumetricCloudComponent>(entity, [&](auto& c) { return access(c.ShadowDensityScale, 0.0f); });
				case Property::CloudDensityScale:
				case Property::CloudScattering:
				case Property::CloudScatteringStrength:
				case Property::CloudAbsorption:
				case Property::CloudAbsorptionStrength:
				case Property::CloudAnisotropy:
					return With<VolumetricCloudComponent>(entity, [&](auto& c)
					{
						return VolumeMaterialProperty(c.Material, static_cast<int32_t>(property) - static_cast<int32_t>(Property::CloudDensityScale), access);
					});
				case Property::SkyCloudsWeatherScale: return With<CloudLayerComponent>(entity, [&](auto& c) { return access(c.WeatherScale, 1.0f); });
				case Property::SkyCloudsSeed: return With<CloudLayerComponent>(entity, [&](auto& c) { return access.Integer(c.Seed, 0, 1000000); });
				case Property::SkyCloudsShadowDensity: return With<CloudLayerComponent>(entity, [&](auto& c) { return access(c.ShadowDensityScale, 0.0f); });
				case Property::WindEnabled: return With<WindComponent>(entity, [&](auto& c) { return access(c.Enabled); });
				case Property::WindDirection: return With<WindComponent>(entity, [&](auto& c) { return access(c.Direction); });
				case Property::WindSpeed: return With<WindComponent>(entity, [&](auto& c) { return access(c.Speed, 0.0f); });
				case Property::WindGustSize: return With<WindComponent>(entity, [&](auto& c) { return access(c.GustSize, 1.0f); });
				case Property::WindGustiness: return With<WindComponent>(entity, [&](auto& c) { return access(c.Gustiness, 0.0f); });
				case Property::GrassPusherRadius: return With<GrassPusherComponent>(entity, [&](auto& c) { return access(c.Radius, 0.0f); });
				case Property::GrassPusherStrength: return With<GrassPusherComponent>(entity, [&](auto& c) { return access(c.Strength, 0.0f); });
				case Property::GrassPusherLeavesTracks: return With<GrassPusherComponent>(entity, [&](auto& c) { return access(c.LeavesTracks); });
				case Property::TreeSpecies: return With<TreeComponent>(entity, [&](auto& c) { return access.Integer(c.Species, 0, (int64_t)TreeSpecies::Count - 1); });
				case Property::TreeSeed: return With<TreeComponent>(entity, [&](auto& c) { return access.Integer(c.Seed, 0, 1000000); });
				case Property::TreeQuality: return With<TreeComponent>(entity, [&](auto& c) { return access(c.Quality, 0.05f); });
				case Property::TreeVisible: return With<TreeComponent>(entity, [&](auto& c) { return access(c.Visible); });
				case Property::TreeAge: return With<TreeComponent>(entity, [&](auto& c) { return access(c.Age, 0.0f); });
				case Property::TreeCondition: return With<TreeComponent>(entity, [&](auto& c) { return access.Integer(c.Condition, 0, (int64_t)TreeCondition::Count - 1); });
				// JointConnected holds an entity ID, which does not fit a float: see Joint_GetConnected.
				default:
					return property >= Property::CloudLayerFirst
						&& CloudLayerProperty(entity, static_cast<int32_t>(property) - static_cast<int32_t>(Property::CloudLayerFirst), access);
			}
		}

		bool Apply(uint64_t id, int32_t which, bool set, glm::vec4& value)
		{
			const auto property = static_cast<Property>(which);
			const Access access{ set, value };
			if (property < Property::WorldTranslation)
			{
				Scene* scene = CurrentScene();
				return scene && SceneProperty(*scene, property, access);
			}
			Entity entity = EntityOf(id);
			return entity && EntityProperty(*CurrentScene(), entity, property, access);
		}

		Coral::Bool32 Property_Get(uint64_t id, int32_t property, glm::vec4* out)
		{
			*out = glm::vec4(0.0f);
			return Apply(id, property, false, *out);
		}

		Coral::Bool32 Property_Set(uint64_t id, int32_t property, glm::vec4* in)
		{
			glm::vec4 value = *in;
			if (!IsFinite(value))
			{
				LUX_CONSOLE_LOG_ERROR("A component value must be a finite number");
				return false;
			}
			return Apply(id, property, true, value);
		}

		void Wind_Sample(glm::vec3* position, glm::vec3* velocity)
		{
			Scene* scene = CurrentScene();
			const glm::vec2 wind = scene ? SampleWind(scene->UpdateWind(), { position->x, position->z }) : glm::vec2(0.0f);
			*velocity = { wind.x, 0.0f, wind.y };
		}

		// The water surface above or below a world position.
		Coral::Bool32 Water_GetSurface(glm::vec3* position, float* height, glm::vec3* normal, glm::vec3* flow)
		{
			Scene* scene = CurrentScene();
			const auto sample = scene ? scene->SampleWaterAt({ position->x, position->z }) : std::nullopt;
			*height = sample ? sample->Height : 0.0f;
			*normal = sample ? sample->Normal : glm::vec3(0.0f, 1.0f, 0.0f);
			*flow = sample ? sample->Flow : glm::vec3(0.0f);
			return sample.has_value();
		}

		// -- The UI image's texture (a handle does not fit a float) -------------------------------------

		uint64_t UIImage_GetTexture(uint64_t id)
		{
			const auto* image = ComponentOf<UIImageComponent>(id);
			return image ? static_cast<uint64_t>(image->Texture) : 0;
		}

		// 0 draws the plain colour again.
		Coral::Bool32 UIImage_SetTexture(uint64_t id, uint64_t handle)
		{
			auto* image = ComponentOf<UIImageComponent>(id);
			if (!image || (handle != 0 && (!AssetManager::IsAssetHandleValid(handle) || AssetManager::GetAssetType(handle) != AssetType::Texture)))
				return false;
			image->Texture = handle;
			return true;
		}

		// -- 2D collider points and joints ------------------------------------------------------------

		std::vector<glm::vec2>* PointsOf(uint64_t id, PointList list)
		{
			if (list == PointList::Polygon)
			{
				auto* c = ComponentOf<PolygonCollider2DComponent>(id);
				return c ? &c->Points : nullptr;
			}
			auto* c = ComponentOf<EdgeCollider2DComponent>(id);
			return c ? &c->Points : nullptr;
		}

		int32_t Points_Count(uint64_t id, int32_t list)
		{
			const auto* points = PointsOf(id, static_cast<PointList>(list));
			return points ? static_cast<int32_t>(points->size()) : 0;
		}

		void Points_Get(uint64_t id, int32_t list, int32_t index, glm::vec2* out)
		{
			const auto* points = PointsOf(id, static_cast<PointList>(list));
			*out = points && index >= 0 && index < static_cast<int32_t>(points->size()) ? (*points)[index] : glm::vec2(0.0f);
		}

		Coral::Bool32 Points_Set(uint64_t id, int32_t list, glm::vec2* in, int32_t count)
		{
			const auto kind = static_cast<PointList>(list);
			const int32_t minimum = kind == PointList::Polygon ? 3 : 2;
			const int32_t maximum = kind == PointList::Polygon ? static_cast<int32_t>(PolygonCollider2DComponent::MaxPoints) : 4096;
			auto* points = PointsOf(id, kind);
			if (!points || count < minimum || count > maximum)
				return false;
			for (int32_t i = 0; i < count; i++)
			{
				if (!std::isfinite(in[i].x) || !std::isfinite(in[i].y))
					return false;
			}
			points->assign(in, in + count);
			if (PhysicsScene2D* physics = CurrentScene()->GetPhysicsScene2D())
				physics->RebuildColliders(EntityOf(id));
			return true;
		}

		uint64_t Joint_GetConnected(uint64_t id)
		{
			const auto* joint = ComponentOf<Joint2DComponent>(id);
			return joint ? static_cast<uint64_t>(joint->ConnectedEntity) : 0;
		}

		void Joint_SetConnected(uint64_t id, uint64_t other)
		{
			auto* joint = ComponentOf<Joint2DComponent>(id);
			if (!joint)
				return;
			joint->ConnectedEntity = other;
			if (PhysicsScene2D* physics = CurrentScene()->GetPhysicsScene2D())
				physics->UpdateJoint(EntityOf(id), true);
		}

		// -- Entities, camera, mouse ------------------------------------------------------------------

		uint64_t Entity_Duplicate(uint64_t id)
		{
			Entity entity = EntityOf(id);
			if (!entity)
				return 0;
			Entity copy = CurrentScene()->DuplicateRuntimeEntity(entity);
			return copy ? static_cast<uint64_t>(copy.GetUUID()) : 0;
		}

		uint64_t Camera_GetMain()
		{
			Scene* scene = CurrentScene();
			Entity camera = scene ? scene->GetPrimaryCameraEntity() : Entity{};
			return camera ? static_cast<uint64_t>(camera.GetUUID()) : 0;
		}

		// The camera's view-projection as it draws, and the size of the game's view in pixels.
		bool CameraView(uint64_t id, glm::mat4& viewProjection, glm::vec2& size)
		{
			const auto* camera = ComponentOf<CameraComponent>(id);
			if (!camera)
				return false;
			Scene* scene = CurrentScene();
			size = { static_cast<float>(scene->GetViewportWidth()), static_cast<float>(scene->GetViewportHeight()) };
			if (size.x < 1.0f || size.y < 1.0f)
				return false;
			viewProjection = camera->Camera.GetUnReversedProjectionMatrix() * glm::inverse(scene->GetWorldSpaceTransformMatrix(EntityOf(id)));
			return true;
		}

		Coral::Bool32 Camera_WorldToScreen(uint64_t id, glm::vec3* world, glm::vec3* out)
		{
			*out = glm::vec3(0.0f);
			glm::mat4 viewProjection;
			glm::vec2 size;
			if (!CameraView(id, viewProjection, size))
				return false;
			const glm::vec4 clip = viewProjection * glm::vec4(*world, 1.0f);
			if (std::abs(clip.w) < 1e-6f)
				return false;
			const glm::vec2 ndc = glm::vec2(clip) / clip.w;
			// Screen pixels have their origin at the top left, clip space has +Y up. z is the distance in front.
			const glm::mat4 view = glm::inverse(CurrentScene()->GetWorldSpaceTransformMatrix(EntityOf(id)));
			*out = { (ndc.x * 0.5f + 0.5f) * size.x, (0.5f - ndc.y * 0.5f) * size.y, -(view * glm::vec4(*world, 1.0f)).z };
			return out->z > 0.0f;
		}

		Coral::Bool32 Camera_ScreenToRay(uint64_t id, glm::vec2* screen, glm::vec3* origin, glm::vec3* direction)
		{
			*origin = *direction = glm::vec3(0.0f);
			glm::mat4 viewProjection;
			glm::vec2 size;
			if (!CameraView(id, viewProjection, size))
				return false;
			const glm::vec2 ndc{ screen->x / size.x * 2.0f - 1.0f, 1.0f - screen->y / size.y * 2.0f };
			const glm::mat4 inverse = glm::inverse(viewProjection);
			auto unproject = [&](float depth)
			{
				const glm::vec4 point = inverse * glm::vec4(ndc, depth, 1.0f);
				return glm::vec3(point) / point.w;
			};
			// Two depths inside the clip range of either depth convention, near one first.
			const glm::vec3 a = unproject(0.25f), b = unproject(0.75f);
			*direction = glm::normalize(b - a);
			const glm::mat4 transform = CurrentScene()->GetWorldSpaceTransformMatrix(EntityOf(id));
			const glm::vec3 position(transform[3]);
			const glm::vec3 forward = -glm::normalize(glm::vec3(transform[2]));
			// The ray starts on the plane through the camera, so a perspective ray starts at the camera itself.
			*origin = a - *direction * (glm::dot(a - position, forward) / glm::dot(*direction, forward));
			return true;
		}

		void Input_GetMouseScroll(glm::vec2* out)
		{
			const auto [x, y] = Input::GetMouseScroll();
			*out = { x, y };
		}

		void Input_GetMouseDelta(glm::vec2* out)
		{
			const auto [x, y] = Input::GetMouseDelta();
			*out = { x, y };
		}

		void Input_GetViewMousePosition(glm::vec2* out)
		{
			Scene* scene = CurrentScene();
			*out = scene ? scene->GetViewMousePosition() : glm::vec2(-1.0f);
		}
	}

	void GameplayScriptBindings::Register(Coral::ManagedAssembly& assembly)
	{
#define LUX_ADD_GAMEPLAY_CALL(Name) assembly.AddInternalCall("Lux.InternalCalls", #Name, reinterpret_cast<void*>(&Name))
		LUX_ADD_GAMEPLAY_CALL(Property_Get);
		LUX_ADD_GAMEPLAY_CALL(Property_Set);
		LUX_ADD_GAMEPLAY_CALL(Water_GetSurface);
		LUX_ADD_GAMEPLAY_CALL(Wind_Sample);
		LUX_ADD_GAMEPLAY_CALL(UIImage_GetTexture);
		LUX_ADD_GAMEPLAY_CALL(UIImage_SetTexture);
		LUX_ADD_GAMEPLAY_CALL(Points_Count);
		LUX_ADD_GAMEPLAY_CALL(Points_Get);
		LUX_ADD_GAMEPLAY_CALL(Points_Set);
		LUX_ADD_GAMEPLAY_CALL(Joint_GetConnected);
		LUX_ADD_GAMEPLAY_CALL(Joint_SetConnected);
		LUX_ADD_GAMEPLAY_CALL(Entity_Duplicate);
		LUX_ADD_GAMEPLAY_CALL(Camera_GetMain);
		LUX_ADD_GAMEPLAY_CALL(Camera_WorldToScreen);
		LUX_ADD_GAMEPLAY_CALL(Camera_ScreenToRay);
		LUX_ADD_GAMEPLAY_CALL(Input_GetMouseScroll);
		LUX_ADD_GAMEPLAY_CALL(Input_GetMouseDelta);
		LUX_ADD_GAMEPLAY_CALL(Input_GetViewMousePosition);
#undef LUX_ADD_GAMEPLAY_CALL
	}
}

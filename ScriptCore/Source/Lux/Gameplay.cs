// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

using System;

namespace Lux
{
	// The values of the native enum of the same name, in the same order.
	internal enum Property
	{
		Gravity = 0, Gravity2D,
		ExposureMode, Aperture, ShutterSpeed, ISO, ExposureEV100, ExposureCompensation, Saturation, Contrast, Gamma,
		ColorFilter, Tonemap, WhiteTemperature, WhiteTint, Lift, GradeGamma, Gain,
		FogEnabled, FogDensity, FogHeight, FogHeightFalloff, FogStart, FogMaxDistance, FogColor,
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
		CloudSeed, CloudEllipsoidCount, CloudExtents, CloudSoftness, CloudErosion, CloudNoiseScale, CloudWind, CloudShadowDensity,
		CloudDensityScale, CloudScattering, CloudScatteringStrength, CloudAbsorption, CloudAbsorptionStrength, CloudAnisotropy,
		SkyCloudsWeatherScale, SkyCloudsSeed, SkyCloudsShadowDensity,
		CloudFluid, CloudFluidGrowth, CloudFluidTurbulence,
		WaterShape, WaterSize, WaterRiverWidth, WaterFlowSpeed, WaterColour, WaterClarity, WaterWaveHeight, WaterWaveLength, WaterWaveSpeed, WaterWindDirection, WaterRoughness, WaterShoreFoam, WaterCrestFoam, WaterCaustics, WaterBuoyancy, WaterDensity, WaterDrag,
		SkyAtmosphericSunlight,
		WindEnabled, WindDirection, WindSpeed, WindGustSize, WindGustiness,
		GrassPusherRadius, GrassPusherStrength, GrassPusherLeavesTracks,
			TreeSpecies, TreeSeed, TreeQuality, TreeVisible, TreeAge, TreeCondition,
		CloudLayerFirst = 1000
	}

	// One setting that crosses to native as four floats; a scene-wide one has no entity (0).
	internal static unsafe class Properties
	{
		internal static Vector4 Get(ulong id, Property property)
		{
			Vector4 value = default;
			InternalCalls.Property_Get(id, (int)property, &value);
			return value;
		}

		internal static void Set(ulong id, Property property, Vector4 value) => InternalCalls.Property_Set(id, (int)property, &value);

		internal static float Float(ulong id, Property property) => Get(id, property).X;
		internal static void Set(ulong id, Property property, float value) => Set(id, property, new Vector4(value, 0.0f, 0.0f, 0.0f));
		internal static bool Bool(ulong id, Property property) => Float(id, property) != 0.0f;
		internal static void Set(ulong id, Property property, bool value) => Set(id, property, value ? 1.0f : 0.0f);
		internal static int Int(ulong id, Property property) => (int)Float(id, property);
		internal static Vector2 Vec2(ulong id, Property property) { Vector4 v = Get(id, property); return new Vector2(v.X, v.Y); }
		internal static void Set(ulong id, Property property, Vector2 value) => Set(id, property, new Vector4(value.X, value.Y, 0.0f, 0.0f));
		internal static Vector3 Vec3(ulong id, Property property) { Vector4 v = Get(id, property); return new Vector3(v.X, v.Y, v.Z); }
		internal static void Set(ulong id, Property property, Vector3 value) => Set(id, property, new Vector4(value.X, value.Y, value.Z, 0.0f));
		internal static Color Color3(ulong id, Property property) { Vector4 v = Get(id, property); return new Color(v.X, v.Y, v.Z); }
		internal static Color Color4(ulong id, Property property) { Vector4 v = Get(id, property); return new Color(v.X, v.Y, v.Z, v.W); }
		internal static void SetColor(ulong id, Property property, Color value) => Set(id, property, new Vector4(value.R, value.G, value.B, value.A));
	}

	/// <summary>A line starting at a point, as <see cref="CameraComponent.ScreenPointToRay"/> returns it.</summary>
	public readonly struct Ray
	{
		/// <summary>Where the ray starts, in world space.</summary>
		public readonly Vector3 Origin;
		/// <summary>The unit direction the ray goes.</summary>
		public readonly Vector3 Direction;

		/// <summary>Makes a ray from a start and a direction.</summary>
		public Ray(Vector3 origin, Vector3 direction) { Origin = origin; Direction = direction; }

		/// <summary>The point <paramref name="distance"/> meters along the ray.</summary>
		public Vector3 GetPoint(float distance) => Origin + Direction * distance;
	}

	public unsafe partial class CameraComponent
	{
		/// <summary>The camera the game renders from, or null when the scene has none.</summary>
		public static CameraComponent? Main
		{
			get
			{
				ulong id = InternalCalls.Camera_GetMain();
				return id == 0 ? null : new CameraComponent { Entity = new Entity(id) };
			}
		}

		/// <summary>
		/// The ray under a point of the game view, for picking and aiming. The point is in pixels with the origin at the
		/// top left, as <see cref="Input.ViewMousePosition"/> gives it.
		/// </summary>
		public Ray ScreenPointToRay(Vector2 screenPoint)
		{
			Vector3 origin, direction;
			InternalCalls.Camera_ScreenToRay(Entity.ID, &screenPoint, &origin, &direction);
			return new Ray(origin, direction);
		}

		/// <summary>
		/// Where a world position appears in the game view, in pixels from the top left. Returns false when the position
		/// is behind the camera. It may still lie outside the view.
		/// </summary>
		public bool WorldToScreenPoint(Vector3 world, out Vector2 screenPoint)
		{
			Vector3 result;
			bool visible = InternalCalls.Camera_WorldToScreen(Entity.ID, &world, &result);
			screenPoint = new Vector2(result.X, result.Y);
			return visible;
		}

		/// <summary>Whether the camera clears to <see cref="BackgroundColor"/> instead of drawing the sky.</summary>
		public bool SolidBackground { get => Properties.Bool(Entity.ID, Property.CameraSolidBackground); set => Properties.Set(Entity.ID, Property.CameraSolidBackground, value); }

		/// <summary>The color behind everything when <see cref="SolidBackground"/> is on.</summary>
		public Color BackgroundColor { get => Properties.Color4(Entity.ID, Property.CameraBackgroundColor); set => Properties.SetColor(Entity.ID, Property.CameraBackgroundColor, value); }
	}

	public unsafe partial class Input
	{
		/// <summary>How far the wheel turned this frame, in notches: Y is positive for wheel up, X for wheel right.</summary>
		public static Vector2 MouseScroll { get { Vector2 v; InternalCalls.Input_GetMouseScroll(&v); return v; } }

		/// <summary>How far the cursor moved this frame, in pixels, +Y down. It works with a captured cursor, for mouse look.</summary>
		public static Vector2 MouseDelta { get { Vector2 v; InternalCalls.Input_GetMouseDelta(&v); return v; } }

		/// <summary>
		/// The mouse in the game view's pixels, origin at the top left, the same in the editor and the exported game;
		/// (-1, -1) while it is outside the view.
		/// </summary>
		public static Vector2 ViewMousePosition { get { Vector2 v; InternalCalls.Input_GetViewMousePosition(&v); return v; } }
	}

	public unsafe partial class Entity
	{
		/// <summary>
		/// Makes a copy of this entity and its children, beside it under the same parent. While the scene runs the copy's
		/// bodies and scripts start at once, as for a spawned prefab.
		/// </summary>
		public Entity? Duplicate()
		{
			ulong copy = InternalCalls.Entity_Duplicate(ID);
			return copy == 0 ? null : new Entity(copy);
		}

		/// <summary>Turns the entity so that <see cref="Forward"/> points at <paramref name="target"/>, a world position.</summary>
		public void LookAt(Vector3 target) => LookAt(target, Vector3.Up);

		/// <summary>As <see cref="LookAt(Vector3)"/>, with <paramref name="up"/> as the direction to keep upward.</summary>
		public void LookAt(Vector3 target, Vector3 up)
		{
			Vector3 direction = target - WorldTranslation;
			if (direction.LengthSquared() > 1e-10f)
				WorldRotationQuaternion = Quaternion.LookRotation(direction, up);
		}

		/// <summary>The first component of this type on the entity or below it, or null.</summary>
		public T? GetComponentInChildren<T>() where T : Component, new()
		{
			if (HasComponent<T>())
				return GetComponent<T>();
			foreach (Entity child in Children)
			{
				T? found = child.GetComponentInChildren<T>();
				if (found != null)
					return found;
			}
			return null;
		}

		/// <summary>The first component of this type on the entity or above it, or null.</summary>
		public T? GetComponentInParent<T>() where T : Component, new()
		{
			for (Entity? entity = this; entity != null; entity = entity.Parent)
			{
				if (entity.HasComponent<T>())
					return entity.GetComponent<T>();
			}
			return null;
		}
	}

	public static partial class Physics
	{
		/// <summary>The acceleration every 3D body falls with, in m/s². A change lasts until the scene stops.</summary>
		public static Vector3 Gravity { get => Properties.Vec3(0, Property.Gravity); set => Properties.Set(0, Property.Gravity, value); }
	}

	public static partial class Physics2D
	{
		/// <summary>The acceleration every 2D body falls with, in units/s². A change lasts until the scene stops.</summary>
		public static Vector2 Gravity { get => Properties.Vec2(0, Property.Gravity2D); set => Properties.Set(0, Property.Gravity2D, value); }
	}

	/// <summary>Which motion a 3D body has.</summary>
	public enum RigidBodyType { Static = 0, Dynamic, Kinematic }

	/// <summary>The movements a 3D body is not allowed to make.</summary>
	[Flags]
	public enum LockedAxes
	{
		None = 0, PositionX = 1, PositionY = 2, PositionZ = 4, Position = 7,
		RotationX = 8, RotationY = 16, RotationZ = 32, Rotation = 56
	}

	/// <summary>How a fast 3D body looks for what it hits.</summary>
	public enum CollisionDetection
	{
		/// <summary>Where the body is after each step; fast bodies can pass through thin walls.</summary>
		Discrete = 0,
		/// <summary>Along the whole way the body moved.</summary>
		Continuous
	}

	public partial class RigidBodyComponent
	{
		/// <summary>The body's motion. Making a static body move needs Enable Dynamic Type Change in its inspector.</summary>
		public RigidBodyType BodyType { get => (RigidBodyType)Properties.Int(Entity.ID, Property.BodyType); set => Properties.Set(Entity.ID, Property.BodyType, (float)value); }
		/// <summary>The index of its physics layer, as in Project Settings.</summary>
		public int Layer { get => Properties.Int(Entity.ID, Property.BodyLayer); set => Properties.Set(Entity.ID, Property.BodyLayer, (float)value); }
		/// <summary>How much the body's movement slows by itself.</summary>
		public float LinearDrag { get => Properties.Float(Entity.ID, Property.BodyLinearDrag); set => Properties.Set(Entity.ID, Property.BodyLinearDrag, value); }
		/// <summary>How much the body's spinning slows by itself.</summary>
		public float AngularDrag { get => Properties.Float(Entity.ID, Property.BodyAngularDrag); set => Properties.Set(Entity.ID, Property.BodyAngularDrag, value); }
		/// <summary>Whether gravity pulls the body.</summary>
		public bool UseGravity { get => !Properties.Bool(Entity.ID, Property.BodyGravityDisabled); set => Properties.Set(Entity.ID, Property.BodyGravityDisabled, !value); }
		/// <summary>Whether the body only reports overlaps (<see cref="Entity.OnTriggerBegin"/>) and blocks nothing.</summary>
		public bool IsTrigger { get => Properties.Bool(Entity.ID, Property.BodyTrigger); set => Properties.Set(Entity.ID, Property.BodyTrigger, value); }
		/// <summary>The movements the body is not allowed to make.</summary>
		public LockedAxes LockedAxes { get => (LockedAxes)Properties.Int(Entity.ID, Property.BodyLockedAxes); set => Properties.Set(Entity.ID, Property.BodyLockedAxes, (float)value); }
		/// <summary>The fastest the body can move, in m/s.</summary>
		public float MaxLinearVelocity { get => Properties.Float(Entity.ID, Property.BodyMaxLinearVelocity); set => Properties.Set(Entity.ID, Property.BodyMaxLinearVelocity, value); }
		/// <summary>The fastest the body can spin, in radians per second.</summary>
		public float MaxAngularVelocity { get => Properties.Float(Entity.ID, Property.BodyMaxAngularVelocity); set => Properties.Set(Entity.ID, Property.BodyMaxAngularVelocity, value); }
		/// <summary>How a fast body looks for what it hits.</summary>
		public CollisionDetection CollisionDetection { get => (CollisionDetection)Properties.Int(Entity.ID, Property.BodyCollisionDetection); set => Properties.Set(Entity.ID, Property.BodyCollisionDetection, (float)value); }
	}

	public partial class BoxColliderComponent
	{
		/// <summary>How much the surface resists sliding; 0 is ice.</summary>
		public float Friction { get => Properties.Float(Entity.ID, Property.BoxFriction); set => Properties.Set(Entity.ID, Property.BoxFriction, value); }
		/// <summary>How much it bounces: 0 not at all, 1 loses no speed.</summary>
		public float Restitution { get => Properties.Float(Entity.ID, Property.BoxRestitution); set => Properties.Set(Entity.ID, Property.BoxRestitution, value); }
	}

	public partial class SphereColliderComponent
	{
		/// <summary>How much the surface resists sliding; 0 is ice.</summary>
		public float Friction { get => Properties.Float(Entity.ID, Property.SphereFriction); set => Properties.Set(Entity.ID, Property.SphereFriction, value); }
		/// <summary>How much it bounces: 0 not at all, 1 loses no speed.</summary>
		public float Restitution { get => Properties.Float(Entity.ID, Property.SphereRestitution); set => Properties.Set(Entity.ID, Property.SphereRestitution, value); }
	}

	public partial class CapsuleColliderComponent
	{
		/// <summary>How much the surface resists sliding; 0 is ice.</summary>
		public float Friction { get => Properties.Float(Entity.ID, Property.CapsuleFriction); set => Properties.Set(Entity.ID, Property.CapsuleFriction, value); }
		/// <summary>How much it bounces: 0 not at all, 1 loses no speed.</summary>
		public float Restitution { get => Properties.Float(Entity.ID, Property.CapsuleRestitution); set => Properties.Set(Entity.ID, Property.CapsuleRestitution, value); }
	}

	public partial class MeshColliderComponent
	{
		/// <summary>How much the surface resists sliding; 0 is ice.</summary>
		public float Friction { get => Properties.Float(Entity.ID, Property.MeshColliderFriction); set => Properties.Set(Entity.ID, Property.MeshColliderFriction, value); }
		/// <summary>How much it bounces: 0 not at all, 1 loses no speed.</summary>
		public float Restitution { get => Properties.Float(Entity.ID, Property.MeshColliderRestitution); set => Properties.Set(Entity.ID, Property.MeshColliderRestitution, value); }
	}

	public partial class CharacterControllerComponent
	{
		/// <summary>The steepest ground the character walks up, in degrees.</summary>
		public float SlopeLimit { get => Properties.Float(Entity.ID, Property.CharacterSlopeLimit); set => Properties.Set(Entity.ID, Property.CharacterSlopeLimit, value); }
		/// <summary>The highest step the character climbs, in meters.</summary>
		public float StepOffset { get => Properties.Float(Entity.ID, Property.CharacterStepOffset); set => Properties.Set(Entity.ID, Property.CharacterStepOffset, value); }
	}

	public partial class RigidBody2DComponent
	{
		/// <summary>Whether collisions cannot spin the body.</summary>
		public bool FixedRotation { get => Properties.Bool(Entity.ID, Property.Body2DFixedRotation); set => Properties.Set(Entity.ID, Property.Body2DFixedRotation, value); }
		/// <summary>How much the body's movement slows by itself.</summary>
		public float LinearDrag { get => Properties.Float(Entity.ID, Property.Body2DLinearDrag); set => Properties.Set(Entity.ID, Property.Body2DLinearDrag, value); }
		/// <summary>How much the body's spinning slows by itself.</summary>
		public float AngularDrag { get => Properties.Float(Entity.ID, Property.Body2DAngularDrag); set => Properties.Set(Entity.ID, Property.Body2DAngularDrag, value); }
		/// <summary>Whether a fast body is checked along its whole way, so it cannot pass through thin walls.</summary>
		public bool IsBullet { get => Properties.Bool(Entity.ID, Property.Body2DBullet); set => Properties.Set(Entity.ID, Property.Body2DBullet, value); }
	}

	internal static unsafe class ColliderPoints
	{
		internal static Vector2[] Get(ulong id, int list)
		{
			Vector2[] points = new Vector2[InternalCalls.Points_Count(id, list)];
			for (int i = 0; i < points.Length; i++)
			{
				Vector2 point;
				InternalCalls.Points_Get(id, list, i, &point);
				points[i] = point;
			}
			return points;
		}

		internal static void Set(ulong id, int list, Vector2[] points, string rule)
		{
			fixed (Vector2* data = points)
			{
				if (!InternalCalls.Points_Set(id, list, data, points.Length))
					throw new ArgumentException(rule, nameof(points));
			}
		}
	}

	/// <summary>A convex 2D collider with up to eight corners.</summary>
	public class PolygonCollider2DComponent : Component
	{
		/// <summary>The corners, 3 to 8, around the entity's position. Set the whole array; editing the one returned changes nothing.</summary>
		public Vector2[] Points { get => ColliderPoints.Get(Entity.ID, 0); set => ColliderPoints.Set(Entity.ID, 0, value, "A polygon collider takes 3 to 8 finite points."); }
		/// <summary>Moves the shape away from the entity's position.</summary>
		public Vector2 Offset { get => Properties.Vec2(Entity.ID, Property.PolygonOffset); set => Properties.Set(Entity.ID, Property.PolygonOffset, value); }
		/// <summary>Mass per square unit.</summary>
		public float Density { get => Properties.Float(Entity.ID, Property.PolygonDensity); set => Properties.Set(Entity.ID, Property.PolygonDensity, value); }
		/// <summary>How much the surface resists sliding.</summary>
		public float Friction { get => Properties.Float(Entity.ID, Property.PolygonFriction); set => Properties.Set(Entity.ID, Property.PolygonFriction, value); }
		/// <summary>How much it bounces, from 0 to 1.</summary>
		public float Restitution { get => Properties.Float(Entity.ID, Property.PolygonRestitution); set => Properties.Set(Entity.ID, Property.PolygonRestitution, value); }
		/// <summary>Whether the shape reports contacts and blocks nothing.</summary>
		public bool IsTrigger { get => Properties.Bool(Entity.ID, Property.PolygonTrigger); set => Properties.Set(Entity.ID, Property.PolygonTrigger, value); }
	}

	/// <summary>The long axis of a 2D capsule.</summary>
	public enum CapsuleDirection2D { Vertical = 0, Horizontal }

	/// <summary>A 2D capsule collider: a box with rounded ends.</summary>
	public class CapsuleCollider2DComponent : Component
	{
		/// <summary>Moves the shape away from the entity's position.</summary>
		public Vector2 Offset { get => Properties.Vec2(Entity.ID, Property.CapsuleOffset2D); set => Properties.Set(Entity.ID, Property.CapsuleOffset2D, value); }
		/// <summary>The radius of the rounded ends.</summary>
		public float Radius { get => Properties.Float(Entity.ID, Property.CapsuleRadius2D); set => Properties.Set(Entity.ID, Property.CapsuleRadius2D, value); }
		/// <summary>The length from tip to tip.</summary>
		public float Height { get => Properties.Float(Entity.ID, Property.CapsuleHeight2D); set => Properties.Set(Entity.ID, Property.CapsuleHeight2D, value); }
		/// <summary>Which way the capsule is long.</summary>
		public CapsuleDirection2D Direction { get => (CapsuleDirection2D)Properties.Int(Entity.ID, Property.CapsuleDirection2D); set => Properties.Set(Entity.ID, Property.CapsuleDirection2D, (float)value); }
		/// <summary>Mass per square unit.</summary>
		public float Density { get => Properties.Float(Entity.ID, Property.CapsuleDensity2D); set => Properties.Set(Entity.ID, Property.CapsuleDensity2D, value); }
		/// <summary>How much the surface resists sliding.</summary>
		public float Friction { get => Properties.Float(Entity.ID, Property.CapsuleFriction2D); set => Properties.Set(Entity.ID, Property.CapsuleFriction2D, value); }
		/// <summary>How much it bounces, from 0 to 1.</summary>
		public float Restitution { get => Properties.Float(Entity.ID, Property.CapsuleRestitution2D); set => Properties.Set(Entity.ID, Property.CapsuleRestitution2D, value); }
		/// <summary>Whether the shape reports contacts and blocks nothing.</summary>
		public bool IsTrigger { get => Properties.Bool(Entity.ID, Property.CapsuleTrigger2D); set => Properties.Set(Entity.ID, Property.CapsuleTrigger2D, value); }
	}

	/// <summary>A 2D collider made of a line through points, for ground and walls.</summary>
	public class EdgeCollider2DComponent : Component
	{
		/// <summary>The points of the line, at least two. Set the whole array; editing the one returned changes nothing.</summary>
		public Vector2[] Points { get => ColliderPoints.Get(Entity.ID, 1); set => ColliderPoints.Set(Entity.ID, 1, value, "An edge collider takes at least 2 finite points."); }
		/// <summary>Whether the last point joins the first.</summary>
		public bool Loop { get => Properties.Bool(Entity.ID, Property.EdgeLoop); set => Properties.Set(Entity.ID, Property.EdgeLoop, value); }
		/// <summary>Moves the line away from the entity's position.</summary>
		public Vector2 Offset { get => Properties.Vec2(Entity.ID, Property.EdgeOffset); set => Properties.Set(Entity.ID, Property.EdgeOffset, value); }
		/// <summary>How much the surface resists sliding.</summary>
		public float Friction { get => Properties.Float(Entity.ID, Property.EdgeFriction); set => Properties.Set(Entity.ID, Property.EdgeFriction, value); }
		/// <summary>How much it bounces, from 0 to 1.</summary>
		public float Restitution { get => Properties.Float(Entity.ID, Property.EdgeRestitution); set => Properties.Set(Entity.ID, Property.EdgeRestitution, value); }
		/// <summary>Whether the line reports contacts and blocks nothing.</summary>
		public bool IsTrigger { get => Properties.Bool(Entity.ID, Property.EdgeTrigger); set => Properties.Set(Entity.ID, Property.EdgeTrigger, value); }
	}

	/// <summary>How a 2D joint holds two bodies.</summary>
	public enum Joint2DType
	{
		/// <summary>Keeps the anchors a length apart, rigidly or as a spring.</summary>
		Distance = 0,
		/// <summary>A hinge.</summary>
		Revolute,
		/// <summary>A slider along one axis.</summary>
		Prismatic,
		/// <summary>Holds the bodies as one.</summary>
		Weld
	}

	/// <summary>Joins this entity's 2D body to another one, or to a fixed point of the world.</summary>
	public unsafe class Joint2DComponent : Component
	{
		/// <summary>The kind of joint. Changing it makes the joint again from where the bodies are now.</summary>
		public Joint2DType Type { get => (Joint2DType)Properties.Int(Entity.ID, Property.JointType); set => Properties.Set(Entity.ID, Property.JointType, (float)value); }

		/// <summary>The entity joined to, which needs a 2D body; null is the world.</summary>
		public Entity? ConnectedEntity
		{
			get { ulong id = InternalCalls.Joint_GetConnected(Entity.ID); return id == 0 ? null : new Entity(id); }
			set => InternalCalls.Joint_SetConnected(Entity.ID, value?.ID ?? 0);
		}

		/// <summary>Where the joint holds this body, relative to it.</summary>
		public Vector2 Anchor { get => Properties.Vec2(Entity.ID, Property.JointAnchor); set => Properties.Set(Entity.ID, Property.JointAnchor, value); }
		/// <summary>Where it holds the other body, relative to that one (a world position without one).</summary>
		public Vector2 ConnectedAnchor { get => Properties.Vec2(Entity.ID, Property.JointConnectedAnchor); set => Properties.Set(Entity.ID, Property.JointConnectedAnchor, value); }
		/// <summary>Whether a distance joint keeps the length the anchors had when it was made.</summary>
		public bool AutoLength { get => Properties.Bool(Entity.ID, Property.JointAutoLength); set => Properties.Set(Entity.ID, Property.JointAutoLength, value); }
		/// <summary>A distance joint's length, when <see cref="AutoLength"/> is off.</summary>
		public float Length { get => Properties.Float(Entity.ID, Property.JointLength); set => Properties.Set(Entity.ID, Property.JointLength, value); }
		/// <summary>The spring stiffness of a distance or weld joint; 0 is rigid.</summary>
		public float Stiffness { get => Properties.Float(Entity.ID, Property.JointStiffness); set => Properties.Set(Entity.ID, Property.JointStiffness, value); }
		/// <summary>How quickly that spring stops swinging.</summary>
		public float Damping { get => Properties.Float(Entity.ID, Property.JointDamping); set => Properties.Set(Entity.ID, Property.JointDamping, value); }
		/// <summary>Whether a hinge or slider stops at its limits.</summary>
		public bool LimitEnabled { get => Properties.Bool(Entity.ID, Property.JointLimitEnabled); set => Properties.Set(Entity.ID, Property.JointLimitEnabled, value); }
		/// <summary>The lower limit: degrees for a hinge, units for a slider.</summary>
		public float LowerLimit { get => Properties.Float(Entity.ID, Property.JointLowerLimit); set => Properties.Set(Entity.ID, Property.JointLowerLimit, value); }
		/// <summary>The upper limit: degrees for a hinge, units for a slider.</summary>
		public float UpperLimit { get => Properties.Float(Entity.ID, Property.JointUpperLimit); set => Properties.Set(Entity.ID, Property.JointUpperLimit, value); }
		/// <summary>Whether a hinge or slider drives itself.</summary>
		public bool MotorEnabled { get => Properties.Bool(Entity.ID, Property.JointMotorEnabled); set => Properties.Set(Entity.ID, Property.JointMotorEnabled, value); }
		/// <summary>The motor's speed: degrees per second for a hinge, units per second for a slider.</summary>
		public float MotorSpeed { get => Properties.Float(Entity.ID, Property.JointMotorSpeed); set => Properties.Set(Entity.ID, Property.JointMotorSpeed, value); }
		/// <summary>The most force (torque for a hinge) the motor uses.</summary>
		public float MaxMotorForce { get => Properties.Float(Entity.ID, Property.JointMaxMotorForce); set => Properties.Set(Entity.ID, Property.JointMaxMotorForce, value); }
	}

	public partial class UICanvasComponent
	{
		/// <summary>Canvases with a higher number are drawn over lower ones.</summary>
		public int SortOrder { get => Properties.Int(Entity.ID, Property.CanvasSortOrder); set => Properties.Set(Entity.ID, Property.CanvasSortOrder, (float)value); }
		/// <summary>When scaling with the screen: 0 follows its width, 1 its height.</summary>
		public float Match { get => Properties.Float(Entity.ID, Property.CanvasMatch); set => Properties.Set(Entity.ID, Property.CanvasMatch, value); }
		/// <summary>The fixed scale of a canvas that does not scale with the screen.</summary>
		public float ScaleFactor { get => Properties.Float(Entity.ID, Property.CanvasScaleFactor); set => Properties.Set(Entity.ID, Property.CanvasScaleFactor, value); }
	}

	public unsafe partial class UIImageComponent
	{
		/// <summary>The picture, or null for a plain rectangle of <see cref="Color"/>.</summary>
		public Texture2D? Texture
		{
			get { ulong handle = InternalCalls.UIImage_GetTexture(Entity.ID); return handle == 0 ? null : new Texture2D(handle); }
			set
			{
				if (!InternalCalls.UIImage_SetTexture(Entity.ID, value?.Handle ?? 0))
					throw new ArgumentException("Not a texture asset.", nameof(value));
			}
		}

		/// <summary>Whether the picture keeps hard pixel edges.</summary>
		public bool PointFilter { get => Properties.Bool(Entity.ID, Property.ImagePointFilter); set => Properties.Set(Entity.ID, Property.ImagePointFilter, value); }
		/// <summary>The borders of a nine-slice picture in texture pixels: left, bottom, right, top.</summary>
		public Vector4 SliceBorder { get => Properties.Get(Entity.ID, Property.ImageSliceBorder); set => Properties.Set(Entity.ID, Property.ImageSliceBorder, value); }
		/// <summary>The size of those borders on screen.</summary>
		public float SliceScale { get => Properties.Float(Entity.ID, Property.ImageSliceScale); set => Properties.Set(Entity.ID, Property.ImageSliceScale, value); }
	}

	/// <summary>Where UI text sits across its element.</summary>
	public enum HorizontalAlignment { Left = 0, Center, Right }

	/// <summary>Where UI text sits from the top to the bottom of its element.</summary>
	public enum VerticalAlignment { Top = 0, Middle, Bottom }

	public partial class UITextComponent
	{
		/// <summary>Where the text sits across the element.</summary>
		public HorizontalAlignment HorizontalAlignment { get => (HorizontalAlignment)Properties.Int(Entity.ID, Property.UITextAlignHorizontal); set => Properties.Set(Entity.ID, Property.UITextAlignHorizontal, (float)value); }
		/// <summary>Where the text sits from top to bottom.</summary>
		public VerticalAlignment VerticalAlignment { get => (VerticalAlignment)Properties.Int(Entity.ID, Property.UITextAlignVertical); set => Properties.Set(Entity.ID, Property.UITextAlignVertical, (float)value); }
		/// <summary>Whether long lines break at the element's edge.</summary>
		public bool Wrap { get => Properties.Bool(Entity.ID, Property.UITextWrap); set => Properties.Set(Entity.ID, Property.UITextWrap, value); }
		/// <summary>Extra space between lines.</summary>
		public float LineSpacing { get => Properties.Float(Entity.ID, Property.UITextLineSpacing); set => Properties.Set(Entity.ID, Property.UITextLineSpacing, value); }
	}

	public partial class UIWidgetComponent
	{
		/// <summary>The most characters a text input takes.</summary>
		public int MaxLength { get => Properties.Int(Entity.ID, Property.WidgetMaxLength); set => Properties.Set(Entity.ID, Property.WidgetMaxLength, (float)value); }
	}

	public partial class TextComponent
	{
		/// <summary>Whether the text is drawn on the screen instead of in the world.</summary>
		public bool ScreenSpace { get => Properties.Bool(Entity.ID, Property.TextScreenSpace); set => Properties.Set(Entity.ID, Property.TextScreenSpace, value); }
		/// <summary>Whether a shadow is drawn behind the text.</summary>
		public bool DropShadow { get => Properties.Bool(Entity.ID, Property.TextDropShadow); set => Properties.Set(Entity.ID, Property.TextDropShadow, value); }
		/// <summary>How far that shadow is from the text.</summary>
		public float ShadowDistance { get => Properties.Float(Entity.ID, Property.TextShadowDistance); set => Properties.Set(Entity.ID, Property.TextShadowDistance, value); }
		/// <summary>The color of that shadow.</summary>
		public Color ShadowColor { get => Properties.Color4(Entity.ID, Property.TextShadowColor); set => Properties.SetColor(Entity.ID, Property.TextShadowColor, value); }
	}

	public partial class StaticMeshComponent
	{
		/// <summary>Whether the mesh is drawn.</summary>
		public bool Visible { get => Properties.Bool(Entity.ID, Property.MeshVisible); set => Properties.Set(Entity.ID, Property.MeshVisible, value); }
	}

	public partial class SkyLightComponent
	{
		/// <summary>Whether the sky is made by the engine instead of coming from an environment map.</summary>
		public bool DynamicSky { get => Properties.Bool(Entity.ID, Property.SkyDynamic); set => Properties.Set(Entity.ID, Property.SkyDynamic, value); }
		/// <summary>Whether the dynamic sky's atmosphere dims and colours the sunlight of the directional light.</summary>
		public bool AtmosphericSunlight { get => Properties.Bool(Entity.ID, Property.SkyAtmosphericSunlight); set => Properties.Set(Entity.ID, Property.SkyAtmosphericSunlight, value); }
		/// <summary>Whether the dynamic sky's sun follows the scene's directional light.</summary>
		public bool SunFollowsLight { get => Properties.Bool(Entity.ID, Property.SkyFollowsSun); set => Properties.Set(Entity.ID, Property.SkyFollowsSun, value); }
		/// <summary>The dynamic sky: turbidity (haze), then the sun's azimuth and inclination when it does not follow a light.</summary>
		public Vector3 SkyParameters { get => Properties.Vec3(Entity.ID, Property.SkyParameters); set => Properties.Set(Entity.ID, Property.SkyParameters, value); }
		/// <summary>How blurred the sky behind the scene is.</summary>
		public float Blur { get => Properties.Float(Entity.ID, Property.SkyLod); set => Properties.Set(Entity.ID, Property.SkyLod, value); }
	}

	/// <summary>How the scene's exposure is decided.</summary>
	public enum ExposureMode
	{
		/// <summary>The camera's exposure is used as it is.</summary>
		Manual = 0,
		/// <summary><see cref="PostProcess.EV100"/> sets it.</summary>
		ManualEV,
		/// <summary>Computed from aperture, shutter speed and ISO.</summary>
		Camera,
		/// <summary>Follows the brightness of the picture.</summary>
		Automatic
	}

	/// <summary>The curve that turns the scene's light into the screen's colors.</summary>
	public enum Tonemapper { ACES = 0, AgX, None }

	/// <summary>The running scene's exposure and color grading. A change lasts until the scene is left.</summary>
	public static class PostProcess
	{
		/// <summary>How exposure is decided.</summary>
		public static ExposureMode Exposure { get => (ExposureMode)Properties.Int(0, Property.ExposureMode); set => Properties.Set(0, Property.ExposureMode, (float)value); }
		/// <summary>The aperture in f-stops, for <see cref="ExposureMode.Camera"/>.</summary>
		public static float Aperture { get => Properties.Float(0, Property.Aperture); set => Properties.Set(0, Property.Aperture, value); }
		/// <summary>The shutter speed in seconds, for <see cref="ExposureMode.Camera"/>.</summary>
		public static float ShutterSpeed { get => Properties.Float(0, Property.ShutterSpeed); set => Properties.Set(0, Property.ShutterSpeed, value); }
		/// <summary>The sensitivity, for <see cref="ExposureMode.Camera"/>.</summary>
		public static float ISO { get => Properties.Float(0, Property.ISO); set => Properties.Set(0, Property.ISO, value); }
		/// <summary>The exposure value, for <see cref="ExposureMode.ManualEV"/>.</summary>
		public static float EV100 { get => Properties.Float(0, Property.ExposureEV100); set => Properties.Set(0, Property.ExposureEV100, value); }
		/// <summary>Stops added in every mode but Manual; positive is brighter.</summary>
		public static float ExposureCompensation { get => Properties.Float(0, Property.ExposureCompensation); set => Properties.Set(0, Property.ExposureCompensation, value); }
		/// <summary>0 is gray, 1 unchanged.</summary>
		public static float Saturation { get => Properties.Float(0, Property.Saturation); set => Properties.Set(0, Property.Saturation, value); }
		/// <summary>1 is unchanged.</summary>
		public static float Contrast { get => Properties.Float(0, Property.Contrast); set => Properties.Set(0, Property.Contrast, value); }
		/// <summary>The display gamma, 2.2 by default.</summary>
		public static float Gamma { get => Properties.Float(0, Property.Gamma); set => Properties.Set(0, Property.Gamma, value); }
		/// <summary>A color the picture is multiplied by.</summary>
		public static Color ColorFilter { get => Properties.Color3(0, Property.ColorFilter); set => Properties.SetColor(0, Property.ColorFilter, value); }
		/// <summary>The tone curve.</summary>
		public static Tonemapper Tonemapper { get => (Tonemapper)Properties.Int(0, Property.Tonemap); set => Properties.Set(0, Property.Tonemap, (float)value); }
		/// <summary>From -1 (cool) to 1 (warm).</summary>
		public static float Temperature { get => Properties.Float(0, Property.WhiteTemperature); set => Properties.Set(0, Property.WhiteTemperature, value); }
		/// <summary>From -1 (magenta) to 1 (green).</summary>
		public static float Tint { get => Properties.Float(0, Property.WhiteTint); set => Properties.Set(0, Property.WhiteTint, value); }
		/// <summary>Added to the shadows, per channel; 0 is unchanged.</summary>
		public static Vector3 Lift { get => Properties.Vec3(0, Property.Lift); set => Properties.Set(0, Property.Lift, value); }
		/// <summary>The power of the midtones, per channel; 1 is unchanged.</summary>
		public static Vector3 MidtoneGamma { get => Properties.Vec3(0, Property.GradeGamma); set => Properties.Set(0, Property.GradeGamma, value); }
		/// <summary>Multiplies the highlights, per channel; 1 is unchanged.</summary>
		public static Vector3 Gain { get => Properties.Vec3(0, Property.Gain); set => Properties.Set(0, Property.Gain, value); }
	}

	/// <summary>The running scene's height fog. A change lasts until the scene is left.</summary>
	public static class Fog
	{
		/// <summary>Whether there is fog.</summary>
		public static bool Enabled { get => Properties.Bool(0, Property.FogEnabled); set => Properties.Set(0, Property.FogEnabled, value); }
		/// <summary>How thick the fog is at <see cref="Height"/>, per meter.</summary>
		public static float Density { get => Properties.Float(0, Property.FogDensity); set => Properties.Set(0, Property.FogDensity, value); }
		/// <summary>The height the density is given at.</summary>
		public static float Height { get => Properties.Float(0, Property.FogHeight); set => Properties.Set(0, Property.FogHeight, value); }
		/// <summary>How fast the fog thins going up; 0 is the same everywhere.</summary>
		public static float HeightFalloff { get => Properties.Float(0, Property.FogHeightFalloff); set => Properties.Set(0, Property.FogHeightFalloff, value); }
		/// <summary>The distance from the camera where the fog begins.</summary>
		public static float StartDistance { get => Properties.Float(0, Property.FogStart); set => Properties.Set(0, Property.FogStart, value); }
		/// <summary>The distance past which it grows no thicker.</summary>
		public static float MaxDistance { get => Properties.Float(0, Property.FogMaxDistance); set => Properties.Set(0, Property.FogMaxDistance, value); }
		/// <summary>The color of the fog.</summary>
		public static Color Color { get => Properties.Color3(0, Property.FogColor); set => Properties.SetColor(0, Property.FogColor, value); }
	}
}

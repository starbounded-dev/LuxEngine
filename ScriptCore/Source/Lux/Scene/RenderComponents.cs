// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

using System;

namespace Lux
{
	// The values of the native LightKind / LightField enums.
	internal enum LightKind { Directional = 0, Point = 1, Spot = 2, Area = 3, Sky = 4 }
	internal enum LightField
	{
		Intensity = 0, Range, Angle, ColorTemperature, ShadowAmount, Width, Height, Radius, Length, Rotation,
		CastShadows = 10, SoftShadows, UseColorTemperature, TwoSided,
		LightSize, ShadowDistance, Falloff, AngleAttenuation
	}

	/// <summary>
	/// The base of the lights that shine from an entity: <see cref="DirectionalLightComponent"/>,
	/// <see cref="PointLightComponent"/>, <see cref="SpotLightComponent"/> and <see cref="AreaLightComponent"/>.
	/// <see cref="Component.Enabled"/> switches a light off without losing its settings.
	/// </summary>
	public abstract unsafe class LightComponent : Component
	{
		private protected abstract LightKind Kind { get; }

		private protected float GetFloat(LightField field) => InternalCalls.Light_GetScalar(Entity.ID, (int)Kind, (int)field);
		private protected void SetFloat(LightField field, float value) => InternalCalls.Light_SetScalar(Entity.ID, (int)Kind, (int)field, value);
		private protected bool GetFlag(LightField field) => InternalCalls.Light_GetScalar(Entity.ID, (int)Kind, (int)field) != 0.0f;
		private protected void SetFlag(LightField field, bool value) => InternalCalls.Light_SetScalar(Entity.ID, (int)Kind, (int)field, value ? 1.0f : 0.0f);

		/// <summary>The color of the light. Components are limited to 0 or more; alpha is ignored.</summary>
		public Color Color
		{
			get { Vector3 c; InternalCalls.Light_GetColor(Entity.ID, (int)Kind, &c); return new Color(c.X, c.Y, c.Z); }
			set { Vector3 c = new Vector3(value.R, value.G, value.B); InternalCalls.Light_SetColor(Entity.ID, (int)Kind, &c); }
		}

		/// <summary>How bright the light is, in the unit chosen in the inspector. Negative values become 0.</summary>
		public float Intensity { get => GetFloat(LightField.Intensity); set => SetFloat(LightField.Intensity, value); }

		/// <summary>Whether the light casts shadows.</summary>
		public bool CastShadows { get => GetFlag(LightField.CastShadows); set => SetFlag(LightField.CastShadows, value); }

		/// <summary>Whether its shadows have soft edges.</summary>
		public bool SoftShadows { get => GetFlag(LightField.SoftShadows); set => SetFlag(LightField.SoftShadows, value); }

		/// <summary>Whether <see cref="ColorTemperature"/> replaces <see cref="Color"/> as the light's tint.</summary>
		public bool UseColorTemperature { get => GetFlag(LightField.UseColorTemperature); set => SetFlag(LightField.UseColorTemperature, value); }

		/// <summary>The tint of the light as a black-body temperature in Kelvin, when <see cref="UseColorTemperature"/> is on.</summary>
		public float ColorTemperature { get => GetFloat(LightField.ColorTemperature); set => SetFloat(LightField.ColorTemperature, value); }
	}

	/// <summary>A light like the sun: parallel rays from the direction the entity faces.</summary>
	public sealed class DirectionalLightComponent : LightComponent
	{
		private protected override LightKind Kind => LightKind.Directional;

		/// <summary>The angular size of the sun, which widens soft shadow edges.</summary>
		public float LightSize { get => GetFloat(LightField.LightSize); set => SetFloat(LightField.LightSize, value); }

		/// <summary>How far from the camera shadows are drawn, in meters; 0 uses the renderer's setting.</summary>
		public float ShadowDistance { get => GetFloat(LightField.ShadowDistance); set => SetFloat(LightField.ShadowDistance, value); }

		/// <summary>How dark the shadows are, from 0 (none) to 1.</summary>
		public float ShadowAmount { get => GetFloat(LightField.ShadowAmount); set => SetFloat(LightField.ShadowAmount, value); }
	}

	/// <summary>A light that shines in every direction from a point.</summary>
	public sealed class PointLightComponent : LightComponent
	{
		private protected override LightKind Kind => LightKind.Point;

		/// <summary>The size of the source, which widens soft shadow edges.</summary>
		public float LightSize { get => GetFloat(LightField.LightSize); set => SetFloat(LightField.LightSize, value); }

		/// <summary>How sharply the light fades towards the edge of its range.</summary>
		public float Falloff { get => GetFloat(LightField.Falloff); set => SetFloat(LightField.Falloff, value); }

		/// <summary>The distance in meters where the light has faded to nothing.</summary>
		public float Range { get => GetFloat(LightField.Range); set => SetFloat(LightField.Range, value); }
	}

	/// <summary>A cone of light.</summary>
	public sealed class SpotLightComponent : LightComponent
	{
		private protected override LightKind Kind => LightKind.Spot;

		/// <summary>How far from the camera its shadows are drawn, in meters; 0 uses the renderer's setting.</summary>
		public float ShadowDistance { get => GetFloat(LightField.ShadowDistance); set => SetFloat(LightField.ShadowDistance, value); }

		/// <summary>How sharply the light fades towards the edge of its range.</summary>
		public float Falloff { get => GetFloat(LightField.Falloff); set => SetFloat(LightField.Falloff, value); }

		/// <summary>How sharply the light fades towards the edge of its cone.</summary>
		public float AngleAttenuation { get => GetFloat(LightField.AngleAttenuation); set => SetFloat(LightField.AngleAttenuation, value); }

		/// <summary>The distance in meters where the light has faded to nothing.</summary>
		public float Range { get => GetFloat(LightField.Range); set => SetFloat(LightField.Range, value); }

		/// <summary>The width of the cone in degrees.</summary>
		public float Angle { get => GetFloat(LightField.Angle); set => SetFloat(LightField.Angle, value); }
	}

	/// <summary>A light with a surface: a rectangle, disk, sphere or tube, set in the inspector.</summary>
	public sealed class AreaLightComponent : LightComponent
	{
		private protected override LightKind Kind => LightKind.Area;

		/// <summary>The width of a rectangle light, in meters.</summary>
		public float Width { get => GetFloat(LightField.Width); set => SetFloat(LightField.Width, value); }

		/// <summary>The height of a rectangle light, in meters.</summary>
		public float Height { get => GetFloat(LightField.Height); set => SetFloat(LightField.Height, value); }

		/// <summary>The radius of a disk, sphere or tube light, in meters.</summary>
		public float Radius { get => GetFloat(LightField.Radius); set => SetFloat(LightField.Radius, value); }

		/// <summary>The length of a tube light, in meters.</summary>
		public float Length { get => GetFloat(LightField.Length); set => SetFloat(LightField.Length, value); }

		/// <summary>Whether a rectangle or disk light shines from both faces.</summary>
		public bool TwoSided { get => GetFlag(LightField.TwoSided); set => SetFlag(LightField.TwoSided, value); }

		/// <summary>The distance in meters from the light's center where its influence has faded to nothing.</summary>
		public float Range { get => GetFloat(LightField.Range); set => SetFloat(LightField.Range, value); }
	}

	/// <summary>The light and reflections from the sky, the environment the scene sits in.</summary>
	public unsafe sealed partial class SkyLightComponent : Component
	{
		/// <summary>How bright the sky light is. Negative values become 0.</summary>
		public float Intensity
		{
			get => InternalCalls.Light_GetScalar(Entity.ID, (int)LightKind.Sky, (int)LightField.Intensity);
			set => InternalCalls.Light_SetScalar(Entity.ID, (int)LightKind.Sky, (int)LightField.Intensity, value);
		}

		/// <summary>Turns the sky, and the light it gives, about the vertical axis, in degrees.</summary>
		public float Rotation
		{
			get => InternalCalls.Light_GetScalar(Entity.ID, (int)LightKind.Sky, (int)LightField.Rotation);
			set => InternalCalls.Light_SetScalar(Entity.ID, (int)LightKind.Sky, (int)LightField.Rotation, value);
		}
	}

	/// <summary>The scalar values of a material that <see cref="StaticMeshComponent.GetMaterialValue"/> reads and writes.</summary>
	public enum MaterialValue
	{
		/// <summary>How metal the surface is, 0 to 1.</summary>
		Metalness = 1,
		/// <summary>How rough the surface is, 0 (mirror) to 1.</summary>
		Roughness = 2,
		/// <summary>How much the surface glows, 0 or more.</summary>
		Emission = 3,
		/// <summary>The opacity of a transparent material, 0 (invisible) to 1.</summary>
		Transparency = 4
	}

	/// <summary>
	/// A mesh drawn at the entity. A mesh can have several material slots, one per material of the model; a script
	/// can swap the mesh, assign a material to a slot, or change a slot's values for this entity alone.
	/// <see cref="Component.Enabled"/> shows or hides the mesh.
	/// </summary>
	public unsafe sealed partial class StaticMeshComponent : Component
	{
		/// <summary>The mesh asset, or null when none is set. Assigning one that is not a static mesh does nothing.</summary>
		public StaticMesh? StaticMesh
		{
			get { ulong handle = InternalCalls.StaticMesh_GetMesh(Entity.ID); return handle != 0 ? new StaticMesh(handle) : null; }
			set => InternalCalls.StaticMesh_SetMesh(Entity.ID, value != null ? value.Handle : 0);
		}

		/// <summary>The number of material slots the mesh has; 0 without a mesh.</summary>
		public int MaterialCount => InternalCalls.StaticMesh_GetMaterialCount(Entity.ID);

		/// <summary>The material a slot draws with: this entity's own, or the mesh's. Null for a slot the mesh does not have.</summary>
		/// <param name="slot">The slot, 0 to <see cref="MaterialCount"/> - 1.</param>
		public Material? GetMaterial(int slot)
		{
			ulong handle = InternalCalls.StaticMesh_GetMaterial(Entity.ID, slot);
			return handle != 0 ? new Material(handle) : null;
		}

		/// <summary>Makes a slot draw with a material, for this entity only. Null goes back to the mesh's own material.</summary>
		/// <param name="slot">The slot, 0 to <see cref="MaterialCount"/> - 1.</param>
		/// <param name="material">The material asset.</param>
		/// <exception cref="ArgumentException">The slot does not exist or the asset is not a material.</exception>
		public void SetMaterial(int slot, Material? material)
		{
			if (!InternalCalls.StaticMesh_SetMaterial(Entity.ID, slot, material != null ? material.Handle : 0))
				throw new ArgumentException("The slot does not exist or the asset is not a material.");
		}

		/// <summary>The color of a slot's material.</summary>
		/// <param name="slot">The slot, 0 to <see cref="MaterialCount"/> - 1.</param>
		/// <exception cref="ArgumentException">The slot has no material.</exception>
		public Color GetMaterialColor(int slot)
		{
			Vector4 value;
			if (!InternalCalls.StaticMesh_GetMaterialValue(Entity.ID, slot, 0, &value))
				throw new ArgumentException("The slot has no material.");
			return new Color(value.X, value.Y, value.Z);
		}

		/// <summary>
		/// Changes the color of a slot's material for this entity alone. The first change gives the entity its own copy of
		/// the material, so other entities that share the material keep theirs.
		/// </summary>
		/// <param name="slot">The slot, 0 to <see cref="MaterialCount"/> - 1.</param>
		/// <param name="color">The new color; alpha is ignored.</param>
		/// <exception cref="ArgumentException">The slot has no material.</exception>
		public void SetMaterialColor(int slot, Color color)
		{
			Vector4 value = new Vector4(color.R, color.G, color.B, 1.0f);
			if (!InternalCalls.StaticMesh_SetMaterialValue(Entity.ID, slot, 0, &value))
				throw new ArgumentException("The slot has no material.");
		}

		/// <summary>A scalar value of a slot's material.</summary>
		/// <param name="slot">The slot, 0 to <see cref="MaterialCount"/> - 1.</param>
		/// <param name="which">Which value to read.</param>
		/// <exception cref="ArgumentException">The slot has no material.</exception>
		public float GetMaterialValue(int slot, MaterialValue which)
		{
			Vector4 value;
			if (!InternalCalls.StaticMesh_GetMaterialValue(Entity.ID, slot, (int)which, &value))
				throw new ArgumentException("The slot has no material.");
			return value.X;
		}

		/// <summary>
		/// Changes a scalar value of a slot's material for this entity alone, like <see cref="SetMaterialColor"/>.
		/// Values are limited to their range.
		/// </summary>
		/// <param name="slot">The slot, 0 to <see cref="MaterialCount"/> - 1.</param>
		/// <param name="which">Which value to change.</param>
		/// <param name="value">The new value.</param>
		/// <exception cref="ArgumentException">The slot has no material.</exception>
		public void SetMaterialValue(int slot, MaterialValue which, float value)
		{
			Vector4 packed = new Vector4(value);
			if (!InternalCalls.StaticMesh_SetMaterialValue(Entity.ID, slot, (int)which, &packed))
				throw new ArgumentException("The slot has no material.");
		}
	}

	/// <summary>
	/// The scene's music director as authored in the inspector: what plays when the game starts. During the game, drive
	/// the music with <see cref="Music"/>.
	/// </summary>
	public unsafe sealed class MusicDirectorComponent : Component
	{
		/// <summary>Whether the music starts when the game does.</summary>
		public bool PlayOnAwake
		{
			get => InternalCalls.MusicDirector_GetScalar(Entity.ID, 0) != 0.0f;
			set => InternalCalls.MusicDirector_SetScalar(Entity.ID, 0, value ? 1.0f : 0.0f);
		}

		/// <summary>The music's Intensity at the start, 0 to 1.</summary>
		public float Intensity
		{
			get => InternalCalls.MusicDirector_GetScalar(Entity.ID, 1);
			set => InternalCalls.MusicDirector_SetScalar(Entity.ID, 1, value);
		}

		/// <summary>The State label the music starts in; empty for none.</summary>
		public string InitialState
		{
			get => InternalCalls.MusicDirector_GetInitialState(Entity.ID);
			set => InternalCalls.MusicDirector_SetInitialState(Entity.ID, value ?? string.Empty);
		}
	}

	/// <summary>The outline of a body of water.</summary>
	public enum WaterShape { Rectangle = 0, Ellipse, River }

	/// <summary>A lake, sea or river. A river runs through the entity's children. Changes during Play are not saved.</summary>
	public sealed unsafe class WaterComponent : Component
	{
		/// <summary>Rectangle, ellipse or river.</summary>
		public WaterShape Shape { get => (WaterShape)Properties.Int(Entity.ID, Property.WaterShape); set => Properties.Set(Entity.ID, Property.WaterShape, (float)value); }
		/// <summary>Metres along the entity's x and z, for a rectangle or ellipse.</summary>
		public Vector2 Size { get => Properties.Vec2(Entity.ID, Property.WaterSize); set => Properties.Set(Entity.ID, Property.WaterSize, value); }
		/// <summary>Width of a river in metres.</summary>
		public float RiverWidth { get => Properties.Float(Entity.ID, Property.WaterRiverWidth); set => Properties.Set(Entity.ID, Property.WaterRiverWidth, value); }
		/// <summary>River current in metres per second, towards the last child.</summary>
		public float FlowSpeed { get => Properties.Float(Entity.ID, Property.WaterFlowSpeed); set => Properties.Set(Entity.ID, Property.WaterFlowSpeed, value); }
		/// <summary>Colour of deep water, linear.</summary>
		public Vector3 Colour { get => Properties.Vec3(Entity.ID, Property.WaterColour); set => Properties.Set(Entity.ID, Property.WaterColour, value); }
		/// <summary>Metres one can roughly see through.</summary>
		public float Clarity { get => Properties.Float(Entity.ID, Property.WaterClarity); set => Properties.Set(Entity.ID, Property.WaterClarity, value); }
		/// <summary>Height of the waves in metres.</summary>
		public float WaveHeight { get => Properties.Float(Entity.ID, Property.WaterWaveHeight); set => Properties.Set(Entity.ID, Property.WaterWaveHeight, value); }
		/// <summary>Length of the longest wave in metres.</summary>
		public float WaveLength { get => Properties.Float(Entity.ID, Property.WaterWaveLength); set => Properties.Set(Entity.ID, Property.WaterWaveLength, value); }
		/// <summary>1 is the natural speed.</summary>
		public float WaveSpeed { get => Properties.Float(Entity.ID, Property.WaterWaveSpeed); set => Properties.Set(Entity.ID, Property.WaterWaveSpeed, value); }
		/// <summary>Degrees from +x towards +z.</summary>
		public float WindDirection { get => Properties.Float(Entity.ID, Property.WaterWindDirection); set => Properties.Set(Entity.ID, Property.WaterWindDirection, value); }
		/// <summary>0 mirrors, 1 is dull.</summary>
		public float Roughness { get => Properties.Float(Entity.ID, Property.WaterRoughness); set => Properties.Set(Entity.ID, Property.WaterRoughness, value); }
		/// <summary>Water depth that foams at the shore.</summary>
		public float ShoreFoam { get => Properties.Float(Entity.ID, Property.WaterShoreFoam); set => Properties.Set(Entity.ID, Property.WaterShoreFoam, value); }
		/// <summary>Whitecaps and rapids, 0 to 1.</summary>
		public float CrestFoam { get => Properties.Float(Entity.ID, Property.WaterCrestFoam); set => Properties.Set(Entity.ID, Property.WaterCrestFoam, value); }
		/// <summary>Light patterns on the bed, 0 to 1.</summary>
		public float Caustics { get => Properties.Float(Entity.ID, Property.WaterCaustics); set => Properties.Set(Entity.ID, Property.WaterCaustics, value); }
		/// <summary>Whether dynamic rigid bodies float.</summary>
		public bool Buoyancy { get => Properties.Bool(Entity.ID, Property.WaterBuoyancy); set => Properties.Set(Entity.ID, Property.WaterBuoyancy, value); }
		/// <summary>Kilograms per cubic metre.</summary>
		public float Density { get => Properties.Float(Entity.ID, Property.WaterDensity); set => Properties.Set(Entity.ID, Property.WaterDensity, value); }
		/// <summary>How strongly the water slows and carries bodies.</summary>
		public float Drag { get => Properties.Float(Entity.ID, Property.WaterDrag); set => Properties.Set(Entity.ID, Property.WaterDrag, value); }

		/// <summary>The water surface above or below <paramref name="position"/>, waves included, from any water in the scene.</summary>
		/// <returns>False when there is no water over or under it.</returns>
		public static bool TryGetSurface(Vector3 position, out float height, out Vector3 normal, out Vector3 flow)
		{
			float h; Vector3 n, f;
			bool found = InternalCalls.Water_GetSurface(&position, &h, &n, &f);
			height = h; normal = n; flow = f;
			return found;
		}
	}

	/// <summary>Pushes blade grass over as the entity moves through it.</summary>
	public sealed partial class GrassPusherComponent : Component
	{
		/// <summary>Meters around the entity.</summary>
		public float Radius { get => Properties.Float(Entity.ID, Property.GrassPusherRadius); set => Properties.Set(Entity.ID, Property.GrassPusherRadius, value); }
		/// <summary>0 leaves the grass alone, 1 lays it flat.</summary>
		public float Strength { get => Properties.Float(Entity.ID, Property.GrassPusherStrength); set => Properties.Set(Entity.ID, Property.GrassPusherStrength, value); }
		/// <summary>Whether the grass stays down, as under a wheel.</summary>
		public bool LeavesTracks { get => Properties.Bool(Entity.ID, Property.GrassPusherLeavesTracks); set => Properties.Set(Entity.ID, Property.GrassPusherLeavesTracks, value); }
	}

	/// <summary>The scene's wind, which grass sways in. The first enabled one counts.</summary>
	public sealed partial class WindComponent : Component
	{
		/// <summary>Whether it blows.</summary>
		public bool Enabled { get => Properties.Bool(Entity.ID, Property.WindEnabled); set => Properties.Set(Entity.ID, Property.WindEnabled, value); }
		/// <summary>Degrees from world +x towards +z, where the wind blows to.</summary>
		public float Direction { get => Properties.Float(Entity.ID, Property.WindDirection); set => Properties.Set(Entity.ID, Property.WindDirection, value); }
		/// <summary>Meters per second.</summary>
		public float Speed { get => Properties.Float(Entity.ID, Property.WindSpeed); set => Properties.Set(Entity.ID, Property.WindSpeed, value); }
		/// <summary>Meters between gusts.</summary>
		public float GustSize { get => Properties.Float(Entity.ID, Property.WindGustSize); set => Properties.Set(Entity.ID, Property.WindGustSize, value); }
		/// <summary>0 is steady, 1 goes from calm to twice the speed.</summary>
		public float Gustiness { get => Properties.Float(Entity.ID, Property.WindGustiness); set => Properties.Set(Entity.ID, Property.WindGustiness, value); }

		/// <summary>The wind over <paramref name="position"/> in meters per second, gusts included.</summary>
		public static unsafe Vector3 Sample(Vector3 position)
		{
			Vector3 velocity;
			InternalCalls.Wind_Sample(&position, &velocity);
			return velocity;
		}
	}

	/// <summary>The species a <see cref="TreeComponent"/> can grow.</summary>
	public enum TreeSpecies
	{
		QuakingAspen, BlackTupelo, WeepingWillow, CaliforniaOak, Spruce
	}

	/// <summary>Whether a <see cref="TreeComponent"/> stands in leaf, stands dead, or lies fallen.</summary>
	public enum TreeCondition
	{
		Living, Dead, Fallen
	}

	/// <summary>A tree grown from a seed at the entity. Seed 0 (the default) gives each entity a tree of its own.</summary>
	public sealed partial class TreeComponent : Component
	{
		/// <summary>Which kind of tree.</summary>
		public TreeSpecies Species { get => (TreeSpecies)Properties.Int(Entity.ID, Property.TreeSpecies); set => Properties.Set(Entity.ID, Property.TreeSpecies, (float)value); }
		/// <summary>Which tree of the species, up to 1,000,000.</summary>
		public int Seed { get => Properties.Int(Entity.ID, Property.TreeSeed); set => Properties.Set(Entity.ID, Property.TreeSeed, (float)value); }
		/// <summary>Below 1: fewer, larger leaves.</summary>
		public float Quality { get => Properties.Float(Entity.ID, Property.TreeQuality); set => Properties.Set(Entity.ID, Property.TreeQuality, value); }
		/// <summary>0 a sapling, 0.5 grown, 1 old.</summary>
		public float Age { get => Properties.Float(Entity.ID, Property.TreeAge); set => Properties.Set(Entity.ID, Property.TreeAge, value); }
		/// <summary>Living, dead standing, or fallen.</summary>
		public TreeCondition Condition { get => (TreeCondition)Properties.Int(Entity.ID, Property.TreeCondition); set => Properties.Set(Entity.ID, Property.TreeCondition, (float)value); }
		/// <summary>Whether the tree is drawn.</summary>
		public bool Visible { get => Properties.Bool(Entity.ID, Property.TreeVisible); set => Properties.Set(Entity.ID, Property.TreeVisible, value); }
	}

	/// <summary>A cloud placed in the world. The entity's transform places it. Changes during Play are not saved.</summary>
	public sealed partial class VolumetricCloudComponent : Component
	{
		/// <summary>The same seed and shape settings give the same cloud.</summary>
		public int Seed { get => Properties.Int(Entity.ID, Property.CloudSeed); set => Properties.Set(Entity.ID, Property.CloudSeed, (float)value); }
		/// <summary>How many soft balls build the shape, up to 64.</summary>
		public int EllipsoidCount { get => Properties.Int(Entity.ID, Property.CloudEllipsoidCount); set => Properties.Set(Entity.ID, Property.CloudEllipsoidCount, (float)value); }
		/// <summary>Half size of the bounds in meters.</summary>
		public Vector3 Extents { get => Properties.Vec3(Entity.ID, Property.CloudExtents); set => Properties.Set(Entity.ID, Property.CloudExtents, value); }
		/// <summary>How far each ball fades at its edge, 0 to 1.</summary>
		public float Softness { get => Properties.Float(Entity.ID, Property.CloudSoftness); set => Properties.Set(Entity.ID, Property.CloudSoftness, value); }
		/// <summary>How much noise eats into the shape, 0 to 1.</summary>
		public float Erosion { get => Properties.Float(Entity.ID, Property.CloudErosion); set => Properties.Set(Entity.ID, Property.CloudErosion, value); }
		/// <summary>Meters per tile of the noise.</summary>
		public float NoiseScale { get => Properties.Float(Entity.ID, Property.CloudNoiseScale); set => Properties.Set(Entity.ID, Property.CloudNoiseScale, value); }
		/// <summary>Drift of the noise in meters per second; the entity stays put.</summary>
		public Vector3 Wind { get => Properties.Vec3(Entity.ID, Property.CloudWind); set => Properties.Set(Entity.ID, Property.CloudWind, value); }
		/// <summary>Grow the shape with a fluid simulation. It runs once after a change, over a few frames.</summary>
		public bool FluidSimulation { get => Properties.Float(Entity.ID, Property.CloudFluid) != 0.0f; set => Properties.Set(Entity.ID, Property.CloudFluid, value ? 1.0f : 0.0f); }
		/// <summary>Fluid simulation: how long the cloud grows, 0 to 1.</summary>
		public float FluidGrowth { get => Properties.Float(Entity.ID, Property.CloudFluidGrowth); set => Properties.Set(Entity.ID, Property.CloudFluidGrowth, value); }
		/// <summary>Fluid simulation: strength of the small whirls, 0 to 1.</summary>
		public float FluidTurbulence { get => Properties.Float(Entity.ID, Property.CloudFluidTurbulence); set => Properties.Set(Entity.ID, Property.CloudFluidTurbulence, value); }
		/// <summary>Raster only. 1 matches the path tracer.</summary>
		public float ShadowDensity { get => Properties.Float(Entity.ID, Property.CloudShadowDensity); set => Properties.Set(Entity.ID, Property.CloudShadowDensity, value); }
		/// <summary>Multiplies the density.</summary>
		public float DensityScale { get => Properties.Float(Entity.ID, Property.CloudDensityScale); set => Properties.Set(Entity.ID, Property.CloudDensityScale, value); }
		/// <summary>Color of the light the cloud redirects.</summary>
		public Color ScatteringColor { get => Properties.Color3(Entity.ID, Property.CloudScattering); set => Properties.SetColor(Entity.ID, Property.CloudScattering, value); }
		/// <summary>Light redirected per meter; makes clouds white.</summary>
		public float ScatteringStrength { get => Properties.Float(Entity.ID, Property.CloudScatteringStrength); set => Properties.Set(Entity.ID, Property.CloudScatteringStrength, value); }
		/// <summary>Color of the light the cloud keeps.</summary>
		public Color AbsorptionColor { get => Properties.Color3(Entity.ID, Property.CloudAbsorption); set => Properties.SetColor(Entity.ID, Property.CloudAbsorption, value); }
		/// <summary>Light kept per meter; darkens the cloud.</summary>
		public float AbsorptionStrength { get => Properties.Float(Entity.ID, Property.CloudAbsorptionStrength); set => Properties.Set(Entity.ID, Property.CloudAbsorptionStrength, value); }
		/// <summary>-1 scatters backward, 0 evenly, 1 forward.</summary>
		public float Anisotropy { get => Properties.Float(Entity.ID, Property.CloudAnisotropy); set => Properties.Set(Entity.ID, Property.CloudAnisotropy, value); }
	}

	/// <summary>Which sheet of the sky clouds.</summary>
	public enum CloudHeight
	{
		/// <summary>The low clouds.</summary>
		Low,
		/// <summary>The middle clouds.</summary>
		Middle,
		/// <summary>The high clouds.</summary>
		High
	}

	/// <summary>The clouds across the whole sky, on the scene's Environment Clouds entity. Changes during Play are not saved.</summary>
	public sealed partial class CloudLayerComponent : Component
	{
		/// <summary>Meters per patch of more and less cloud.</summary>
		public float WeatherScale { get => Properties.Float(Entity.ID, Property.SkyCloudsWeatherScale); set => Properties.Set(Entity.ID, Property.SkyCloudsWeatherScale, value); }
		/// <summary>Picks another variation of the sky.</summary>
		public int Seed { get => Properties.Int(Entity.ID, Property.SkyCloudsSeed); set => Properties.Set(Entity.ID, Property.SkyCloudsSeed, (float)value); }
		/// <summary>Raster only. 1 matches the path tracer.</summary>
		public float ShadowDensity { get => Properties.Float(Entity.ID, Property.SkyCloudsShadowDensity); set => Properties.Set(Entity.ID, Property.SkyCloudsShadowDensity, value); }

		/// <summary>One of the three layers.</summary>
		public CloudSheet Layer(CloudHeight height) => new(Entity.ID, height);
	}

	/// <summary>One layer of the sky clouds, as <see cref="CloudLayerComponent.Layer"/> returns it.</summary>
	public sealed class CloudSheet
	{
		private readonly ulong m_Entity;
		private readonly int m_Layer;

		internal CloudSheet(ulong entity, CloudHeight height)
		{
			if (height is < CloudHeight.Low or > CloudHeight.High)
				throw new ArgumentOutOfRangeException(nameof(height));
			m_Entity = entity;
			m_Layer = (int)height;
		}

		private Property Field(int field) => Property.CloudLayerFirst + m_Layer * 32 + field;

		/// <summary>Whether this layer is drawn.</summary>
		public bool Enabled { get => Properties.Bool(m_Entity, Field(0)); set => Properties.Set(m_Entity, Field(0), value); }
		/// <summary>Height of the layer's bottom in meters.</summary>
		public float BaseAltitude { get => Properties.Float(m_Entity, Field(1)); set => Properties.Set(m_Entity, Field(1), value); }
		/// <summary>Depth of the layer in meters.</summary>
		public float Thickness { get => Properties.Float(m_Entity, Field(2)); set => Properties.Set(m_Entity, Field(2), value); }
		/// <summary>The least share of the sky the layer covers, 0 to 1.</summary>
		public float CoverageMin { get => Properties.Float(m_Entity, Field(3)); set => Properties.Set(m_Entity, Field(3), value); }
		/// <summary>The most share of the sky the layer covers, 0 to 1.</summary>
		public float CoverageMax { get => Properties.Float(m_Entity, Field(4)); set => Properties.Set(m_Entity, Field(4), value); }
		/// <summary>0 is flat, 1 is tall.</summary>
		public float CloudType { get => Properties.Float(m_Entity, Field(5)); set => Properties.Set(m_Entity, Field(5), value); }
		/// <summary>Meters per tile of the shape noise.</summary>
		public float NoiseScale { get => Properties.Float(m_Entity, Field(6)); set => Properties.Set(m_Entity, Field(6), value); }
		/// <summary>Meters per tile of the detail noise.</summary>
		public float DetailScale { get => Properties.Float(m_Entity, Field(7)); set => Properties.Set(m_Entity, Field(7), value); }
		/// <summary>How much the detail noise eats into the clouds.</summary>
		public float Erosion { get => Properties.Float(m_Entity, Field(8)); set => Properties.Set(m_Entity, Field(8), value); }
		/// <summary>1 is none; above 1 draws streaks along the wind.</summary>
		public float Stretch { get => Properties.Float(m_Entity, Field(9)); set => Properties.Set(m_Entity, Field(9), value); }
		/// <summary>Drift in meters per second, in world space.</summary>
		public Vector3 Wind { get => Properties.Vec3(m_Entity, Field(10)); set => Properties.Set(m_Entity, Field(10), value); }
		/// <summary>Multiplies the density.</summary>
		public float DensityScale { get => Properties.Float(m_Entity, Field(11)); set => Properties.Set(m_Entity, Field(11), value); }
		/// <summary>Color of the light the cloud redirects.</summary>
		public Color ScatteringColor { get => Properties.Color3(m_Entity, Field(12)); set => Properties.SetColor(m_Entity, Field(12), value); }
		/// <summary>Light redirected per meter; makes clouds white.</summary>
		public float ScatteringStrength { get => Properties.Float(m_Entity, Field(13)); set => Properties.Set(m_Entity, Field(13), value); }
		/// <summary>Color of the light the cloud keeps.</summary>
		public Color AbsorptionColor { get => Properties.Color3(m_Entity, Field(14)); set => Properties.SetColor(m_Entity, Field(14), value); }
		/// <summary>Light kept per meter; darkens the cloud.</summary>
		public float AbsorptionStrength { get => Properties.Float(m_Entity, Field(15)); set => Properties.Set(m_Entity, Field(15), value); }
		/// <summary>-1 scatters backward, 0 evenly, 1 forward.</summary>
		public float Anisotropy { get => Properties.Float(m_Entity, Field(16)); set => Properties.Set(m_Entity, Field(16), value); }
	}
}

// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

using System;
using Coral.Managed.Interop;

namespace Lux
{
	/// <summary>
	/// The base of the component classes scripts read and change. Get one with <see cref="Lux.Entity.GetComponent{T}"/>;
	/// it stays bound to its entity.
	/// </summary>
	public abstract class Component
	{
		/// <summary>The entity this component belongs to.</summary>
		public Entity Entity { get; internal set; }

		/// <summary>
		/// Whether the component is switched on, the checkbox in its inspector header. A component that is off does its
		/// job no more (a light gives no light, an audio source stays silent) but keeps its settings. A component with
		/// no such switch, such as a collider, is always on, and switching it off logs a warning and changes nothing.
		/// </summary>
		public unsafe bool Enabled
		{
			get => InternalCalls.Component_GetEnabled(Entity.ID, GetType());
			set => InternalCalls.Component_SetEnabled(Entity.ID, GetType(), value);
		}
	}

	/// <summary>Position, rotation and scale relative to the parent.</summary>
	public unsafe class TransformComponent : Component
	{
		/// <summary>Position relative to the parent, in meters.</summary>
		public Vector3 Translation
		{
			get { Vector3 r; InternalCalls.TransformComponent_GetTranslation(Entity.ID, &r); return r; }
			set { InternalCalls.TransformComponent_SetTranslation(Entity.ID, &value); }
		}

		/// <summary>Rotation relative to the parent, as Euler angles in radians.</summary>
		public Vector3 Rotation
		{
			get { Vector3 r; InternalCalls.TransformComponent_GetRotation(Entity.ID, &r); return r; }
			set { InternalCalls.TransformComponent_SetRotation(Entity.ID, &value); }
		}

		/// <summary>Scale relative to the parent.</summary>
		public Vector3 Scale
		{
			get { Vector3 r; InternalCalls.TransformComponent_GetScale(Entity.ID, &r); return r; }
			set { InternalCalls.TransformComponent_SetScale(Entity.ID, &value); }
		}
	}

	/// <summary>The ground: a heightmap, sculpted in the editor or generated from a seed.</summary>
	public unsafe class TerrainComponent : Component
	{
		/// <summary>
		/// Replaces this terrain with the world of <paramref name="seed"/>. The same seed gives the same world.
		/// Takes several seconds unless <see cref="Prepare"/> said the world is ready. A terrain saved in the project is left as it is.
		/// </summary>
		/// <param name="seed">Which world.</param>
		/// <param name="resolution">Height samples along one side, 64 n + 1, at most 2049.</param>
		/// <param name="size">Metres along one side.</param>
		/// <param name="heightScale">1 for real heights; smaller for a model such as a map.</param>
		/// <param name="terrace">Rounds heights to steps this tall, in metres; 0 leaves them smooth.</param>
		public void Generate(uint seed, uint resolution = 2049, float size = 10000.0f, float heightScale = 1.0f, float terrace = 0.0f)
			=> InternalCalls.TerrainComponent_Generate(Entity.ID, seed, resolution, size, heightScale, terrace);

		/// <summary>
		/// Starts making the seed's world in the background and says whether it is ready. Call it every frame
		/// until it is, then <see cref="Generate"/>, so the game does not freeze meanwhile.
		/// </summary>
		public bool Prepare(uint seed) => InternalCalls.TerrainComponent_Prepare(Entity.ID, seed);

		/// <summary>
		/// Textures one of the four ground layers of a generated terrain: 0 grass, 1 rock, 2 lake, 3 snow. Paths are
		/// under Assets and <paramref name="tint"/> multiplies the colour. Returns false, changing nothing, when the albedo file is not there.
		/// </summary>
		public bool SetLayer(uint index, string albedoPath, string normalPath, Vector3 tint, float tileSize = 8.0f)
		{
			using NativeString albedo = albedoPath, normal = normalPath;
			return InternalCalls.TerrainComponent_SetLayer(Entity.ID, index, albedo, normal, tileSize, &tint);
		}

		/// <summary>
		/// One of the five biggest lakes of a seed's world, largest first, for a water body over it: the centre of its
		/// rectangle at the surface height, and its size. For a terrain at the origin. False past the last lake.
		/// </summary>
		public bool TryGetLake(uint seed, uint index, out Vector3 centre, out Vector2 size)
		{
			Vector3 c;
			Vector2 s;
			bool found = InternalCalls.TerrainComponent_GetLake(Entity.ID, seed, index, &c, &s);
			centre = c;
			size = s;
			return found;
		}

		/// <summary>
		/// A point of one of the seed's rivers, from its source down, y at the water's surface: the child points of
		/// a river water body, 18 wide. For a terrain at the origin. False past the last point or river.
		/// </summary>
		public bool TryGetRiverPoint(uint seed, uint river, uint index, out Vector3 point)
		{
			Vector3 p;
			bool found = InternalCalls.TerrainComponent_GetRiverPoint(Entity.ID, seed, river, index, &p);
			point = p;
			return found;
		}

		/// <summary>
		/// A point a fraction (0 to 1) of the way along the seed's road, and the direction it runs there. The first
		/// roads are highways. For a terrain at the origin. False past the last road.
		/// </summary>
		public bool TryGetRoadPoint(uint seed, uint road, float fraction, out Vector3 point, out Vector3 direction)
		{
			Vector3 p;
			Vector3 d;
			bool found = InternalCalls.TerrainComponent_GetRoadPoint(Entity.ID, seed, road, fraction, &p, &d);
			point = p;
			direction = d;
			return found;
		}

		/// <summary>The mouth of the seed's cave and the direction into it. For a terrain at the origin.</summary>
		public bool TryGetCave(uint seed, uint cave, out Vector3 mouth, out Vector3 direction)
		{
			Vector3 m;
			Vector3 d;
			bool found = InternalCalls.TerrainComponent_GetCave(Entity.ID, seed, cave, &m, &d);
			mouth = m;
			direction = d;
			return found;
		}

		/// <summary>The floor of the cave passage at a world position, if one runs under it.</summary>
		public bool TryGetCaveFloor(float x, float z, out float floor)
		{
			float f;
			bool found = InternalCalls.TerrainComponent_GetCaveFloor(Entity.ID, x, z, &f);
			floor = f;
			return found;
		}

		/// <summary>
		/// Leaves a footprint, or a piece of tyre track, on the generated world. Marks are not saved with the
		/// scene: keep them in a save game and add them again after <c>Generate</c>.
		/// </summary>
		public void AddTrack(float x, float z, float yaw, bool tyre) => InternalCalls.TerrainComponent_AddTrack(Entity.ID, x, z, yaw, tyre);

		/// <summary>Fells the generated tree nearest the point, within 4 m. False if none stands there.</summary>
		public bool CutTree(float x, float z) => InternalCalls.TerrainComponent_CutTree(Entity.ID, x, z);

		/// <summary>The height of the ground at a world position. The terrain may be moved, not turned or scaled.</summary>
		public float GetHeight(float x, float z) => InternalCalls.TerrainComponent_GetHeight(Entity.ID, x, z);
	}

	/// <summary>The entity's name.</summary>
	public unsafe class TagComponent : Component
	{
		/// <summary>The name, as shown in the Scene Hierarchy.</summary>
		public string Tag
		{
			get => InternalCalls.TagComponent_GetTag(Entity.ID);
			set => InternalCalls.TagComponent_SetTag(Entity.ID, value);
		}
	}

	/// <summary>Draws a textured or colored quad (2D).</summary>
	public unsafe class SpriteRendererComponent : Component
	{
		/// <summary>Tint (RGBA, 0 to 1), multiplied with the texture.</summary>
		public Vector4 Color
		{
			get { Vector4 c; InternalCalls.SpriteRendererComponent_GetColor(Entity.ID, &c); return c; }
			set { InternalCalls.SpriteRendererComponent_SetColor(Entity.ID, &value); }
		}

		/// <summary>How many times the texture repeats across the quad.</summary>
		public float TilingFactor
		{
			get => InternalCalls.SpriteRendererComponent_GetTilingFactor(Entity.ID);
			set => InternalCalls.SpriteRendererComponent_SetTilingFactor(Entity.ID, value);
		}

		/// <summary>The texture, or null for a plain colored quad.</summary>
		public Texture2D Texture
		{
			get
			{
				ulong handle = InternalCalls.SpriteRendererComponent_GetTexture(Entity.ID);
				return handle == 0 ? null : new Texture2D(handle);
			}
			set => InternalCalls.SpriteRendererComponent_SetTexture(Entity.ID, value != null ? value.Handle : 0);
		}

		/// <summary>
		/// The frame of the sprite sheet this sprite shows (the Frame in the Sprite Renderer's inspector).
		/// A <see cref="SpriteAnimatorComponent"/> changes it while a clip plays.
		/// </summary>
		public int SpriteIndex
		{
			get => InternalCalls.SpriteRendererComponent_GetSpriteIndex(Entity.ID);
			set => InternalCalls.SpriteRendererComponent_SetSpriteIndex(Entity.ID, value);
		}

		/// <summary>Mirrors the image left to right about its pivot. Colliders are not affected.</summary>
		public bool FlipX
		{
			get => InternalCalls.SpriteRendererComponent_GetFlipX(Entity.ID);
			set => InternalCalls.SpriteRendererComponent_SetFlipX(Entity.ID, value);
		}

		/// <summary>Mirrors the image top to bottom about its pivot. Colliders are not affected.</summary>
		public bool FlipY
		{
			get => InternalCalls.SpriteRendererComponent_GetFlipY(Entity.ID);
			set => InternalCalls.SpriteRendererComponent_SetFlipY(Entity.ID, value);
		}

		/// <summary>The sorting layer's name, as listed in Project Settings > 2D. Setting a name the project does not have logs a warning.</summary>
		public string SortingLayer
		{
			get => InternalCalls.SpriteRendererComponent_GetSortingLayer(Entity.ID);
			set => InternalCalls.SpriteRendererComponent_SetSortingLayer(Entity.ID, value ?? string.Empty);
		}

		/// <summary>The draw order inside the sorting layer: higher draws later, on top.</summary>
		public int OrderInLayer
		{
			get => InternalCalls.SpriteRendererComponent_GetOrderInLayer(Entity.ID);
			set => InternalCalls.SpriteRendererComponent_SetOrderInLayer(Entity.ID, value);
		}
	}

	/// <summary>
	/// A grid of tiles from a sprite sheet, in layers. A tile is the number of a frame of the tile set; -1 is an empty cell.
	/// Cell (0, 0) has its lower left corner at the entity's position. Changing tiles from a script also updates the solid-tile
	/// collision while the game plays.
	/// </summary>
	public unsafe class TilemapComponent : Component
	{
		/// <summary>How many layers the tilemap has (layers are numbered from 0, bottom first).</summary>
		public int LayerCount => InternalCalls.TilemapComponent_GetLayerCount(Entity.ID);

		/// <summary>The tile in a cell, or -1 when it is empty or the layer does not exist.</summary>
		public int GetTile(int x, int y, int layer = 0) => InternalCalls.TilemapComponent_GetTile(Entity.ID, x, y, layer);

		/// <summary>Puts a tile in a cell. A negative tile empties the cell.</summary>
		public void SetTile(int x, int y, int tile, int layer = 0) => InternalCalls.TilemapComponent_SetTile(Entity.ID, x, y, tile, layer);

		/// <summary>Empties a cell.</summary>
		public void EraseTile(int x, int y, int layer = 0) => InternalCalls.TilemapComponent_SetTile(Entity.ID, x, y, -1, layer);

		/// <summary>The cell under a point in world space.</summary>
		public void WorldToCell(Vector2 world, out int x, out int y)
		{
			int cellX, cellY;
			InternalCalls.TilemapComponent_WorldToCell(Entity.ID, &world, &cellX, &cellY);
			x = cellX;
			y = cellY;
		}

		/// <summary>The center of a cell, in world space.</summary>
		public Vector2 CellToWorld(int x, int y)
		{
			Vector2 center;
			InternalCalls.TilemapComponent_CellToWorld(Entity.ID, x, y, &center);
			return center;
		}
	}

	/// <summary>Plays the sprite sheet's animation clips on this entity's <see cref="SpriteRendererComponent"/>.</summary>
	public unsafe class SpriteAnimatorComponent : Component
	{
		/// <summary>
		/// Plays the named clip of the sprite renderer's sheet. A clip that is already playing keeps running
		/// unless <paramref name="restart"/> is true; any other clip, or a stopped one, starts from its first frame.
		/// </summary>
		public void Play(string clip, bool restart = false) => InternalCalls.SpriteAnimatorComponent_Play(Entity.ID, clip ?? string.Empty, restart);

		/// <summary>Stops on the current frame. <see cref="Play"/> starts again.</summary>
		public void Stop() => InternalCalls.SpriteAnimatorComponent_Stop(Entity.ID);

		/// <summary>The current clip's name, empty for none.</summary>
		public string Clip => InternalCalls.SpriteAnimatorComponent_GetClip(Entity.ID);

		/// <summary>Whether a clip is playing.</summary>
		public bool IsPlaying => InternalCalls.SpriteAnimatorComponent_IsPlaying(Entity.ID);

		/// <summary>True once a clip that plays once has reached its last frame.</summary>
		public bool IsFinished => InternalCalls.SpriteAnimatorComponent_IsFinished(Entity.ID);

		/// <summary>Playback speed: 1 is the clip's own frames per second.</summary>
		public float Speed
		{
			get => InternalCalls.SpriteAnimatorComponent_GetSpeed(Entity.ID);
			set => InternalCalls.SpriteAnimatorComponent_SetSpeed(Entity.ID, value);
		}
	}

	/// <summary>Releases many small quads (smoke, sparks, dust) from this entity: play it, stop it, burst it.</summary>
	public unsafe class ParticleSystemComponent : Component
	{
		/// <summary>Starts releasing particles, from the beginning of the system's duration when it had stopped or a one-shot system had ended, and resumes a paused one.</summary>
		public void Play() => InternalCalls.ParticleSystemComponent_Play(Entity.ID);

		/// <summary>Stops releasing particles. Those already in the air live out their life; <see cref="Clear"/> removes them.</summary>
		public void Stop() => InternalCalls.ParticleSystemComponent_Stop(Entity.ID);

		/// <summary>Freezes every particle where it is. <see cref="Play"/> resumes.</summary>
		public void Pause() => InternalCalls.ParticleSystemComponent_Pause(Entity.ID);

		/// <summary>Removes every particle at once. It does not stop the system releasing more.</summary>
		public void Clear() => InternalCalls.ParticleSystemComponent_Clear(Entity.ID);

		/// <summary>Releases <paramref name="count"/> particles right now, whatever the rate says (a burst from a script). Past the system's Max Particles the rest are dropped.</summary>
		public void Emit(int count) => InternalCalls.ParticleSystemComponent_Emit(Entity.ID, count);

		/// <summary>True while the system is releasing particles or has some in the air, and is not paused.</summary>
		public bool IsPlaying => InternalCalls.ParticleSystemComponent_IsPlaying(Entity.ID);

		/// <summary>How many particles are alive.</summary>
		public int ParticleCount => InternalCalls.ParticleSystemComponent_GetParticleCount(Entity.ID);

		/// <summary>Whether the system starts over when its duration ends.</summary>
		public bool Looping
		{
			get => InternalCalls.ParticleSystemComponent_GetLooping(Entity.ID);
			set => InternalCalls.ParticleSystemComponent_SetLooping(Entity.ID, value);
		}

		/// <summary>Particles released per second.</summary>
		public float EmissionRate
		{
			get => InternalCalls.ParticleSystemComponent_GetEmissionRate(Entity.ID);
			set => InternalCalls.ParticleSystemComponent_SetEmissionRate(Entity.ID, value);
		}

		/// <summary>Acceleration in units per second squared.</summary>
		public Vector3 Gravity
		{
			get { Vector3 v; InternalCalls.ParticleSystemComponent_GetGravity(Entity.ID, &v); return v; }
			set { InternalCalls.ParticleSystemComponent_SetGravity(Entity.ID, &value); }
		}

		/// <summary>Seconds a particle lives, as (min, max); each takes a random value in between. Changing it starts a 3D system over.</summary>
		public Vector2 Lifetime
		{
			get { Vector2 v; InternalCalls.ParticleSystemComponent_GetLifetime(Entity.ID, &v); return v; }
			set { InternalCalls.ParticleSystemComponent_SetLifetime(Entity.ID, &value); }
		}

		/// <summary>Start size in units, as (min, max).</summary>
		public Vector2 Size
		{
			get { Vector2 v; InternalCalls.ParticleSystemComponent_GetSize(Entity.ID, &v); return v; }
			set { InternalCalls.ParticleSystemComponent_SetSize(Entity.ID, &value); }
		}

		/// <summary>Start speed in units per second, as (min, max).</summary>
		public Vector2 Speed
		{
			get { Vector2 v; InternalCalls.ParticleSystemComponent_GetSpeed(Entity.ID, &v); return v; }
			set { InternalCalls.ParticleSystemComponent_SetSpeed(Entity.ID, &value); }
		}

		/// <summary>Color (RGBA) multiplied by the color over life; above 1 glows with Bloom.</summary>
		public Vector4 StartColor
		{
			get { Vector4 v; InternalCalls.ParticleSystemComponent_GetStartColor(Entity.ID, &v); return v; }
			set { InternalCalls.ParticleSystemComponent_SetStartColor(Entity.ID, &value); }
		}

		/// <summary>Seconds of its path drawn behind each particle, narrowing to the tail; 0 is no trail, 10 the most. Billboard and sprite systems.</summary>
		public float TrailLength
		{
			get => InternalCalls.ParticleSystemComponent_GetTrailLength(Entity.ID);
			set => InternalCalls.ParticleSystemComponent_SetTrailLength(Entity.ID, value);
		}

		/// <summary>Part of the speed kept by a bounce, 0 to 1.</summary>
		public float Bounce
		{
			get => InternalCalls.ParticleSystemComponent_GetBounce(Entity.ID);
			set => InternalCalls.ParticleSystemComponent_SetBounce(Entity.ID, value);
		}

		/// <summary>How much a surface slows a sliding particle, 0 to 1.</summary>
		public float Friction
		{
			get => InternalCalls.ParticleSystemComponent_GetFriction(Entity.ID);
			set => InternalCalls.ParticleSystemComponent_SetFriction(Entity.ID, value);
		}

		/// <summary>A heavier particle is moved less by drag, wind and attraction.</summary>
		public float Mass
		{
			get => InternalCalls.ParticleSystemComponent_GetMass(Entity.ID);
			set => InternalCalls.ParticleSystemComponent_SetMass(Entity.ID, value);
		}

		/// <summary>Force towards the attractor; negative pushes away.</summary>
		public float Attraction
		{
			get => InternalCalls.ParticleSystemComponent_GetAttraction(Entity.ID);
			set => InternalCalls.ParticleSystemComponent_SetAttraction(Entity.ID, value);
		}

		/// <summary>The air's velocity in world space, felt through drag.</summary>
		public Vector3 Wind
		{
			get { Vector3 v; InternalCalls.ParticleSystemComponent_GetWind(Entity.ID, &v); return v; }
			set { InternalCalls.ParticleSystemComponent_SetWind(Entity.ID, &value); }
		}

		/// <summary>Where the attractor is, from the emitter, in world axes.</summary>
		public Vector3 AttractorOffset
		{
			get { Vector3 v; InternalCalls.ParticleSystemComponent_GetAttractorOffset(Entity.ID, &v); return v; }
			set { InternalCalls.ParticleSystemComponent_SetAttractorOffset(Entity.ID, &value); }
		}

		/// <summary>Whether particles bounce off colliders (and, for 3D particles, off what the camera sees).</summary>
		public bool Collision
		{
			get => InternalCalls.ParticleSystemComponent_GetCollision(Entity.ID);
			set => InternalCalls.ParticleSystemComponent_SetCollision(Entity.ID, value);
		}

		/// <summary>The most particles alive at once; releases past it are dropped. Changing it starts a 3D system over.</summary>
		public int MaxParticles
		{
			get => InternalCalls.ParticleSystemComponent_GetMaxParticles(Entity.ID);
			set => InternalCalls.ParticleSystemComponent_SetMaxParticles(Entity.ID, value);
		}
	}

	/// <summary>Draws a circle or ring (2D).</summary>
	public unsafe class CircleRendererComponent : Component
	{
		/// <summary>Color (RGBA, 0 to 1).</summary>
		public Vector4 Color
		{
			get { Vector4 c; InternalCalls.CircleRendererComponent_GetColor(Entity.ID, &c); return c; }
			set { InternalCalls.CircleRendererComponent_SetColor(Entity.ID, &value); }
		}

		/// <summary>Ring thickness as a fraction of the radius: 1 is a filled disc.</summary>
		public float Thickness
		{
			get => InternalCalls.CircleRendererComponent_GetThickness(Entity.ID);
			set => InternalCalls.CircleRendererComponent_SetThickness(Entity.ID, value);
		}

		/// <summary>Edge softness; 0 is a hard edge.</summary>
		public float Fade
		{
			get => InternalCalls.CircleRendererComponent_GetFade(Entity.ID);
			set => InternalCalls.CircleRendererComponent_SetFade(Entity.ID, value);
		}
	}

	/// <summary>A camera the game can render from.</summary>
	public unsafe partial class CameraComponent : Component
	{
		private enum Field { FieldOfView = 0, NearClip, FarClip, Orthographic, OrthographicSize }

		private float Get(Field field) => InternalCalls.Camera_GetScalar(Entity.ID, (int)field);

		private void Set(Field field, float value, string name)
		{
			if (!InternalCalls.Camera_SetScalar(Entity.ID, (int)field, value))
				throw new ArgumentOutOfRangeException(name, value, "The camera does not accept this value.");
		}

		/// <summary>The vertical field of view of a perspective camera, in degrees, above 0 and below 180.</summary>
		/// <exception cref="ArgumentOutOfRangeException">The value is outside that range.</exception>
		public float FieldOfView { get => Get(Field.FieldOfView); set => Set(Field.FieldOfView, value, nameof(FieldOfView)); }

		/// <summary>The distance to the nearest thing the camera draws, in meters. A perspective camera needs more than 0.</summary>
		/// <exception cref="ArgumentOutOfRangeException">A perspective camera was given 0 or less.</exception>
		public float NearClip { get => Get(Field.NearClip); set => Set(Field.NearClip, value, nameof(NearClip)); }

		/// <summary>The distance to the farthest thing the camera draws, in meters. A perspective camera needs more than its near clip.</summary>
		/// <exception cref="ArgumentOutOfRangeException">A perspective camera was given a value not beyond its near clip.</exception>
		public float FarClip { get => Get(Field.FarClip); set => Set(Field.FarClip, value, nameof(FarClip)); }

		/// <summary>Whether the camera is orthographic (flat, as 2D games use) instead of perspective.</summary>
		public bool Orthographic { get => Get(Field.Orthographic) != 0.0f; set => Set(Field.Orthographic, value ? 1.0f : 0.0f, nameof(Orthographic)); }

		/// <summary>The height of the view of an orthographic camera, in meters, above 0.</summary>
		/// <exception cref="ArgumentOutOfRangeException">The value is 0 or less.</exception>
		public float OrthographicSize { get => Get(Field.OrthographicSize); set => Set(Field.OrthographicSize, value, nameof(OrthographicSize)); }

		/// <summary>Whether this is the camera the game renders from.</summary>
		public bool Primary
		{
			get => InternalCalls.CameraComponent_GetPrimary(Entity.ID);
			set => InternalCalls.CameraComponent_SetPrimary(Entity.ID, value);
		}
	}

	/// <summary>
	/// A 2D physics body (Box2D). Its shape comes from the entity's 2D colliders. The body exists only while the scene
	/// runs; outside Play the runtime values read as zero.
	/// </summary>
	public unsafe partial class RigidBody2DComponent : Component
	{
		/// <summary>How a 2D body moves.</summary>
		public enum BodyType { Static = 0, Dynamic, Kinematic }

		/// <summary>Static, dynamic (moved by forces) or kinematic (moved by velocity only).</summary>
		public BodyType Type
		{
			get => InternalCalls.RigidBody2DComponent_GetType(Entity.ID);
			set => InternalCalls.RigidBody2DComponent_SetType(Entity.ID, value);
		}

		/// <summary>Velocity in meters per second.</summary>
		public Vector2 LinearVelocity
		{
			get { Vector2 v; InternalCalls.RigidBody2DComponent_GetLinearVelocity(Entity.ID, &v); return v; }
			set { InternalCalls.RigidBody2DComponent_SetLinearVelocity(Entity.ID, &value); }
		}

		/// <summary>Spin in radians per second.</summary>
		public float AngularVelocity
		{
			get => InternalCalls.RigidBody2DComponent_GetAngularVelocity(Entity.ID);
			set => InternalCalls.RigidBody2DComponent_SetAngularVelocity(Entity.ID, value);
		}

		/// <summary>The body's world position; setting it teleports the body.</summary>
		public Vector2 Position
		{
			get { Vector2 p; InternalCalls.RigidBody2DComponent_GetPosition(Entity.ID, &p); return p; }
			set { InternalCalls.RigidBody2DComponent_SetPosition(Entity.ID, &value); }
		}

		/// <summary>The body's angle in radians; setting it teleports the body.</summary>
		public float Rotation
		{
			get => InternalCalls.RigidBody2DComponent_GetRotation(Entity.ID);
			set => InternalCalls.RigidBody2DComponent_SetRotation(Entity.ID, value);
		}

		/// <summary>The mass in kilograms, from the colliders' density and area.</summary>
		public float Mass => InternalCalls.RigidBody2DComponent_GetMass(Entity.ID);

		/// <summary>Multiplier on world gravity for this body.</summary>
		public float GravityScale
		{
			get => InternalCalls.RigidBody2DComponent_GetGravityScale(Entity.ID);
			set => InternalCalls.RigidBody2DComponent_SetGravityScale(Entity.ID, value);
		}

		/// <summary>Applies an instant change of momentum at a world point (which can also spin the body).</summary>
		/// <param name="wake">Whether to wake the body if it is asleep.</param>
		public void ApplyLinearImpulse(Vector2 impulse, Vector2 worldPosition, bool wake)
			=> InternalCalls.RigidBody2DComponent_ApplyLinearImpulse(Entity.ID, &impulse, &worldPosition, wake);

		/// <summary>Applies an instant change of momentum at the center of mass.</summary>
		/// <param name="wake">Whether to wake the body if it is asleep.</param>
		public void ApplyLinearImpulse(Vector2 impulse, bool wake)
			=> InternalCalls.RigidBody2DComponent_ApplyLinearImpulseToCenter(Entity.ID, &impulse, wake);

		/// <summary>Applies a force in newtons at a world point for this step.</summary>
		/// <param name="wake">Whether to wake the body if it is asleep.</param>
		public void ApplyForce(Vector2 force, Vector2 worldPosition, bool wake)
			=> InternalCalls.RigidBody2DComponent_ApplyForce(Entity.ID, &force, &worldPosition, wake);

		/// <summary>Applies a force in newtons at the center of mass for this step.</summary>
		/// <param name="wake">Whether to wake the body if it is asleep.</param>
		public void ApplyForce(Vector2 force, bool wake)
			=> InternalCalls.RigidBody2DComponent_ApplyForceToCenter(Entity.ID, &force, wake);

		/// <summary>Applies a torque in newton-meters for this step.</summary>
		/// <param name="wake">Whether to wake the body if it is asleep.</param>
		public void ApplyTorque(float torque, bool wake)
			=> InternalCalls.RigidBody2DComponent_ApplyTorque(Entity.ID, torque, wake);
	}

	/// <summary>A box shape for the entity's 2D rigid body.</summary>
	public unsafe class BoxCollider2DComponent : Component
	{
		/// <summary>The box's center relative to the entity.</summary>
		public Vector2 Offset
		{
			get { Vector2 v; InternalCalls.BoxCollider2DComponent_GetOffset(Entity.ID, &v); return v; }
			set { InternalCalls.BoxCollider2DComponent_SetOffset(Entity.ID, &value); }
		}

		/// <summary>Half the box's size, scaled by the entity's scale.</summary>
		public Vector2 Size
		{
			get { Vector2 v; InternalCalls.BoxCollider2DComponent_GetSize(Entity.ID, &v); return v; }
			set { InternalCalls.BoxCollider2DComponent_SetSize(Entity.ID, &value); }
		}

		/// <summary>Mass per area, in kilograms per square meter.</summary>
		public float Density
		{
			get => InternalCalls.BoxCollider2DComponent_GetDensity(Entity.ID);
			set => InternalCalls.BoxCollider2DComponent_SetDensity(Entity.ID, value);
		}

		/// <summary>Friction coefficient, usually 0 to 1.</summary>
		public float Friction
		{
			get => InternalCalls.BoxCollider2DComponent_GetFriction(Entity.ID);
			set => InternalCalls.BoxCollider2DComponent_SetFriction(Entity.ID, value);
		}

		/// <summary>Bounciness: 0 doesn't bounce, 1 bounces back fully.</summary>
		public float Restitution
		{
			get => InternalCalls.BoxCollider2DComponent_GetRestitution(Entity.ID);
			set => InternalCalls.BoxCollider2DComponent_SetRestitution(Entity.ID, value);
		}

		/// <summary>A trigger detects overlaps (<c>OnTriggerBegin</c>/<c>OnTriggerEnd</c>) and blocks nothing.</summary>
		public bool IsTrigger
		{
			get => InternalCalls.BoxCollider2DComponent_GetIsTrigger(Entity.ID);
			set => InternalCalls.BoxCollider2DComponent_SetIsTrigger(Entity.ID, value);
		}
	}

	/// <summary>A circle shape for the entity's 2D rigid body.</summary>
	public unsafe class CircleCollider2DComponent : Component
	{
		/// <summary>The circle's center relative to the entity.</summary>
		public Vector2 Offset
		{
			get { Vector2 v; InternalCalls.CircleCollider2DComponent_GetOffset(Entity.ID, &v); return v; }
			set { InternalCalls.CircleCollider2DComponent_SetOffset(Entity.ID, &value); }
		}

		/// <summary>The radius, scaled by the entity's scale.</summary>
		public float Radius
		{
			get => InternalCalls.CircleCollider2DComponent_GetRadius(Entity.ID);
			set => InternalCalls.CircleCollider2DComponent_SetRadius(Entity.ID, value);
		}

		/// <summary>Mass per area, in kilograms per square meter.</summary>
		public float Density
		{
			get => InternalCalls.CircleCollider2DComponent_GetDensity(Entity.ID);
			set => InternalCalls.CircleCollider2DComponent_SetDensity(Entity.ID, value);
		}

		/// <summary>Friction coefficient, usually 0 to 1.</summary>
		public float Friction
		{
			get => InternalCalls.CircleCollider2DComponent_GetFriction(Entity.ID);
			set => InternalCalls.CircleCollider2DComponent_SetFriction(Entity.ID, value);
		}

		/// <summary>Bounciness: 0 doesn't bounce, 1 bounces back fully.</summary>
		public float Restitution
		{
			get => InternalCalls.CircleCollider2DComponent_GetRestitution(Entity.ID);
			set => InternalCalls.CircleCollider2DComponent_SetRestitution(Entity.ID, value);
		}

		/// <summary>A trigger detects overlaps (<c>OnTriggerBegin</c>/<c>OnTriggerEnd</c>) and blocks nothing.</summary>
		public bool IsTrigger
		{
			get => InternalCalls.CircleCollider2DComponent_GetIsTrigger(Entity.ID);
			set => InternalCalls.CircleCollider2DComponent_SetIsTrigger(Entity.ID, value);
		}
	}

	/// <summary>Draws text in the world with an MSDF font.</summary>
	public unsafe partial class TextComponent : Component
	{
		/// <summary>The text; <c>\n</c> starts a new line.</summary>
		public string Text
		{
			get => InternalCalls.TextComponent_GetText(Entity.ID);
			set => InternalCalls.TextComponent_SetText(Entity.ID, value);
		}

		/// <summary>Color (RGBA, 0 to 1).</summary>
		public Vector4 Color
		{
			get { Vector4 c; InternalCalls.TextComponent_GetColor(Entity.ID, &c); return c; }
			set { InternalCalls.TextComponent_SetColor(Entity.ID, &value); }
		}

		/// <summary>Extra space between characters.</summary>
		public float Kerning
		{
			get => InternalCalls.TextComponent_GetKerning(Entity.ID);
			set => InternalCalls.TextComponent_SetKerning(Entity.ID, value);
		}

		/// <summary>Extra space between lines.</summary>
		public float LineSpacing
		{
			get => InternalCalls.TextComponent_GetLineSpacing(Entity.ID);
			set => InternalCalls.TextComponent_SetLineSpacing(Entity.ID, value);
		}

		/// <summary>Width at which lines wrap.</summary>
		public float MaxWidth
		{
			get => InternalCalls.TextComponent_GetMaxWidth(Entity.ID);
			set => InternalCalls.TextComponent_SetMaxWidth(Entity.ID, value);
		}
	}

	/// <summary>How <see cref="RigidBodyComponent.AddForce(Vector3, ForceMode, bool)"/> treats its vector.</summary>
	public enum ForceMode { Force = 0, Impulse, VelocityChange, Acceleration }

	/// <summary>How a <see cref="JointComponent"/> holds its two bodies.</summary>
	public enum JointType
	{
		/// <summary>Keeps the bodies exactly as they are to each other.</summary>
		Fixed = 0,
		/// <summary>Turns around the axis through the anchor.</summary>
		Hinge = 1,
		/// <summary>Moves along the axis without turning.</summary>
		Slider = 2,
		/// <summary>Pulls the anchors toward a length, springily.</summary>
		Spring = 3,
		/// <summary>Keeps the anchors a length apart.</summary>
		Distance = 4
	}

	/// <summary>
	/// Joins this entity's 3D body to another body, or to the world. One of the two needs a dynamic Rigidbody.
	/// Changes take effect at the next physics step.
	/// </summary>
	public unsafe class JointComponent : Component
	{
		/// <summary>The kind of joint.</summary>
		public JointType Type
		{
			get => (JointType)(int)InternalCalls.Joint_GetScalar(Entity.ID, 0);
			set => InternalCalls.Joint_SetScalar(Entity.ID, 0, (int)value);
		}

		/// <summary>The other entity, or null for the world.</summary>
		public Entity? ConnectedEntity
		{
			get { ulong id = InternalCalls.Joint3D_GetConnected(Entity.ID); return id == 0 ? null : new Entity(id); }
			set => InternalCalls.Joint3D_SetConnected(Entity.ID, value != null ? value.ID : 0);
		}

		/// <summary>Where the joint is, on this body, in its local space.</summary>
		public Vector3 Anchor
		{
			get { Vector3 v; InternalCalls.Joint_GetVector(Entity.ID, 0, &v); return v; }
			set { InternalCalls.Joint_SetVector(Entity.ID, 0, &value); }
		}

		/// <summary>Spring and Distance: the other end, on the connected body (local) or a world point.</summary>
		public Vector3 ConnectedAnchor
		{
			get { Vector3 v; InternalCalls.Joint_GetVector(Entity.ID, 1, &v); return v; }
			set { InternalCalls.Joint_SetVector(Entity.ID, 1, &value); }
		}

		/// <summary>Hinge and Slider: the axis in this body's local space.</summary>
		public Vector3 Axis
		{
			get { Vector3 v; InternalCalls.Joint_GetVector(Entity.ID, 2, &v); return v; }
			set { InternalCalls.Joint_SetVector(Entity.ID, 2, &value); }
		}

		/// <summary>Whether the two joined bodies still collide with each other.</summary>
		public bool CollideConnected
		{
			get => InternalCalls.Joint_GetScalar(Entity.ID, 2) != 0.0f;
			set => InternalCalls.Joint_SetScalar(Entity.ID, 2, value ? 1.0f : 0.0f);
		}

		/// <summary>Hinge and Slider: keep within the limits.</summary>
		public bool EnableLimit
		{
			get => InternalCalls.Joint_GetScalar(Entity.ID, 3) != 0.0f;
			set => InternalCalls.Joint_SetScalar(Entity.ID, 3, value ? 1.0f : 0.0f);
		}

		/// <summary>Degrees (Hinge) or meters (Slider) from the starting pose; 0 or less.</summary>
		public float LowerLimit
		{
			get => InternalCalls.Joint_GetScalar(Entity.ID, 4);
			set => InternalCalls.Joint_SetScalar(Entity.ID, 4, value);
		}

		/// <summary>Degrees (Hinge) or meters (Slider) from the starting pose; 0 or more.</summary>
		public float UpperLimit
		{
			get => InternalCalls.Joint_GetScalar(Entity.ID, 5);
			set => InternalCalls.Joint_SetScalar(Entity.ID, 5, value);
		}

		/// <summary>Hinge and Slider: drive at the motor speed.</summary>
		public bool EnableMotor
		{
			get => InternalCalls.Joint_GetScalar(Entity.ID, 6) != 0.0f;
			set => InternalCalls.Joint_SetScalar(Entity.ID, 6, value ? 1.0f : 0.0f);
		}

		/// <summary>Degrees (Hinge) or meters (Slider) per second.</summary>
		public float MotorSpeed
		{
			get => InternalCalls.Joint_GetScalar(Entity.ID, 7);
			set => InternalCalls.Joint_SetScalar(Entity.ID, 7, value);
		}

		/// <summary>The most the motor pushes with: N*m (Hinge) or N (Slider).</summary>
		public float MaxMotorForce
		{
			get => InternalCalls.Joint_GetScalar(Entity.ID, 8);
			set => InternalCalls.Joint_SetScalar(Entity.ID, 8, value);
		}

		/// <summary>Spring and Distance: use the length at the start.</summary>
		public bool AutoLength
		{
			get => InternalCalls.Joint_GetScalar(Entity.ID, 9) != 0.0f;
			set => InternalCalls.Joint_SetScalar(Entity.ID, 9, value ? 1.0f : 0.0f);
		}

		/// <summary>Spring and Distance: the length in meters, when AutoLength is off.</summary>
		public float Length
		{
			get => InternalCalls.Joint_GetScalar(Entity.ID, 10);
			set => InternalCalls.Joint_SetScalar(Entity.ID, 10, value);
		}

		/// <summary>Spring: N/m.</summary>
		public float Stiffness
		{
			get => InternalCalls.Joint_GetScalar(Entity.ID, 11);
			set => InternalCalls.Joint_SetScalar(Entity.ID, 11, value);
		}

		/// <summary>Spring: how fast it stops bouncing.</summary>
		public float Damping
		{
			get => InternalCalls.Joint_GetScalar(Entity.ID, 12);
			set => InternalCalls.Joint_SetScalar(Entity.ID, 12, value);
		}
	}

	/// <summary>
	/// A 3D physics body (Jolt). Its shape comes from the entity's colliders. The body exists only while the scene runs;
	/// outside Play the values read as zero. Moving a body from a script works best in <c>OnFixedUpdate</c>.
	/// </summary>
	public unsafe partial class RigidBodyComponent : Component
	{
		/// <summary>Velocity in meters per second.</summary>
		public Vector3 LinearVelocity
		{
			get { Vector3 v; InternalCalls.RigidBodyComponent_GetLinearVelocity(Entity.ID, &v); return v; }
			set { InternalCalls.RigidBodyComponent_SetLinearVelocity(Entity.ID, &value); }
		}

		/// <summary>Spin in radians per second around each axis.</summary>
		public Vector3 AngularVelocity
		{
			get { Vector3 v; InternalCalls.RigidBodyComponent_GetAngularVelocity(Entity.ID, &v); return v; }
			set { InternalCalls.RigidBodyComponent_SetAngularVelocity(Entity.ID, &value); }
		}

		/// <summary>The body's world position; setting it teleports the body.</summary>
		public Vector3 Translation
		{
			get { Vector3 v; InternalCalls.RigidBodyComponent_GetTranslation(Entity.ID, &v); return v; }
			set { InternalCalls.RigidBodyComponent_SetTranslation(Entity.ID, &value); }
		}

		/// <summary>The body's world rotation as Euler angles in radians; setting it teleports the body.</summary>
		public Vector3 Rotation
		{
			get { Vector3 v; InternalCalls.RigidBodyComponent_GetRotation(Entity.ID, &v); return v; }
			set { InternalCalls.RigidBodyComponent_SetRotation(Entity.ID, &value); }
		}

		/// <summary>The mass in kilograms.</summary>
		public float Mass
		{
			get => InternalCalls.RigidBodyComponent_GetMass(Entity.ID);
			set => InternalCalls.RigidBodyComponent_SetMass(Entity.ID, value);
		}

		/// <summary>Whether the body is asleep (at rest and not simulated until something wakes it).</summary>
		public bool IsSleeping => InternalCalls.RigidBodyComponent_IsSleeping(Entity.ID);

		/// <summary>Turns gravity on or off for this body.</summary>
		public void SetGravityEnabled(bool enabled) => InternalCalls.RigidBodyComponent_SetGravityEnabled(Entity.ID, enabled);
		/// <summary>Puts the body to sleep (true) or wakes it (false).</summary>
		public void SetSleepState(bool sleep) => InternalCalls.RigidBodyComponent_SetSleepState(Entity.ID, sleep);

		/// <summary>Pushes the body through its center of mass.</summary>
		/// <param name="force">The vector, in world space; its unit depends on <paramref name="mode"/>.</param>
		/// <param name="mode">How the vector is applied.</param>
		/// <param name="wake">Whether to wake the body if it is asleep.</param>
		public void AddForce(Vector3 force, ForceMode mode = ForceMode.Force, bool wake = true)
			=> InternalCalls.RigidBodyComponent_AddForce(Entity.ID, &force, mode, wake);

		/// <summary>Pushes the body at a world point, which can also spin it.</summary>
		/// <param name="force">The vector, in world space; its unit depends on <paramref name="mode"/>.</param>
		/// <param name="location">The world point to push at.</param>
		/// <param name="mode">How the vector is applied.</param>
		/// <param name="wake">Whether to wake the body if it is asleep.</param>
		public void AddForce(Vector3 force, Vector3 location, ForceMode mode = ForceMode.Force, bool wake = true)
			=> InternalCalls.RigidBodyComponent_AddForceAtLocation(Entity.ID, &force, &location, mode, wake);

		/// <summary>Applies a torque in newton-meters (world axes).</summary>
		/// <param name="wake">Whether to wake the body if it is asleep.</param>
		public void AddTorque(Vector3 torque, bool wake = true)
			=> InternalCalls.RigidBodyComponent_AddTorque(Entity.ID, &torque, wake);
	}

	/// <summary>
	/// A character that walks on the world instead of being pushed around by it (a Jolt virtual character): it climbs steps
	/// and slopes, rides moving platforms and stops at walls. It runs before each 3D physics step.
	/// </summary>
	public unsafe partial class CharacterControllerComponent : Component
	{
		/// <summary>Whether the character stands on something walkable.</summary>
		public bool IsGrounded => InternalCalls.CharacterControllerComponent_IsGrounded(Entity.ID);

		/// <summary>
		/// The character's velocity in meters per second. Setting it replaces the velocity for the next physics step.
		/// </summary>
		public Vector3 LinearVelocity
		{
			get { Vector3 v; InternalCalls.CharacterControllerComponent_GetLinearVelocity(Entity.ID, &v); return v; }
			set { InternalCalls.CharacterControllerComponent_SetLinearVelocity(Entity.ID, &value); }
		}

		/// <summary>
		/// Moves the character by this much (meters, world space) by the next physics step; call it every frame with
		/// <c>speed * ts</c>. While gravity is on only the horizontal part counts. In the air it is ignored unless the
		/// controller allows air control.
		/// </summary>
		public void Move(Vector3 displacement) => InternalCalls.CharacterControllerComponent_Move(Entity.ID, &displacement);
		/// <summary>Jumps on the next physics step, if the character is grounded.</summary>
		/// <param name="power">The upward speed in meters per second.</param>
		public void Jump(float power) => InternalCalls.CharacterControllerComponent_Jump(Entity.ID, power);
		/// <summary>Turns gravity on or off for the character (off: it flies).</summary>
		public void SetGravityEnabled(bool enabled) => InternalCalls.CharacterControllerComponent_SetGravityEnabled(Entity.ID, enabled);
	}

	/// <summary>A box shape for the entity's 3D rigid body or character.</summary>
	public unsafe partial class BoxColliderComponent : Component
	{
		/// <summary>Half the box's size on each axis.</summary>
		public Vector3 HalfSize
		{
			get { Vector3 v; InternalCalls.BoxColliderComponent_GetHalfSize(Entity.ID, &v); return v; }
			set { InternalCalls.BoxColliderComponent_SetHalfSize(Entity.ID, &value); }
		}

		/// <summary>The box's center relative to the entity.</summary>
		public Vector3 Offset
		{
			get { Vector3 v; InternalCalls.BoxColliderComponent_GetOffset(Entity.ID, &v); return v; }
			set { InternalCalls.BoxColliderComponent_SetOffset(Entity.ID, &value); }
		}
	}

	/// <summary>A sphere shape for the entity's 3D rigid body or character.</summary>
	public unsafe partial class SphereColliderComponent : Component
	{
		/// <summary>The radius.</summary>
		public float Radius
		{
			get => InternalCalls.SphereColliderComponent_GetRadius(Entity.ID);
			set => InternalCalls.SphereColliderComponent_SetRadius(Entity.ID, value);
		}

		/// <summary>The sphere's center relative to the entity.</summary>
		public Vector3 Offset
		{
			get { Vector3 v; InternalCalls.SphereColliderComponent_GetOffset(Entity.ID, &v); return v; }
			set { InternalCalls.SphereColliderComponent_SetOffset(Entity.ID, &value); }
		}
	}

	/// <summary>A capsule shape (along Y) for the entity's 3D rigid body or character.</summary>
	public unsafe partial class CapsuleColliderComponent : Component
	{
		/// <summary>The radius of the capsule's cylinder and caps.</summary>
		public float Radius
		{
			get => InternalCalls.CapsuleColliderComponent_GetRadius(Entity.ID);
			set => InternalCalls.CapsuleColliderComponent_SetRadius(Entity.ID, value);
		}

		/// <summary>Half the height of the cylinder part, without the caps.</summary>
		public float HalfHeight
		{
			get => InternalCalls.CapsuleColliderComponent_GetHalfHeight(Entity.ID);
			set => InternalCalls.CapsuleColliderComponent_SetHalfHeight(Entity.ID, value);
		}

		/// <summary>The capsule's center relative to the entity.</summary>
		public Vector3 Offset
		{
			get { Vector3 v; InternalCalls.CapsuleColliderComponent_GetOffset(Entity.ID, &v); return v; }
			set { InternalCalls.CapsuleColliderComponent_SetOffset(Entity.ID, &value); }
		}
	}

	/// <summary>What a surface is made of, for ray-traced acoustics and surface sounds.</summary>
	public enum AcousticMaterial
	{
		Default = 0,
		Brick = 1,
		Carpet = 2,
		Cloth = 3,
		Concrete = 4,
		ConcretePolished = 5,
		Dirt = 6,
		Glass = 7,
		Grass = 8,
		Gravel = 9,
		Marble = 10,
		Metal = 11,
		Plaster = 12,
		Plastic = 13,
		Rock = 14,
		Snow = 15,
		Soil = 16,
		Water = 17,
		Wood = 18,
		WoodThin = 19,
		Ceramic = 20,
		Rubber = 21,
		Foliage = 22,
	}

	/// <summary>A collider shaped like a mesh; also acoustic geometry.</summary>
	public unsafe partial class MeshColliderComponent : Component
	{
		/// <summary>How the mesh takes part in ray-traced acoustics. Main thread only.</summary>
		public AcousticGeometryMode AcousticMotion
		{
			get { Audio.RequireMainThread(); return (AcousticGeometryMode)InternalCalls.Audio_MeshGetMotion(Entity.ID); }
			set
			{
				Audio.RequireMainThread();
				if (!InternalCalls.Audio_MeshSetMotion(Entity.ID, (int)value))
					throw new ArgumentOutOfRangeException(nameof(value));
			}
		}
		/// <summary>Surface override, or this collider's authored acoustic material.</summary>
		public AcousticMaterial Material => (AcousticMaterial)InternalCalls.Audio_GetSurfaceMaterial(Entity.ID);
	}

	/// <summary>Overrides the acoustic material and surface sounds of the entity's colliders.</summary>
	public unsafe class AudioSurfaceComponent : Component
	{
		/// <summary>Authored surface tag used by acoustic geometry.</summary>
		public AcousticMaterial Material => (AcousticMaterial)InternalCalls.Audio_GetSurfaceMaterial(Entity.ID);
	}
	/// <summary>How a 3D Sound gets quieter with distance.</summary>
	public enum SoundAttenuation
	{
		/// <summary>The same volume at any distance.</summary>
		None,
		/// <summary>Falls off like a real source, and holds its last value past the maximum distance.</summary>
		Inverse,
		/// <summary>Falls evenly to silence at the maximum distance.</summary>
		Linear
	}

	/// <summary>Plays a Sound from the entity.</summary>
	public unsafe class AudioSourceComponent : Component
	{
		/// <summary>Voice priority: 0 is highest, 256 is lowest.</summary>
		public int Priority
		{
			get { Audio.RequireMainThread(); return InternalCalls.Audio_SourceGetPriority(Entity.ID); }
			set
			{
				Audio.RequireMainThread();
				if (!InternalCalls.Audio_SourceSetPriority(Entity.ID, value))
					throw new ArgumentOutOfRangeException(nameof(value));
			}
		}
		private float GetSpatial(int field)
		{
			Audio.RequireMainThread();
			return InternalCalls.Audio_SourceGetSpatial(Entity.ID, field);
		}
		private void SetSpatial(int field, float value)
		{
			Audio.RequireMainThread();
			Audio.Finite(value);
			if (!InternalCalls.Audio_SourceSetSpatial(Entity.ID, field, value))
				throw new ArgumentOutOfRangeException(nameof(value), "Invalid 3D sound setting or unavailable component.");
		}
		/// <summary>Whether this source uses its own 3D settings instead of its Sound's. Setting any of the
		/// properties below turns it on, starting from the Sound's; false goes back to the Sound's.</summary>
		public bool OverrideSpatial { get => GetSpatial(0) != 0; set => SetSpatial(0, value ? 1 : 0); }
		/// <summary>True: heard from the entity's position. False: 2D, the same everywhere.</summary>
		public bool Is3D { get => GetSpatial(1) != 0; set => SetSpatial(1, value ? 1 : 0); }
		/// <summary>How it gets quieter with distance.</summary>
		public SoundAttenuation Attenuation { get => (SoundAttenuation)(int)GetSpatial(2); set => SetSpatial(2, (int)value); }
		/// <summary>Full volume up to this many meters. Above 0 and at most <see cref="MaxDistance"/>.</summary>
		public float MinDistance { get => GetSpatial(3); set => SetSpatial(3, value); }
		/// <summary>Attenuation stops at this many meters. At least <see cref="MinDistance"/>.</summary>
		public float MaxDistance { get => GetSpatial(4); set => SetSpatial(4, value); }
		/// <summary>How quickly it falls off; 1 is natural.</summary>
		public float Rolloff { get => GetSpatial(5); set => SetSpatial(5, value); }
		/// <summary>How much movement bends the pitch, 0 to 5: 1 is natural, 0 is off.</summary>
		public float Doppler { get => GetSpatial(6); set => SetSpatial(6, value); }
		/// <summary>Full volume inside this many degrees along the entity's forward (-Z); 360 is no cone. At
		/// most <see cref="ConeOuterAngle"/>.</summary>
		public float ConeInnerAngle { get => GetSpatial(7); set => SetSpatial(7, value); }
		/// <summary><see cref="ConeOuterVolume"/> beyond this many degrees, a blend in between.</summary>
		public float ConeOuterAngle { get => GetSpatial(8); set => SetSpatial(8, value); }
		/// <summary>Volume outside the cone, 0 to 1.</summary>
		public float ConeOuterVolume { get => GetSpatial(9); set => SetSpatial(9, value); }
		/// <summary>Release instances beyond every listener's authored event range.
		/// Loops suspend and resume; inaudible one-shots are discarded. Default false.</summary>
		public bool DistanceCulling
		{
			get { Audio.RequireMainThread(); return InternalCalls.Audio_SourceGetCulling(Entity.ID); }
			set { Audio.RequireMainThread(); InternalCalls.Audio_SourceSetCulling(Entity.ID, value); }
		}
		/// <summary>Whether <see cref="DistanceCulling"/> has released the event right now. Main thread only.</summary>
		public bool IsCulled
		{
			get { Audio.RequireMainThread(); return InternalCalls.Audio_SourceIsCulled(Entity.ID); }
		}
		/// <summary>Low-frequency occlusion applied to this source's Occlusion parameter this frame:
		/// 1 is a clear path, 0 fully blocked. 1 outside Play and while culled. Read-only; useful for
		/// gameplay such as AI hearing.</summary>
		public float OcclusionGain
		{
			get { Audio.RequireMainThread(); return InternalCalls.Audio_SourceGetOcclusion(Entity.ID); }
		}
		/// <summary>Whether the event is playing.</summary>
		public bool IsPlaying => InternalCalls.Audio_SourceIsPlaying(Entity.ID);
		/// <summary>Pauses or resumes the event from the script, on top of the scene's pause.</summary>
		public bool IsPaused
		{
			get => InternalCalls.Audio_SourceIsPaused(Entity.ID);
			set => InternalCalls.Audio_SourceSetPaused(Entity.ID, value);
		}
		/// <summary>Volume multiplier on top of the event's authored volume (1 is unchanged).</summary>
		public float Volume
		{
			get => InternalCalls.Audio_SourceGetVolume(Entity.ID);
			set { Audio.Finite(value); InternalCalls.Audio_SourceSetVolume(Entity.ID, value); }
		}
		/// <summary>Pitch multiplier (1 is unchanged).</summary>
		public float Pitch
		{
			get => InternalCalls.Audio_SourceGetPitch(Entity.ID);
			set { Audio.Finite(value); InternalCalls.Audio_SourceSetPitch(Entity.ID, value); }
		}
		/// <summary>Starts the event.</summary>
		public void Play() => InternalCalls.Audio_SourcePlay(Entity.ID);
		/// <summary>Stops the event.</summary>
		/// <param name="allowFadeOut">True lets the event's authored fade-out play; false cuts it.</param>
		public void Stop(bool allowFadeOut = true) => InternalCalls.Audio_SourceStop(Entity.ID, allowFadeOut);
		/// <summary>Stops the event at once and starts it again.</summary>
		public void Restart() { Stop(false); Play(); }
		private void RequireEvent()
		{
			if (!InternalCalls.Audio_SourceHasEvent(Entity.ID))
				throw new System.InvalidOperationException("This operation requires an assigned Studio event.");
		}
		/// <summary>Sets one of the event's parameters.</summary>
		/// <exception cref="System.InvalidOperationException">No event is assigned.</exception>
		public void SetParameter(string name, float value)
		{
			RequireEvent(); Audio.Finite(value);
			using NativeString parameter = Audio.String(name);
			InternalCalls.Audio_SourceSetParameter(Entity.ID, parameter, value);
		}
		/// <summary>Reads one of the event's parameters.</summary>
		/// <exception cref="System.InvalidOperationException">No event is assigned.</exception>
		public float GetParameter(string name)
		{
			RequireEvent();
			using NativeString parameter = Audio.String(name);
			return InternalCalls.Audio_SourceGetParameter(Entity.ID, parameter);
		}
		/// <summary>Sets a labeled parameter by its label.</summary>
		/// <exception cref="System.InvalidOperationException">No event is assigned.</exception>
		public void SetParameterLabel(string name, string label)
		{
			RequireEvent();
			using NativeString parameter = Audio.String(name);
			using NativeString nativeLabel = Audio.String(label);
			InternalCalls.Audio_SourceSetParameterLabel(Entity.ID, parameter, nativeLabel);
		}
		/// <summary>The Sound this source plays; setting it takes effect on the next <see cref="Play"/>.</summary>
		public Sound? Sound
		{
			get { ulong handle = InternalCalls.Audio_SourceGetSound(Entity.ID); return handle == 0 ? null : new Sound(handle); }
			set => SetSound(Audio.SoundReference(value!));
		}
		/// <summary>Assigns a different Sound by its path relative to Assets (<c>"Audio/Sounds/Fart"</c>); it plays on
		/// the next <see cref="Play"/>. An unknown path leaves the current Sound.</summary>
		public void SetSound(string soundPath)
		{
			using NativeString reference = Audio.String(soundPath);
			InternalCalls.Audio_SourceSetEvent(Entity.ID, reference);
		}
		/// <summary>FMOD events are gone; use <see cref="SetSound(string)"/> or <see cref="Sound"/>.</summary>
		[System.Obsolete("FMOD events are gone: use SetSound(path) or the Sound property.", true)]
		public void SetEvent(string guidOrPath) => SetSound(guidOrPath);
		/// <summary>The event's timeline position in milliseconds; setting it seeks.</summary>
		/// <exception cref="System.InvalidOperationException">No event is assigned.</exception>
		public int TimelinePosition
		{
			get { RequireEvent(); return InternalCalls.Audio_SourceGetTimeline(Entity.ID); }
			set
			{
				RequireEvent();
				if (value < 0) throw new System.ArgumentOutOfRangeException(nameof(value));
				InternalCalls.Audio_SourceSetTimeline(Entity.ID, value);
			}
		}
	}

	/// <summary>
	/// Where the game hears from. Up to eight listeners (split screen) are blended by <see cref="Weight"/>; ray-traced
	/// acoustics use the heaviest one.
	/// </summary>
	public unsafe class AudioListenerComponent : Component
	{
		/// <summary>Whether this listener is in use.</summary>
		public bool Active
		{
			get => InternalCalls.Audio_ListenerGetActive(Entity.ID);
			set => InternalCalls.Audio_ListenerSetActive(Entity.ID, value);
		}
		/// <summary>The listener slot, 0 to 7.</summary>
		public int ListenerIndex
		{
			get => InternalCalls.Audio_ListenerGetIndex(Entity.ID);
			set
			{
				if (value < 0 || value > 7) throw new System.ArgumentOutOfRangeException(nameof(value));
				InternalCalls.Audio_ListenerSetIndex(Entity.ID, value);
			}
		}
		/// <summary>How much this listener counts when blending listeners, 0 to 1.</summary>
		public float Weight
		{
			get => InternalCalls.Audio_ListenerGetWeight(Entity.ID);
			set { Audio.Finite(value); InternalCalls.Audio_ListenerSetWeight(Entity.ID, value); }
		}
		/// <summary>Whether distance attenuation is measured from <see cref="AttenuationTarget"/>.</summary>
		public bool UseAttenuationTarget
		{
			get => InternalCalls.Audio_ListenerGetUseTarget(Entity.ID);
			set => InternalCalls.Audio_ListenerSetUseTarget(Entity.ID, value);
		}
		/// <summary>
		/// The entity distance attenuation is measured from (a third-person character, say) while the listener stays on the
		/// camera, or null.
		/// </summary>
		public Entity? AttenuationTarget
		{
			get { ulong id = InternalCalls.Audio_ListenerGetTarget(Entity.ID); return id == 0 ? null : new Entity(id); }
			set => InternalCalls.Audio_ListenerSetTarget(Entity.ID, value?.ID ?? 0);
		}
	}
}


namespace Lux
{
	/// <summary>The shape of an <see cref="AudioZoneComponent"/>.</summary>
	public enum AudioZoneShape { Box, Sphere, Collider }

	/// <summary>Scene-owned ambience and snapshot zone. Properties are main-thread only.
	/// Collider mode uses one box, sphere or capsule on this entity; its dimensions override the zone's.</summary>
	public unsafe class AudioZoneComponent : Component
	{
		private float Get(int field)
		{
			Audio.RequireMainThread();
			return InternalCalls.Audio_ZoneGetScalar(Entity.ID, field);
		}
		private void Set(int field, float value)
		{
			Audio.RequireMainThread();
			Audio.Finite(value);
			if (!InternalCalls.Audio_ZoneSetScalar(Entity.ID, field, value))
				throw new ArgumentOutOfRangeException(nameof(value), "Invalid audio zone setting or unavailable component.");
		}
		/// <summary>Whether the zone is active.</summary>
		public new bool Enabled { get => Get(0) != 0; set => Set(0, value ? 1 : 0); }
		/// <summary>The zone's shape.</summary>
		public AudioZoneShape Shape { get => (AudioZoneShape)(int)Get(1); set => Set(1, (int)value); }
		/// <summary>Higher-priority zones claim the listener first where zones overlap.</summary>
		public float Priority { get => Get(2); set => Set(2, value); }
		/// <summary>Distance in meters over which the zone fades in at its edge.</summary>
		public float BlendDistance { get => Get(3); set => Set(3, value); }
		/// <summary>Seconds the zone takes to fade its ambience and snapshot in or out.</summary>
		public float FadeTime { get => Get(4); set => Set(4, value); }
		/// <summary>Ambience volume multiplier.</summary>
		public float Volume { get => Get(5); set => Set(5, value); }
		/// <summary>The radius of a sphere zone.</summary>
		public float Radius { get => Get(6); set => Set(6, value); }
		/// <summary>How much the zone is active right now, 0 to 1.</summary>
		public float Weight => Get(7);
		private Vector3 GetVector(bool extents)
		{
			Audio.RequireMainThread();
			Vector3 result;
			InternalCalls.Audio_ZoneGetVector(Entity.ID, extents, &result);
			return result;
		}
		private void SetVector(bool extents, Vector3 value)
		{
			Audio.RequireMainThread();
			if (!InternalCalls.Audio_ZoneSetVector(Entity.ID, extents, &value))
				throw new ArgumentOutOfRangeException(nameof(value), "Zone vectors must be finite; half extents must be positive.");
		}
		/// <summary>The zone's center relative to the entity.</summary>
		public Vector3 Offset { get => GetVector(false); set => SetVector(false, value); }
		/// <summary>Half the size of a box zone.</summary>
		public Vector3 HalfExtents { get => GetVector(true); set => SetVector(true, value); }
		private void SetEvent(bool snapshot, string reference)
		{
			Audio.RequireMainThread();
			ArgumentNullException.ThrowIfNull(reference);
			using NativeString text = reference;
			if (!InternalCalls.Audio_ZoneSetEvent(Entity.ID, snapshot, text))
				throw new InvalidOperationException("Zone reference is unavailable or has the wrong type. Check the Sound or snapshot and the Audio log.");
		}
		/// <summary>Assigns a looping Sound by its path relative to Assets; an empty string clears it.</summary>
		public void SetAmbience(string soundPath) => SetEvent(false, soundPath);
		/// <summary>Assigns a looping Sound as the zone's ambience.</summary>
		public void SetAmbience(Sound sound) => SetEvent(false, Audio.SoundReference(sound));
		/// <summary>Assigns a mixer snapshot by its ID; an empty string clears it.</summary>
		public void SetSnapshot(string reference) => SetEvent(true, reference);
	}
}

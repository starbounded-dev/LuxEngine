// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "ParticleGraph.h"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

// Particles (docs/PARTICLES_PLAN.md). The simulation is pure code over plain data: no registry, no GPU, any thread, so it is
// checked headless. A scene owns one State per particle component and steps it with fixed 1/60 s steps from a seeded random
// generator, so the same settings, seed and elapsed time always give the same particles.
namespace Lux::Particles
{
	// A value over a particle's life (t from 0 to 1) as up to eight keys joined by straight lines.
	struct Curve
	{
		static constexpr uint32_t MaxKeys = 8;
		struct Key { float T = 0.0f; float Value = 1.0f; };

		std::array<Key, MaxKeys> Keys{};
		uint32_t Count = 1;

		Curve() = default;
		explicit Curve(float constant) { Keys[0] = { 0.0f, constant }; }
		static Curve Linear(float from, float to) { Curve c; c.Keys[0] = { 0.0f, from }; c.Keys[1] = { 1.0f, to }; c.Count = 2; return c; }

		float Evaluate(float t) const;
		// Adds a key in time order; false when full. Keys at the same time replace each other.
		bool Add(float t, float value);
		// Removes a key; false for the only key.
		bool Remove(uint32_t index);
		bool operator==(const Curve& other) const;
	};

	// A color (with alpha) over a particle's life.
	struct Gradient
	{
		static constexpr uint32_t MaxKeys = 8;
		struct Key { float T = 0.0f; glm::vec4 Color{ 1.0f }; };

		std::array<Key, MaxKeys> Keys{};
		uint32_t Count = 1;

		Gradient() = default;
		explicit Gradient(const glm::vec4& constant) { Keys[0] = { 0.0f, constant }; }
		static Gradient Fade(const glm::vec4& color) { Gradient g; g.Keys[0] = { 0.0f, color }; g.Keys[1] = { 1.0f, { color.r, color.g, color.b, 0.0f } }; g.Count = 2; return g; }

		glm::vec4 Evaluate(float t) const;
		bool Add(float t, const glm::vec4& color);
		bool Remove(uint32_t index);
		bool operator==(const Gradient& other) const;
	};

	struct Range
	{
		float Min = 1.0f;
		float Max = 1.0f;
		bool operator==(const Range&) const = default;
	};

	enum class Shape : uint8_t { Cone = 0, Sphere, Box };
	enum class Blend : uint8_t { Alpha = 0, Additive, Premultiplied };
	enum class RenderMode : uint8_t { Billboard3D = 0, Sprite2D, Mesh };
	enum class FrameMode : uint8_t { OverLife = 0, Random };

	// Particles released at one moment, repeated Cycles times Interval seconds apart.
	struct Burst
	{
		float Time = 0.0f;
		uint16_t Count = 10;
		uint16_t Cycles = 1;
		float Interval = 0.1f;
		bool operator==(const Burst&) const = default;
	};

	// Points of a particle's path kept for its trail (ParticleRecords.glslh TRAIL_POINTS).
	constexpr uint32_t TrailPoints = 16;

	struct Settings
	{
		static constexpr uint32_t MaxBursts = 4;
		static constexpr uint32_t HardMaxParticles = 20000;

		bool Looping = true;
		float Duration = 5.0f;
		bool Prewarm = false;

		float Rate = 20.0f; // particles per second
		std::array<Burst, MaxBursts> Bursts{};
		uint32_t BurstCount = 0;
		uint32_t MaxParticles = 1000;

		Range Lifetime{ 1.0f, 2.0f };   // seconds
		Range Speed{ 2.0f, 4.0f };      // units per second
		Range Size{ 0.2f, 0.3f };       // units
		Range Rotation{ 0.0f, 0.0f };   // degrees at birth
		Range AngularVelocity{ 0.0f, 0.0f }; // degrees per second

		Shape EmitShape = Shape::Cone;
		float ConeAngle = 25.0f;        // degrees from +Y (180 is every direction)
		float Radius = 0.0f;            // cone base radius, sphere radius
		glm::vec3 BoxSize{ 1.0f };

		glm::vec3 Gravity{ 0.0f, -9.81f, 0.0f };
		float Drag = 0.0f;              // 1/s
		float TrailLength = 0.0f;       // seconds of its path drawn behind each particle, 0: none (billboards and sprites)
		bool Collision = false;         // bounces off colliders; a 3D GPU system also off what the camera sees
		float Bounce = 0.4f;            // part of the speed kept by a bounce
		float Friction = 0.0f;          // Coulomb friction of a contact, 0 slides freely
		float Mass = 1.0f;              // drag, wind and attraction move a heavy particle less; gravity does not care
		glm::vec3 Wind{ 0.0f };         // the air's velocity in world space, felt through Drag
		float Attraction = 0.0f;        // force towards the attractor, negative pushes away
		glm::vec3 AttractorOffset{ 0.0f }; // the attractor, from the emitter, in world axes
		bool WorldSpace = true;         // particles stay where they were released when the emitter moves

		glm::vec4 StartColor{ 1.0f };
		Gradient ColorOverLife = Gradient::Fade(glm::vec4(1.0f));
		Curve SizeOverLife = Curve(1.0f);
		Curve SpeedOverLife = Curve(1.0f);

		// A texture sheet of TilesX by TilesY frames, frame 0 at the top left.
		uint32_t TilesX = 1;
		uint32_t TilesY = 1;
		FrameMode Frames = FrameMode::OverLife;
		float FrameCycles = 1.0f;       // OverLife: times the sheet plays during a life

		Blend BlendMode = Blend::Alpha;
		float SoftDistance = 0.5f;      // 3D: units over which a particle fades out against geometry
		RenderMode Mode = RenderMode::Billboard3D;
		float MeshRoughness = 0.6f;     // Mesh mode's surface
		float MeshMetalness = 0.0f;

		bool operator==(const Settings&) const;
	};

	// What the renderer draws for one particle: 48 bytes, the vertex-stream layout of the 3D pass.
	struct Instance
	{
		glm::vec3 Position{ 0.0f }; // world space
		float Rotation = 0.0f;      // radians
		glm::vec2 Size{ 0.0f };
		uint32_t ColorRG = 0;       // half floats: red, green
		uint32_t ColorBA = 0;       // half floats: blue, alpha
		glm::vec4 UVRect{ 0.0f, 0.0f, 1.0f, 1.0f }; // u0 v0 u1 v1, v up

		glm::vec4 GetColor() const;
		void SetColor(const glm::vec4& color);
	};
	static_assert(sizeof(Instance) == 48, "Instance is a vertex stream: keep it 48 bytes");

	// A collider the particles bounce off, as ParticleSimulate.glsl reads it (5 vec4). A sphere is a capsule of half height 0.
	struct Collider
	{
		glm::vec4 Center{ 0.0f }; // xyz world; w 0 box, 1 capsule
		glm::vec4 AxisX{ 1.0f, 0.0f, 0.0f, 0.5f }; // unit axis; w half extent along it (capsule: radius)
		glm::vec4 AxisY{ 0.0f, 1.0f, 0.0f, 0.5f }; // w half extent (capsule: half height of the segment, along this axis)
		glm::vec4 AxisZ{ 0.0f, 0.0f, 1.0f, 0.5f };
		glm::vec4 VelocityBound{ 0.0f, 0.0f, 0.0f, 1.0f }; // xyz the body's velocity; w bounding radius

		static Collider Box(const glm::mat4& world, const glm::vec3& offset, const glm::vec3& halfSize);
		static Collider Capsule(const glm::mat4& world, const glm::vec3& offset, float radius, float halfHeight);
	};
	static_assert(sizeof(Collider) == 80);

	// Pushes a particle of `radius` out of the collider and reflects its velocity relative to the body.
	void Collide(const Collider& collider, float radius, float bounce, float friction, glm::vec3& position, glm::vec3& velocity);

	// GPU particles (3D billboards, and 2D systems when the project asks): each one's launch data in a ring, written
	// once. ParticleSimulate.glsl moves it, Particles.glsl draws it, so the CPU does nothing per live particle.
	struct GPURecord
	{
		glm::vec4 PositionBirth{ 0.0f };    // w: birth step
		glm::vec4 VelocityLifetime{ 0.0f }; // w: lifetime, seconds
		glm::vec4 RotationSize{ 0.0f };     // rotation, angular velocity, start size, frame seed (bits)
	};
	static_assert(sizeof(GPURecord) == 48);

	struct Ring
	{
		uint64_t Id = 0;                 // unique, so a renderer knows what it already uploaded
		std::vector<GPURecord> Records;  // slot = spawn number % size; large enough that a live one is never overwritten
		std::vector<uint32_t> Births;    // per step, over one longest lifetime
		std::vector<uint32_t> Deaths;
		uint64_t Written = 0;            // spawns since the ring was made
		uint32_t Step = 0;
		uint32_t Alive = 0;
		uint32_t InWindow = 0;           // newest spawns that can still be alive: what is drawn
	};

	// vec4s: what the shaders need besides the records (ParticleRecords.glslh): 36 of settings, then the graph's motion and
	// look programs at 2 vec4 an instruction.
	constexpr uint32_t GPUHeaderSize = 36 + 4 * GraphProgram::MaxInstructions;
	using GPUHeader = std::array<glm::vec4, GPUHeaderSize>;

	struct State
	{
		// One entry per live particle (structure of arrays; a dead one is replaced by the last).
		std::vector<glm::vec3> Position;
		std::vector<glm::vec3> Velocity;
		std::vector<float> Age;
		std::vector<float> Lifetime;
		std::vector<float> Rotation;        // radians
		std::vector<float> AngularVelocity; // radians per second
		std::vector<float> StartSize;
		std::vector<uint32_t> FrameSeed;    // picks the frame in Random mode
		std::vector<std::array<glm::vec3, TrailPoints>> Trail; // empty without trails: a ring of past positions

		std::shared_ptr<Ring> GPU; // set while this system is GPU-driven; the arrays above are then empty

		std::shared_ptr<const CompiledGraph> Program; // the component's particle graph, set by the owner; null without one
		float Elapsed = 0.0f;        // seconds simulated since the last Clear (the graph's Time)

		uint64_t Rng = 0;
		float Time = 0.0f;           // seconds into the emitter's duration
		float StepRemainder = 0.0f;  // time not yet covered by a fixed step
		float EmitAccumulator = 0.0f;
		std::array<uint16_t, Settings::MaxBursts> BurstCyclesDone{};
		bool Playing = true;         // false: paused, nothing moves or ages
		bool Emitting = true;        // false: nothing is released by rate or bursts (the particles in the air live out their life)
		bool Started = false;        // the first step has run (prewarm happens once)
		uint32_t Dropped = 0;        // releases refused by the particle limit since the last Clear

		uint32_t Count() const { return GPU ? GPU->Alive : static_cast<uint32_t>(Age.size()); }
	};

	constexpr float FixedStep = 1.0f / 60.0f;

	// How a trail is sampled: a point every Interval fixed steps, drawn as Segments pieces. Both 0 without a trail.
	struct TrailShape
	{
		uint32_t Interval = 0;
		uint32_t Segments = 0;
	};
	TrailShape GetTrailShape(const Settings& settings);

	// A new state whose random generator starts from the seed.
	State MakeState(uint32_t seed);

	// Removes every particle and rewinds the emitter. The seed is kept as the generator's current value.
	void Clear(State& state);

	// Advances by dt seconds in fixed steps (a long frame is cut to 0.25 s). `emitter` is the emitter's world matrix.
	// `gpu` keeps them in a GPU ring (State::GPU) instead of State's arrays; a change starts the system over.
	// `colliders` are what a system with Collision bounces off (the GPU reads its own copy of them).
	void Step(State& state, const Settings& settings, const glm::mat4& emitter, float dt, bool gpu = false, std::span<const Collider> colliders = {});

	// Starts releasing again, from the start of the emitter's duration when it had stopped or a one-shot had ended, and
	// resumes a paused system.
	void Play(State& state, const Settings& settings);

	// Stops releasing; the particles in the air live out their life.
	void Stop(State& state);

	// Releases count particles now, whatever the rate says (a script's Emit).
	void Emit(State& state, const Settings& settings, const glm::mat4& emitter, uint32_t count);

	// Runs a looping system through one duration so it starts full. Called once, from the first step.
	void Prewarm(State& state, const Settings& settings, const glm::mat4& emitter, std::span<const Collider> colliders = {});

	// The particles to draw. A 3D alpha system sorts back to front from viewPosition; a 2D system draws older particles
	// first; an additive system is not sorted. Appends to `out`.
	void Fill(const State& state, const Settings& settings, const glm::mat4& emitter, const glm::vec3& viewPosition, std::vector<Instance>& out);

	// The header of a GPU-driven system's region, as Particles.glsl reads it.
	GPUHeader MakeGPUHeader(const Ring& ring, const Settings& settings, const glm::mat4& emitter, const CompiledGraph* graph = nullptr);

	// The texture rectangle of frame `frame` of a TilesX by TilesY sheet, frame 0 at the top left, v up.
	glm::vec4 FrameUV(uint32_t tilesX, uint32_t tilesY, uint32_t frame);
}

// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "ParticleSystem.h"

#include <glm/gtc/constants.hpp>
#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <numeric>

namespace Lux::Particles
{
	namespace
	{
		uint32_t LifetimeSteps(float lifetime) { return static_cast<uint32_t>(std::ceil(std::max(0.01f, lifetime) / FixedStep)); }

		// Ring slots for a system: at most MaxParticles are born within its shortest lifetime, so this many spawns
		// cover its longest. 0: the ring would be too large (the system runs on the CPU).
		uint32_t RingCapacity(const Settings& s)
		{
			const uint32_t shortest = LifetimeSteps(s.Lifetime.Min);
			const uint32_t longest = std::max(LifetimeSteps(s.Lifetime.Max), shortest);
			const uint32_t spans = (longest + shortest - 1) / shortest;
			const uint64_t slots = static_cast<uint64_t>(std::min(s.MaxParticles, Settings::HardMaxParticles)) * spans;
			return slots > 4 * Settings::HardMaxParticles ? 0u : static_cast<uint32_t>(slots);
		}

		uint32_t RingWindow(const Settings& s) { return std::max(LifetimeSteps(s.Lifetime.Max), LifetimeSteps(s.Lifetime.Min)) + 2; }

		// splitmix64 to seed, xorshift64* to draw: small, fast, and the same on every platform.
		uint64_t SplitMix(uint64_t x)
		{
			x += 0x9E3779B97F4A7C15ull;
			x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
			x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
			return x ^ (x >> 31);
		}

		uint64_t NextBits(State& state)
		{
			uint64_t x = state.Rng;
			x ^= x >> 12;
			x ^= x << 25;
			x ^= x >> 27;
			state.Rng = x;
			return x * 0x2545F4914F6CDD1Dull;
		}

		float Next(State& state) { return static_cast<float>(NextBits(state) >> 40) * (1.0f / 16777216.0f); }
		float Between(State& state, const Range& range) { return range.Min + (range.Max - range.Min) * Next(state); }

		float SafeRatio(float age, float lifetime) { return lifetime > 0.0f ? std::clamp(age / lifetime, 0.0f, 1.0f) : 1.0f; }

		// The emitter's rotation without its scale.
		glm::mat3 RotationOf(const glm::mat4& m)
		{
			const auto axis = [](glm::vec3 v, const glm::vec3& fallback) { const float l = glm::length(v); return l > 1e-6f ? v / l : fallback; };
			return glm::mat3(axis(glm::vec3(m[0]), { 1, 0, 0 }), axis(glm::vec3(m[1]), { 0, 1, 0 }), axis(glm::vec3(m[2]), { 0, 0, 1 }));
		}

		void RemoveAt(State& s, size_t i)
		{
			const size_t last = s.Age.size() - 1;
			if (i != last)
			{
				s.Position[i] = s.Position[last];
				s.Velocity[i] = s.Velocity[last];
				s.Age[i] = s.Age[last];
				s.Lifetime[i] = s.Lifetime[last];
				s.Rotation[i] = s.Rotation[last];
				s.AngularVelocity[i] = s.AngularVelocity[last];
				s.StartSize[i] = s.StartSize[last];
				s.FrameSeed[i] = s.FrameSeed[last];
				if (!s.Trail.empty())
					s.Trail[i] = s.Trail[last];
			}
			if (!s.Trail.empty())
				s.Trail.pop_back();
			s.Position.pop_back();
			s.Velocity.pop_back();
			s.Age.pop_back();
			s.Lifetime.pop_back();
			s.Rotation.pop_back();
			s.AngularVelocity.pop_back();
			s.StartSize.pop_back();
			s.FrameSeed.pop_back();
		}

		void Spawn(State& state, const Settings& s, const glm::mat4& emitter, uint32_t count)
		{
			const uint32_t limit = std::min(s.MaxParticles, Settings::HardMaxParticles);
			const bool planar = s.Mode == RenderMode::Sprite2D;
			const glm::mat3 rotation = RotationOf(emitter);
			for (uint32_t n = 0; n < count; n++)
			{
				if (state.Count() >= limit)
				{
					state.Dropped += count - n;
					return;
				}

				glm::vec3 position{ 0.0f };
				glm::vec3 direction{ 0.0f, 1.0f, 0.0f };
				switch (s.EmitShape)
				{
					case Shape::Cone:
					{
						const float angle = glm::radians(std::clamp(s.ConeAngle, 0.0f, 180.0f));
						if (planar)
						{
							const float theta = (Next(state) * 2.0f - 1.0f) * angle;
							direction = { std::sin(theta), std::cos(theta), 0.0f };
							position.x = (Next(state) * 2.0f - 1.0f) * s.Radius;
						}
						else
						{
							const float cosTheta = 1.0f - Next(state) * (1.0f - std::cos(angle));
							const float sinTheta = std::sqrt(std::max(0.0f, 1.0f - cosTheta * cosTheta));
							const float phi = Next(state) * glm::two_pi<float>();
							direction = { sinTheta * std::cos(phi), cosTheta, sinTheta * std::sin(phi) };
							const float r = s.Radius * std::sqrt(Next(state));
							const float a = Next(state) * glm::two_pi<float>();
							position = { r * std::cos(a), 0.0f, r * std::sin(a) };
						}
						break;
					}
					case Shape::Sphere:
					{
						if (planar)
						{
							const float a = Next(state) * glm::two_pi<float>();
							direction = { std::cos(a), std::sin(a), 0.0f };
						}
						else
						{
							const float y = Next(state) * 2.0f - 1.0f;
							const float r = std::sqrt(std::max(0.0f, 1.0f - y * y));
							const float a = Next(state) * glm::two_pi<float>();
							direction = { r * std::cos(a), y, r * std::sin(a) };
						}
						position = direction * s.Radius;
						break;
					}
					case Shape::Box:
					{
						position = { (Next(state) - 0.5f) * s.BoxSize.x, (Next(state) - 0.5f) * s.BoxSize.y, planar ? 0.0f : (Next(state) - 0.5f) * s.BoxSize.z };
						break;
					}
				}

				const float speed = Between(state, s.Speed);
				glm::vec3 velocity = direction * speed;
				if (s.WorldSpace)
				{
					position = glm::vec3(emitter * glm::vec4(position, 1.0f));
					velocity = rotation * velocity;
				}

				const float lifetime = std::max(0.01f, Between(state, s.Lifetime));
				const float turn = glm::radians(Between(state, s.Rotation));
				const float spin = glm::radians(Between(state, s.AngularVelocity));
				const float size = std::max(0.0f, Between(state, s.Size));
				const uint32_t seed = static_cast<uint32_t>(NextBits(state) >> 32);
				float spawnSize = size, spawnLifetime = lifetime;
				if (const CompiledGraph* graph = state.Program.get(); graph && !graph->Spawn.Code.empty())
				{
					GraphRegisters r;
					Run(graph->Spawn, { 0.0f, lifetime, position, velocity, seed, state.Elapsed }, r);
					glm::vec3 offset(Output(graph->Spawn, r, 0, glm::vec4(0.0f)));
					glm::vec3 push(Output(graph->Spawn, r, 1, glm::vec4(0.0f)));
					if (s.WorldSpace)
					{
						offset = rotation * offset;
						push = rotation * push;
					}
					position += offset;
					velocity += push;
					// Lifetime stays inside the settings' range, which the GPU ring is sized from.
					if (graph->Spawn.Outputs[2] >= 0)
						spawnLifetime = std::max(0.01f, glm::mix(s.Lifetime.Min, s.Lifetime.Max, std::clamp(Output(graph->Spawn, r, 2, glm::vec4(0.0f)).x, 0.0f, 1.0f)));
					spawnSize *= std::max(0.0f, Output(graph->Spawn, r, 3, glm::vec4(1.0f)).x);
					if (planar)
						position.z = s.WorldSpace ? emitter[3].z : 0.0f;
				}
				if (Ring* ring = state.GPU.get())
				{
					const uint32_t window = static_cast<uint32_t>(ring->Births.size());
					ring->Records[ring->Written % ring->Records.size()] = { { position, static_cast<float>(ring->Step) }, { velocity, spawnLifetime },
						{ turn, spin, spawnSize, std::bit_cast<float>(seed) } };
					ring->Births[ring->Step % window]++;
					ring->Deaths[(ring->Step + std::min(LifetimeSteps(spawnLifetime), window - 1)) % window]++;
					ring->Written++;
					ring->InWindow++;
					ring->Alive++;
					continue;
				}
				state.Position.push_back(position);
				state.Velocity.push_back(velocity);
				state.Age.push_back(0.0f);
				state.Lifetime.push_back(spawnLifetime);
				state.Rotation.push_back(turn);
				state.AngularVelocity.push_back(spin);
				state.StartSize.push_back(spawnSize);
				state.FrameSeed.push_back(seed);
				if (s.TrailLength > 0.0f)
					state.Trail.emplace_back().fill(position);
			}
		}

		void StepOnce(State& state, const Settings& s, const glm::mat4& emitter, std::span<const Collider> colliders)
		{
			constexpr float dt = FixedStep;
			state.Elapsed += dt;
			const CompiledGraph* graph = state.Program.get();

			if (Ring* ring = state.GPU.get())
			{
				const uint32_t slot = ++ring->Step % static_cast<uint32_t>(ring->Births.size());
				ring->Alive -= ring->Deaths[slot];
				ring->InWindow -= ring->Births[slot]; // born one window ago
				ring->Deaths[slot] = ring->Births[slot] = 0;
			}

			const TrailShape trail = GetTrailShape(s);
			if (!trail.Segments)
				state.Trail.clear();
			else if (state.Trail.size() != state.Age.size())
			{
				// Trails turned on while particles were in the air: they start from where each one is.
				state.Trail.resize(state.Age.size());
				for (size_t i = 0; i < state.Age.size(); i++)
					state.Trail[i].fill(state.Position[i]);
			}

			// Age and retire.
			for (size_t i = 0; i < state.Age.size();)
			{
				state.Age[i] += dt;
				if (state.Age[i] >= state.Lifetime[i])
					RemoveAt(state, i);
				else
					i++;
			}

			// Move.
			// Forces are in world space; a local system moves in the emitter's. Gravity stays in the system's own space.
			const float mass = std::max(s.Mass, 0.001f);
			const float dragScale = std::max(0.0f, 1.0f - s.Drag / mass * dt);
			const glm::mat4 toSim = s.WorldSpace ? glm::mat4(1.0f) : glm::inverse(emitter);
			const glm::vec3 wind = glm::mat3(toSim) * s.Wind;
			const glm::vec3 attractor = glm::vec3(toSim * glm::vec4(glm::vec3(emitter[3]) + s.AttractorOffset, 1.0f));
			for (size_t i = 0; i < state.Age.size(); i++)
			{
				const float t = SafeRatio(state.Age[i], state.Lifetime[i]);
				glm::vec3& velocity = state.Velocity[i];
				glm::vec3& position = state.Position[i];
				velocity = wind + (velocity - wind) * dragScale + s.Gravity * dt;
				if (s.Attraction != 0.0f)
				{
					const glm::vec3 to = attractor - position;
					const float distance = glm::length(to);
					if (distance > 1e-4f)
						velocity += to / distance * (s.Attraction / mass * dt);
				}
				if (graph && graph->Motion.Outputs[0] >= 0)
				{
					GraphRegisters r;
					Run(graph->Motion, { state.Age[i], state.Lifetime[i], position, velocity, state.FrameSeed[i], state.Elapsed }, r);
					velocity += glm::vec3(Output(graph->Motion, r, 0, glm::vec4(0.0f))) * dt;
				}
				position += velocity * (s.SpeedOverLife.Evaluate(t) * dt);
				state.Rotation[i] += state.AngularVelocity[i] * dt;

				if (s.Collision && !colliders.empty())
				{
				glm::vec3 p = s.WorldSpace ? position : glm::vec3(emitter * glm::vec4(position, 1.0f));
				glm::vec3 v = s.WorldSpace ? velocity : glm::mat3(emitter) * velocity;
				const float radius = state.StartSize[i] * 0.5f;
				for (const Collider& collider : colliders)
					Collide(collider, radius, s.Bounce, s.Friction, p, v);
				position = s.WorldSpace ? p : glm::vec3(toSim * glm::vec4(p, 1.0f));
				velocity = s.WorldSpace ? v : glm::mat3(toSim) * v;
				}

				if (trail.Segments)
				{
					const uint32_t since = static_cast<uint32_t>(std::lround(state.Age[i] / dt));
					if (since % trail.Interval == 0)
						state.Trail[i][(since / trail.Interval) % TrailPoints] = position;
				}
			}

			// Release.
			const float before = state.Time;
			state.Time += dt;
			const bool emitting = state.Emitting && (s.Looping || before < s.Duration);
			if (emitting)
			{
				float rate = s.Rate;
				if (graph && graph->Rate.Outputs[0] >= 0)
				{
					GraphRegisters r;
					Run(graph->Rate, { 0.0f, 1.0f, glm::vec3(emitter[3]), glm::vec3(0.0f), 0u, state.Elapsed }, r);
					rate *= std::min(Output(graph->Rate, r, 0, glm::vec4(1.0f)).x, 1000.0f);
				}
				state.EmitAccumulator += std::max(0.0f, rate) * dt;
				const uint32_t whole = static_cast<uint32_t>(state.EmitAccumulator);
				state.EmitAccumulator -= static_cast<float>(whole);
				Spawn(state, s, emitter, whole);

				for (uint32_t b = 0; b < std::min(s.BurstCount, Settings::MaxBursts); b++)
				{
					const Burst& burst = s.Bursts[b];
					uint16_t& done = state.BurstCyclesDone[b];
					while (done < burst.Cycles && state.Time >= burst.Time + static_cast<float>(done) * burst.Interval && burst.Time + static_cast<float>(done) * burst.Interval < s.Duration + 1e-4f)
					{
						Spawn(state, s, emitter, burst.Count);
						done++;
					}
				}
			}
			if (s.Looping && s.Duration > 0.0f && state.Time >= s.Duration)
			{
				state.Time -= s.Duration;
				state.BurstCyclesDone.fill(0);
			}
		}
	}

	// ---- Curve, Gradient ----------------------------------------------------------------------------------------------

	float Curve::Evaluate(float t) const
	{
		if (Count <= 1)
			return Keys[0].Value;
		if (t <= Keys[0].T)
			return Keys[0].Value;
		for (uint32_t i = 1; i < Count; i++)
		{
			if (t <= Keys[i].T)
			{
				const float span = Keys[i].T - Keys[i - 1].T;
				const float f = span > 1e-6f ? (t - Keys[i - 1].T) / span : 1.0f;
				return Keys[i - 1].Value + (Keys[i].Value - Keys[i - 1].Value) * f;
			}
		}
		return Keys[Count - 1].Value;
	}

	bool Curve::Add(float t, float value)
	{
		t = std::clamp(t, 0.0f, 1.0f);
		for (uint32_t i = 0; i < Count; i++)
		{
			if (std::abs(Keys[i].T - t) < 1e-5f)
			{
				Keys[i].Value = value;
				return true;
			}
		}
		if (Count >= MaxKeys)
			return false;
		uint32_t at = Count;
		while (at > 0 && Keys[at - 1].T > t)
		{
			Keys[at] = Keys[at - 1];
			at--;
		}
		Keys[at] = { t, value };
		Count++;
		return true;
	}

	bool Curve::Remove(uint32_t index)
	{
		if (Count <= 1 || index >= Count)
			return false;
		for (uint32_t i = index; i + 1 < Count; i++)
			Keys[i] = Keys[i + 1];
		Count--;
		return true;
	}

	bool Curve::operator==(const Curve& other) const
	{
		if (Count != other.Count)
			return false;
		for (uint32_t i = 0; i < Count; i++)
			if (Keys[i].T != other.Keys[i].T || Keys[i].Value != other.Keys[i].Value)
				return false;
		return true;
	}

	glm::vec4 Gradient::Evaluate(float t) const
	{
		if (Count <= 1 || t <= Keys[0].T)
			return Keys[0].Color;
		for (uint32_t i = 1; i < Count; i++)
		{
			if (t <= Keys[i].T)
			{
				const float span = Keys[i].T - Keys[i - 1].T;
				const float f = span > 1e-6f ? (t - Keys[i - 1].T) / span : 1.0f;
				return glm::mix(Keys[i - 1].Color, Keys[i].Color, f);
			}
		}
		return Keys[Count - 1].Color;
	}

	bool Gradient::Add(float t, const glm::vec4& color)
	{
		t = std::clamp(t, 0.0f, 1.0f);
		for (uint32_t i = 0; i < Count; i++)
		{
			if (std::abs(Keys[i].T - t) < 1e-5f)
			{
				Keys[i].Color = color;
				return true;
			}
		}
		if (Count >= MaxKeys)
			return false;
		uint32_t at = Count;
		while (at > 0 && Keys[at - 1].T > t)
		{
			Keys[at] = Keys[at - 1];
			at--;
		}
		Keys[at] = { t, color };
		Count++;
		return true;
	}

	bool Gradient::Remove(uint32_t index)
	{
		if (Count <= 1 || index >= Count)
			return false;
		for (uint32_t i = index; i + 1 < Count; i++)
			Keys[i] = Keys[i + 1];
		Count--;
		return true;
	}

	bool Gradient::operator==(const Gradient& other) const
	{
		if (Count != other.Count)
			return false;
		for (uint32_t i = 0; i < Count; i++)
			if (Keys[i].T != other.Keys[i].T || Keys[i].Color != other.Keys[i].Color)
				return false;
		return true;
	}

	bool Settings::operator==(const Settings& o) const
	{
		if (BurstCount != o.BurstCount)
			return false;
		for (uint32_t i = 0; i < std::min(BurstCount, MaxBursts); i++)
			if (!(Bursts[i] == o.Bursts[i]))
				return false;
		return Looping == o.Looping && Duration == o.Duration && Prewarm == o.Prewarm && Rate == o.Rate && MaxParticles == o.MaxParticles
			&& Lifetime == o.Lifetime && Speed == o.Speed && Size == o.Size && Rotation == o.Rotation && AngularVelocity == o.AngularVelocity
			&& EmitShape == o.EmitShape && ConeAngle == o.ConeAngle && Radius == o.Radius && BoxSize == o.BoxSize && Gravity == o.Gravity
			&& TrailLength == o.TrailLength && Drag == o.Drag && Collision == o.Collision && Bounce == o.Bounce && Friction == o.Friction && Mass == o.Mass
			&& Wind == o.Wind && Attraction == o.Attraction && AttractorOffset == o.AttractorOffset && WorldSpace == o.WorldSpace && StartColor == o.StartColor && ColorOverLife == o.ColorOverLife
			&& SizeOverLife == o.SizeOverLife && SpeedOverLife == o.SpeedOverLife && TilesX == o.TilesX && TilesY == o.TilesY && Frames == o.Frames
			&& FrameCycles == o.FrameCycles && BlendMode == o.BlendMode && SoftDistance == o.SoftDistance && Mode == o.Mode
			&& MeshRoughness == o.MeshRoughness && MeshMetalness == o.MeshMetalness;
	}

	// ---- Instance -----------------------------------------------------------------------------------------------------

	glm::vec4 Instance::GetColor() const
	{
		return { glm::unpackHalf2x16(ColorRG), glm::unpackHalf2x16(ColorBA) };
	}

	void Instance::SetColor(const glm::vec4& color)
	{
		ColorRG = glm::packHalf2x16({ color.r, color.g });
		ColorBA = glm::packHalf2x16({ color.b, color.a });
	}

	// ---- Colliders ----------------------------------------------------------------------------------------------------

	namespace
	{
		Collider Oriented(const glm::mat4& world, const glm::vec3& offset, glm::vec3& outScale)
		{
			const glm::mat3 rotation = RotationOf(world);
			outScale = { glm::length(glm::vec3(world[0])), glm::length(glm::vec3(world[1])), glm::length(glm::vec3(world[2])) };
			Collider collider;
			collider.Center = glm::vec4(glm::vec3(world[3]) + rotation * (offset * outScale), 0.0f);
			collider.AxisX = glm::vec4(rotation[0], 0.0f);
			collider.AxisY = glm::vec4(rotation[1], 0.0f);
			collider.AxisZ = glm::vec4(rotation[2], 0.0f);
			return collider;
		}
	}

	Collider Collider::Box(const glm::mat4& world, const glm::vec3& offset, const glm::vec3& halfSize)
	{
		glm::vec3 scale;
		Collider collider = Oriented(world, offset, scale);
		const glm::vec3 half = halfSize * scale;
		collider.AxisX.w = half.x;
		collider.AxisY.w = half.y;
		collider.AxisZ.w = half.z;
		collider.VelocityBound.w = glm::length(half);
		return collider;
	}

	Collider Collider::Capsule(const glm::mat4& world, const glm::vec3& offset, float radius, float halfHeight)
	{
		glm::vec3 scale;
		Collider collider = Oriented(world, offset, scale);
		collider.Center.w = 1.0f;
		collider.AxisX.w = radius * std::max(scale.x, scale.z);
		collider.AxisY.w = halfHeight * scale.y;
		collider.VelocityBound.w = collider.AxisX.w + collider.AxisY.w;
		return collider;
	}

	// ParticleSimulate.glsl has the same function: edit both together.
	// shortcut: discrete contacts, so a particle crossing more than a thin wall in one 1/60 s step goes through it; sweep if that shows.
	void Collide(const Collider& c, float radius, float bounce, float friction, glm::vec3& position, glm::vec3& velocity)
	{
		const glm::vec3 d = position - glm::vec3(c.Center);
		const float reach = c.VelocityBound.w + radius;
		if (glm::dot(d, d) > reach * reach)
			return;

		glm::vec3 normal;
		float depth;
		if (c.Center.w < 0.5f)
		{
			const glm::vec3 half(c.AxisX.w, c.AxisY.w, c.AxisZ.w);
			const glm::vec3 local(glm::dot(d, glm::vec3(c.AxisX)), glm::dot(d, glm::vec3(c.AxisY)), glm::dot(d, glm::vec3(c.AxisZ)));
			const glm::vec3 outside = local - glm::clamp(local, -half, half);
			const float distance = glm::length(outside);
			glm::vec3 n(0.0f);
			if (distance > 1e-6f)
			{
				if (distance >= radius)
					return;
				n = outside / distance;
				depth = radius - distance;
			}
			else
			{
				// The center is inside: leave by the nearest face.
				const glm::vec3 face = half - glm::abs(local);
				const int axis = face.x < face.y ? (face.x < face.z ? 0 : 2) : (face.y < face.z ? 1 : 2);
				n[axis] = local[axis] < 0.0f ? -1.0f : 1.0f;
				depth = face[axis] + radius;
			}
			normal = glm::vec3(c.AxisX) * n.x + glm::vec3(c.AxisY) * n.y + glm::vec3(c.AxisZ) * n.z;
		}
		else
		{
			const glm::vec3 axis(c.AxisY);
			const glm::vec3 away = d - axis * glm::clamp(glm::dot(d, axis), -c.AxisY.w, c.AxisY.w);
			const float distance = glm::length(away);
			const float surface = c.AxisX.w + radius;
			if (distance >= surface)
				return;
			normal = distance > 1e-6f ? away / distance : axis;
			depth = surface - distance;
		}

		position += normal * depth;
		const glm::vec3 body(c.VelocityBound);
		glm::vec3 relative = velocity - body;
		const float into = glm::dot(relative, normal);
		if (into >= 0.0f)
			return;
		glm::vec3 slide = relative - normal * into;
		const float speed = glm::length(slide);
		if (speed > 1e-6f)
			slide *= std::max(0.0f, 1.0f - friction * (1.0f + bounce) * -into / speed);
		velocity = slide - normal * (into * bounce) + body;
	}

	// ---- Simulation ---------------------------------------------------------------------------------------------------

	State MakeState(uint32_t seed)
	{
		State state;
		state.Rng = SplitMix(seed);
		if (state.Rng == 0)
			state.Rng = 0x9E3779B97F4A7C15ull;
		return state;
	}

	void Clear(State& state)
	{
		state.GPU.reset();
		state.Position.clear();
		state.Velocity.clear();
		state.Age.clear();
		state.Lifetime.clear();
		state.Rotation.clear();
		state.AngularVelocity.clear();
		state.StartSize.clear();
		state.FrameSeed.clear();
		state.Trail.clear();
		state.Time = 0.0f;
		state.StepRemainder = 0.0f;
		state.EmitAccumulator = 0.0f;
		state.Elapsed = 0.0f;
		state.BurstCyclesDone.fill(0);
		state.Dropped = 0;
		state.Started = false;
	}

	void Prewarm(State& state, const Settings& settings, const glm::mat4& emitter, std::span<const Collider> colliders)
	{
		if (!settings.Looping || settings.Duration <= 0.0f)
			return;
		const uint32_t steps = std::min<uint32_t>(static_cast<uint32_t>(std::ceil(settings.Duration / FixedStep)), 1800);
		for (uint32_t i = 0; i < steps; i++)
			StepOnce(state, settings, emitter, colliders);
	}

	void Step(State& state, const Settings& settings, const glm::mat4& emitter, float dt, bool gpu, std::span<const Collider> colliders)
	{
		const uint32_t capacity = gpu ? RingCapacity(settings) : 0u;
		// Another ring size cannot keep the live particles (their positions are on the GPU): the system starts over.
		if (state.GPU && (state.GPU->Records.size() != capacity || state.GPU->Births.size() != RingWindow(settings)))
			state.GPU.reset();
		// Particles already running on the CPU cannot move to the GPU either.
		if (!state.GPU && capacity && state.Started && !state.Age.empty())
			Clear(state);
		if (!state.GPU && state.Age.empty() && capacity)
		{
			static std::atomic<uint64_t> s_NextRing{ 1 };
			state.GPU = std::make_shared<Ring>();
			state.GPU->Id = s_NextRing++;
			state.Elapsed = 0.0f; // the shaders count the ring's steps
			state.GPU->Records.resize(capacity);
			state.GPU->Births.resize(RingWindow(settings));
			state.GPU->Deaths.resize(RingWindow(settings));
		}
		if (!state.Started)
		{
			state.Started = true;
			if (settings.Prewarm)
				Prewarm(state, settings, emitter, colliders);
		}
		if (!state.Playing)
			return;

		state.StepRemainder += std::clamp(dt, 0.0f, 0.25f);
		while (state.StepRemainder >= FixedStep)
		{
			state.StepRemainder -= FixedStep;
			StepOnce(state, settings, emitter, colliders);
		}
	}

	void Play(State& state, const Settings& settings)
	{
		if (!state.Emitting || (!settings.Looping && state.Time >= settings.Duration))
		{
			state.Time = 0.0f;
			state.EmitAccumulator = 0.0f;
			state.BurstCyclesDone.fill(0);
		}
		state.Emitting = true;
		state.Playing = true;
	}

	void Stop(State& state)
	{
		state.Emitting = false;
	}

	void Emit(State& state, const Settings& settings, const glm::mat4& emitter, uint32_t count)
	{
		Spawn(state, settings, emitter, count);
	}

	GPUHeader MakeGPUHeader(const Ring& ring, const Settings& s, const glm::mat4& emitter, const CompiledGraph* graph)
	{
		GPUHeader header{};
		header[0] = { s.Gravity, FixedStep };
		header[1] = s.StartColor;
		header[2] = { static_cast<float>(s.ColorOverLife.Count), static_cast<float>(s.SizeOverLife.Count), static_cast<float>(ring.Step), static_cast<float>(s.SpeedOverLife.Count) };
		for (uint32_t i = 0; i < Gradient::MaxKeys; i++)
		{
			header[3 + i] = s.ColorOverLife.Keys[i].Color;
			header[11 + i / 4][i % 4] = s.ColorOverLife.Keys[i].T;
			header[13 + i / 4][i % 4] = s.SizeOverLife.Keys[i].T;
			header[15 + i / 4][i % 4] = s.SizeOverLife.Keys[i].Value;
			header[17 + i / 4][i % 4] = s.SpeedOverLife.Keys[i].T;
			header[19 + i / 4][i % 4] = s.SpeedOverLife.Keys[i].Value;
		}
		header[21] = { s.Drag, static_cast<float>(std::max(s.TilesX, 1u)), static_cast<float>(std::max(s.TilesY, 1u)), s.Frames == FrameMode::Random ? 1.0f : 0.0f };
		header[22] = { s.FrameCycles, s.Collision ? 1.0f : 0.0f, s.Bounce, static_cast<float>(ring.Id & 0xffffffu) };
		header[23].x = s.WorldSpace ? 0.0f : 1.0f;
		const glm::mat4 transform = s.WorldSpace ? glm::mat4(1.0f) : emitter;
		const glm::mat4 inverse = glm::inverse(transform);
		for (int i = 0; i < 4; i++)
		{
			header[24 + i] = transform[i];
			header[28 + i] = inverse[i];
		}
		header[32] = { s.Wind, std::max(s.Mass, 0.001f) };
		header[33] = { glm::vec3(emitter[3]) + s.AttractorOffset, s.Attraction };
		header[34] = { s.Friction, 0.0f, 0.0f, 0.0f }; // y, z: the colliders' first and count, set by the scene

		header[35] = { -1.0f, -1.0f, -1.0f, 0.0f }; // the graph's acceleration, size and color registers
		if (graph)
		{
			const auto write = [&header](const GraphProgram& program, uint32_t at)
			{
				const uint32_t count = static_cast<uint32_t>(std::min<size_t>(program.Code.size(), GraphProgram::MaxInstructions));
				for (uint32_t i = 0; i < count; i++)
				{
					const GraphInstruction& in = program.Code[i];
					header[at + i * 2] = { static_cast<float>(in.Op), in.A, in.B, in.C };
					header[at + i * 2 + 1] = in.Value;
				}
				return static_cast<float>(count);
			};
			header[23].y = write(graph->Motion, 36);
			header[23].z = write(graph->Look, 36 + 2 * GraphProgram::MaxInstructions);
			header[35] = { static_cast<float>(graph->Motion.Outputs[0]), static_cast<float>(graph->Look.Outputs[0]), static_cast<float>(graph->Look.Outputs[1]), 0.0f };
		}
		const TrailShape trail = GetTrailShape(s);
		header[23].w = static_cast<float>(trail.Interval);
		header[35].w = static_cast<float>(trail.Segments);
		return header;
	}

	TrailShape GetTrailShape(const Settings& s)
	{
		if (s.TrailLength <= 0.0f || s.Mode == RenderMode::Mesh)
			return {};
		const uint32_t steps = static_cast<uint32_t>(std::ceil(std::min(s.TrailLength, 10.0f) / FixedStep - 1e-3f));
		// The last point slides between two samples, so n segments cover n - 1 intervals.
		const uint32_t interval = std::max(1u, (steps + TrailPoints - 3) / (TrailPoints - 2));
		return { interval, (steps + interval - 1) / interval + 1 };
	}

	glm::vec4 FrameUV(uint32_t tilesX, uint32_t tilesY, uint32_t frame)
	{
		tilesX = std::max(tilesX, 1u);
		tilesY = std::max(tilesY, 1u);
		frame %= tilesX * tilesY;
		const uint32_t column = frame % tilesX;
		const uint32_t row = frame / tilesX;
		return { static_cast<float>(column) / static_cast<float>(tilesX), 1.0f - static_cast<float>(row + 1) / static_cast<float>(tilesY),
			static_cast<float>(column + 1) / static_cast<float>(tilesX), 1.0f - static_cast<float>(row) / static_cast<float>(tilesY) };
	}

	void Fill(const State& state, const Settings& s, const glm::mat4& emitter, const glm::vec3& viewPosition, std::vector<Instance>& out)
	{
		const size_t count = state.Age.size();
		if (count == 0)
			return;

		std::vector<uint32_t> order(s.BlendMode == Blend::Additive && s.Mode == RenderMode::Billboard3D ? 0 : count);
		std::iota(order.begin(), order.end(), 0u);

		const auto worldPosition = [&](size_t i) { return s.WorldSpace ? state.Position[i] : glm::vec3(emitter * glm::vec4(state.Position[i], 1.0f)); };
		if (s.Mode == RenderMode::Sprite2D)
		{
			std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return state.Age[a] > state.Age[b]; });
		}
		else if (s.BlendMode != Blend::Additive)
		{
			std::vector<float> distance(count);
			for (size_t i = 0; i < count; i++)
				distance[i] = glm::dot(worldPosition(i) - viewPosition, worldPosition(i) - viewPosition);
			std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return distance[a] > distance[b]; });
		}

		const uint32_t frames = std::max(s.TilesX, 1u) * std::max(s.TilesY, 1u);
		out.reserve(out.size() + count);
		for (size_t index = 0; index < count; ++index)
		{
			const size_t i = order.empty() ? index : order[index];
			const float t = SafeRatio(state.Age[i], state.Lifetime[i]);
			Instance instance;
			instance.Position = worldPosition(i);
			instance.Rotation = state.Rotation[i];
			float size = state.StartSize[i] * std::max(0.0f, s.SizeOverLife.Evaluate(t));
			glm::vec4 color = s.StartColor * s.ColorOverLife.Evaluate(t);
			if (const CompiledGraph* graph = state.Program.get(); graph && !graph->Look.Code.empty())
			{
				GraphRegisters r;
				Run(graph->Look, { state.Age[i], state.Lifetime[i], state.Position[i], state.Velocity[i], state.FrameSeed[i], state.Elapsed }, r);
				size *= std::max(0.0f, Output(graph->Look, r, 0, glm::vec4(1.0f)).x);
				color *= glm::max(Output(graph->Look, r, 1, glm::vec4(1.0f)), glm::vec4(0.0f));
			}
			instance.Size = { size, size };
			instance.SetColor(color);
			if (frames > 1)
			{
				const uint32_t frame = s.Frames == FrameMode::Random ? state.FrameSeed[i] % frames
					: static_cast<uint32_t>(std::max(0.0f, t * s.FrameCycles * static_cast<float>(frames))) % frames;
				instance.UVRect = FrameUV(s.TilesX, s.TilesY, frame);
			}
			// The trail as short quads under the particle, narrowing and fading to its tail.
			// shortcut: 2D only on the CPU (a quad turns in the camera plane); a 3D system too large for a GPU ring draws no trail.
			if (const TrailShape trail = GetTrailShape(s); trail.Segments && s.Mode == RenderMode::Sprite2D && state.Trail.size() == count)
			{
				const uint32_t since = static_cast<uint32_t>(std::lround(state.Age[i] / FixedStep));
				const int sample = static_cast<int>(since / trail.Interval);
				const float phase = static_cast<float>(since % trail.Interval) / static_cast<float>(trail.Interval);
				const auto stored = [&](int k) { return state.Trail[i][static_cast<uint32_t>(std::max(sample - k + 1, 0)) % TrailPoints]; };
				const auto point = [&](uint32_t k)
				{
					glm::vec3 p = k == 0 ? state.Position[i] : stored(static_cast<int>(k));
					if (k == trail.Segments)
						p = glm::mix(p, stored(static_cast<int>(k) - 1), phase);
					return s.WorldSpace ? p : glm::vec3(emitter * glm::vec4(p, 1.0f));
				};
				for (uint32_t k = trail.Segments; k-- > 0;)
				{
					const glm::vec3 a = point(k), b = point(k + 1);
					const glm::vec2 along(a.x - b.x, a.y - b.y);
					const float length = glm::length(along);
					if (length < 1e-5f)
						continue;
					const float fade = 1.0f - (static_cast<float>(k) + 0.5f) / static_cast<float>(trail.Segments);
					Instance segment = instance;
					segment.Position = (a + b) * 0.5f;
					segment.Rotation = std::atan2(along.y, along.x);
					segment.Size = { length, size * fade };
					segment.SetColor(s.BlendMode == Blend::Premultiplied ? color * fade : glm::vec4(glm::vec3(color), color.a * fade));
					out.push_back(segment);
				}
			}
			out.push_back(instance);
		}
	}
}

// GPU particles (Particles::Ring): advances every live particle of one system by the fixed steps it has not had yet,
// with gravity, drag, the speed curve and, when asked, collision against the depth buffer. For an alpha system it
// then counting-sorts the slots far to near: mode 0 simulates and counts, mode 1 turns counts into offsets,
// mode 2 writes the sorted slot list the vertex shader reads.

#version 450 core
#pragma stage : comp
#include <Buffers.glslh>
#include <Samplers.glslh>
#include <ParticleRecords.glslh>

layout(local_size_x = 64) in;

layout(std430, set = 1, binding = 231) buffer ParticleState
{
	vec4 Data[];
} b_State;

layout(std430, set = 1, binding = 232) writeonly buffer ParticleSorted
{
	uint Slots[];
} b_Sorted;

layout(std430, set = 1, binding = 233) buffer ParticleHistogram
{
	uint Counts[];
} b_Histogram;

layout(set = 1, binding = 17) uniform texture2D u_DepthTexture;

layout(push_constant) uniform Batch
{
	uint Base;       // region in Records and State
	uint Start;      // first ring slot alive
	uint Count;      // slots from there
	uint Capacity;   // ring size
	uint Mode;
	uint SortBase;   // this system's part of the sorted list
	uint Histogram;  // its first of 1024 buckets
	uint Collide;    // 0 while the simulation has nothing new to do with the depth buffer
} u_Batch;

const uint BUCKETS = 1024u;

float SpeedAt(uint count, float t)
{
	float value = u_Records.Data[u_Batch.Base + 19u].x;
	float previous = u_Records.Data[u_Batch.Base + 17u].x;
	if (count <= 1u || t <= previous)
		return value;
	for (uint i = 1u; i < count; i++)
	{
		float key = u_Records.Data[u_Batch.Base + 17u + i / 4u][i % 4u];
		float next = u_Records.Data[u_Batch.Base + 19u + i / 4u][i % 4u];
		if (t <= key)
			return mix(value, next, key - previous > 1e-6 ? (t - previous) / (key - previous) : 1.0);
		value = next;
		previous = key;
	}
	return value;
}

// World position of the surface the depth buffer holds at a pixel.
vec3 SurfaceAt(ivec2 pixel, ivec2 size)
{
	pixel = clamp(pixel, ivec2(0), size - 1);
	float depth = texelFetch(sampler2D(u_DepthTexture, r_PointSampler), pixel, 0).r;
	vec2 uv = (vec2(pixel) + 0.5) / vec2(size);
	vec4 world = u_Camera.InverseViewProjectionMatrix * vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0);
	return world.xyz / world.w;
}

// Screen-space collision: a particle that went just behind what is on screen is put back and its velocity reflected.
// shortcut: only surfaces the camera sees collide; use the ray tracing structure if off-screen bounces are needed.
void Collide(inout vec3 position, inout vec3 velocity, vec3 previous, float bounce, float dt)
{
	vec4 clip = u_Camera.ViewProjectionMatrix * vec4(position, 1.0);
	if (clip.w <= 0.0)
		return;
	vec2 ndc = clip.xy / clip.w;
	if (any(greaterThan(abs(ndc), vec2(1.0))))
		return;
	ivec2 size = textureSize(sampler2D(u_DepthTexture, r_PointSampler), 0);
	ivec2 pixel = ivec2(vec2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5) * vec2(size));
	float depth = texelFetch(sampler2D(u_DepthTexture, r_PointSampler), clamp(pixel, ivec2(0), size - 1), 0).r;
	float behind = -(u_Camera.ViewMatrix * vec4(position, 1.0)).z - LinearizeDeviceDepth(depth);
	if (behind <= 0.0 || behind > 0.25 + length(velocity) * dt * 2.0)
		return;

	// The normal from the nearer neighbour on each axis, so an edge does not tilt it.
	vec3 centre = SurfaceAt(pixel, size);
	vec3 right = SurfaceAt(pixel + ivec2(1, 0), size) - centre;
	vec3 left = centre - SurfaceAt(pixel - ivec2(1, 0), size);
	vec3 down = SurfaceAt(pixel + ivec2(0, 1), size) - centre;
	vec3 up = centre - SurfaceAt(pixel - ivec2(0, 1), size);
	vec3 n = cross(dot(right, right) < dot(left, left) ? right : left, dot(down, down) < dot(up, up) ? down : up);
	if (dot(n, n) < 1e-12)
		return;
	n = normalize(n);
	if (dot(n, u_Camera.InverseViewMatrix[3].xyz - centre) < 0.0)
		n = -n;
	float into = dot(velocity, n);
	if (into >= 0.0)
		return;
	velocity = (velocity - 2.0 * into * n) * bounce;
	position = previous;
}

void main()
{
	uint base = u_Batch.Base;
	if (u_Batch.Mode == 1u)
	{
		if (gl_GlobalInvocationID.x != 0u)
			return;
		uint offset = 0u;
		for (uint i = 0u; i < BUCKETS; i++)
		{
			uint count = b_Histogram.Counts[u_Batch.Histogram + i];
			b_Histogram.Counts[u_Batch.Histogram + i] = offset;
			offset += count;
		}
		return;
	}
	if (gl_GlobalInvocationID.x >= u_Batch.Count)
		return;

	uint slot = (u_Batch.Start + gl_GlobalInvocationID.x) % u_Batch.Capacity;
	uint record = base + PARTICLE_HEADER + slot * 3u;
	vec4 gravity = u_Records.Data[base];
	float dt = gravity.w;
	vec4 counts = u_Records.Data[base + 2u];
	uint step = uint(counts.z);
	vec4 misc = u_Records.Data[base + 21u];  // drag, tiles x, tiles y, frame mode
	vec4 extra = u_Records.Data[base + 22u]; // frame cycles, collision, bounce, ring id
	vec4 origin = u_Records.Data[record];
	vec4 launch = u_Records.Data[record + 2u];
	float lifetime = u_Records.Data[record + 1u].w;
	mat4 emitter = mat4(u_Records.Data[base + 24u], u_Records.Data[base + 25u], u_Records.Data[base + 26u], u_Records.Data[base + 27u]);

	vec4 positionRotation = b_State.Data[record];
	vec4 velocityStep = b_State.Data[record + 1u];

	if (u_Batch.Mode == 0u)
	{
		vec4 owner = b_State.Data[record + 2u]; // birth, ring id: a new spawn in the slot starts over
		if (owner.x != origin.w || owner.y != extra.w)
		{
			positionRotation = vec4(origin.xyz, launch.x);
			velocityStep = vec4(u_Records.Data[record + 1u].xyz, origin.w);
			b_State.Data[record + 2u] = vec4(origin.w, extra.w, 0.0, 0.0);
		}

		// The same order as the CPU's fixed step: age, retire, then move.
		vec3 position = positionRotation.xyz;
		vec3 velocity = velocityStep.xyz;
		float drag = max(0.0, 1.0 - misc.x * dt);
		bool collide = extra.y > 0.5 && u_Batch.Collide != 0u;
		bool local = u_Records.Data[base + 23u].x > 0.5;
		mat4 inverseEmitter = mat4(u_Records.Data[base + 28u], u_Records.Data[base + 29u], u_Records.Data[base + 30u], u_Records.Data[base + 31u]);
		for (uint s = uint(velocityStep.w) + 1u; s <= step; s++)
		{
			float age = float(s - uint(origin.w)) * dt;
			if (age >= lifetime - 1e-5)
				break;
			vec3 previous = position;
			velocity = velocity * drag + gravity.xyz * dt;
			position += velocity * (SpeedAt(uint(counts.w), clamp(age / lifetime, 0.0, 1.0)) * dt);
			positionRotation.w += launch.y * dt;
			// The depth buffer is this frame's: a prewarm's old steps must not all bounce off it.
			if (collide && step - s < 8u)
			{
				if (local)
				{
					vec3 p = (emitter * vec4(position, 1.0)).xyz;
					vec3 v = mat3(emitter) * velocity;
					Collide(p, v, (emitter * vec4(previous, 1.0)).xyz, extra.z, dt);
					position = (inverseEmitter * vec4(p, 1.0)).xyz;
					velocity = mat3(inverseEmitter) * v;
				}
				else
					Collide(position, velocity, previous, extra.z, dt);
			}
		}
		positionRotation.xyz = position;
		b_State.Data[record] = positionRotation;
		b_State.Data[record + 1u] = vec4(velocity, float(step));
		if (u_Batch.Histogram == 0xffffffffu)
			return;
	}

	// Far to near: bucket 0 is the farthest. Logarithmic, so near particles keep fine steps. Dead ones go last.
	uint bucket = BUCKETS - 1u;
	if (float(step - uint(origin.w)) * dt < lifetime - 1e-5)
	{
		vec3 world = (emitter * vec4(b_State.Data[record].xyz, 1.0)).xyz;
		float viewDepth = max(-(u_Camera.ViewMatrix * vec4(world, 1.0)).z, 0.01);
		bucket = 1022u - uint(clamp(log2(viewDepth / 0.01) / log2(1000000.0), 0.0, 1.0) * 1022.0);
	}
	if (u_Batch.Mode == 0u)
		atomicAdd(b_Histogram.Counts[u_Batch.Histogram + bucket], 1u);
	else
		b_Sorted.Slots[u_Batch.SortBase + atomicAdd(b_Histogram.Counts[u_Batch.Histogram + bucket], 1u)] = slot;
}

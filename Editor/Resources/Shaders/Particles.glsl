// Particles: camera-facing quads, one instanced draw per system
//
// A unit quad is drawn once per particle (docs/PARTICLES_PLAN.md). Each instance carries its world position, rotation,
// size, color (four half floats) and texture rectangle. The pass writes scene color only, so particles are HDR: bloom and
// exposure see them. There is no depth attachment: the depth test and the soft edge both come from the scene depth, read
// as a texture, so a particle fades out over SoftDistance where it meets geometry instead of cutting a hard line.

#version 450 core
#pragma stage : vert
#include <Buffers.glslh>

// Stream 0: the quad's corner, from (-0.5, -0.5) to (0.5, 0.5).
layout(location = 0) in vec2 a_Corner;
// Stream 1, per instance (Particles::Instance, 48 bytes).
layout(location = 1) in vec3 a_Position;
layout(location = 2) in float a_Rotation;
layout(location = 3) in vec2 a_Size;
layout(location = 4) in vec2 a_ColorRG;
layout(location = 5) in vec2 a_ColorBA;
layout(location = 6) in vec4 a_UVRect; // u0 v0 u1 v1, v up like Renderer2D

layout(push_constant) uniform Batch
{
	vec4 Params; // x texture slot (negative: none, draws a soft round dot), y soft distance, z 1 for additive, w 1 for premultiplied
	vec4 Ring;   // GPU particles: x region base, y first ring slot, z ring size, w sorted list start + 1 (0: unsorted); z 0: the vertex stream has the particle
} u_Batch;

#include <ParticleRecords.glslh>

layout(std430, set = 1, binding = 231) readonly buffer ParticleState
{
	vec4 Data[];
} b_State;

layout(std430, set = 1, binding = 232) readonly buffer ParticleSorted
{
	uint Slots[];
} b_Sorted;

layout(location = 0) out vec2 v_TexCoord;
layout(location = 1) out vec2 v_Local;
layout(location = 2) out vec4 v_Color;
layout(location = 3) out float v_ViewDepth;

// The curves Particles::Gradient and Particles::Curve evaluate on the CPU: straight lines between keys.
vec4 ColorAt(uint base, uint count, float t)
{
	vec4 color = u_Records.Data[base + 3];
	float previous = u_Records.Data[base + 11].x;
	if (count <= 1u || t <= previous)
		return color;
	for (uint i = 1u; i < count; i++)
	{
		float key = u_Records.Data[base + 11 + i / 4u][i % 4u];
		vec4 next = u_Records.Data[base + 3 + i];
		if (t <= key)
			return mix(color, next, key - previous > 1e-6 ? (t - previous) / (key - previous) : 1.0);
		color = next;
		previous = key;
	}
	return color;
}

float SizeAt(uint base, uint count, float t)
{
	float value = u_Records.Data[base + 15].x;
	float previous = u_Records.Data[base + 13].x;
	if (count <= 1u || t <= previous)
		return value;
	for (uint i = 1u; i < count; i++)
	{
		float key = u_Records.Data[base + 13 + i / 4u][i % 4u];
		float next = u_Records.Data[base + 15 + i / 4u][i % 4u];
		if (t <= key)
			return mix(value, next, key - previous > 1e-6 ? (t - previous) / (key - previous) : 1.0);
		value = next;
		previous = key;
	}
	return value;
}

void main()
{
	vec3 position = a_Position;
	vec2 size = a_Size;
	vec4 uv = a_UVRect;
	float angle = a_Rotation;
	vec4 tint = vec4(a_ColorRG, a_ColorBA);
	if (u_Batch.Ring.z > 0.0)
	{
		uint base = uint(u_Batch.Ring.x);
		uint slot = u_Batch.Ring.w > 0.0 ? b_Sorted.Slots[uint(u_Batch.Ring.w) - 1u + uint(gl_InstanceIndex)]
			: (uint(u_Batch.Ring.y) + uint(gl_InstanceIndex)) % uint(u_Batch.Ring.z);
		uint record = base + PARTICLE_HEADER + slot * 3u;
		vec4 origin = u_Records.Data[record];
		float lifetime = u_Records.Data[record + 1u].w;
		vec4 launch = u_Records.Data[record + 2u];
		vec4 counts = u_Records.Data[base + 2u];
		float age = (counts.z - origin.w) * u_Records.Data[base].w;
		// The CPU retires a particle on the first step at or past its lifetime.
		if (age >= lifetime - 1e-5)
		{
			gl_Position = vec4(0.0);
			return;
		}
		float t = clamp(age / lifetime, 0.0, 1.0);
		vec4 positionRotation = b_State.Data[record];
		mat4 emitter = mat4(u_Records.Data[base + 24u], u_Records.Data[base + 25u], u_Records.Data[base + 26u], u_Records.Data[base + 27u]);
		position = (emitter * vec4(positionRotation.xyz, 1.0)).xyz;
		angle = positionRotation.w;
		size = vec2(launch.z * max(0.0, SizeAt(base, uint(counts.y), t)));
		tint = u_Records.Data[base + 1u] * ColorAt(base, uint(counts.x), t);

		// Particles::FrameUV.
		vec4 misc = u_Records.Data[base + 21u];
		uint tilesX = uint(misc.y), tilesY = uint(misc.z);
		uint frames = tilesX * tilesY;
		uv = vec4(0, 0, 1, 1);
		if (frames > 1u)
		{
			uint frame = misc.w > 0.5 ? floatBitsToUint(launch.w) % frames
				: uint(max(0.0, t * u_Records.Data[base + 22u].x * float(frames))) % frames;
			uint column = frame % tilesX, row = frame / tilesX;
			uv = vec4(float(column) / float(tilesX), 1.0 - float(row + 1u) / float(tilesY), float(column + 1u) / float(tilesX), 1.0 - float(row) / float(tilesY));
		}
	}
	float s = sin(angle);
	float c = cos(angle);
	vec2 corner = vec2(c * a_Corner.x - s * a_Corner.y, s * a_Corner.x + c * a_Corner.y) * size;

	// The camera's own axes, so the quad faces the camera for a perspective and an orthographic view alike.
	vec3 right = u_Camera.InverseViewMatrix[0].xyz;
	vec3 up = u_Camera.InverseViewMatrix[1].xyz;
	vec3 world = position + right * corner.x + up * corner.y;

	v_TexCoord = mix(uv.xy, uv.zw, a_Corner + 0.5);
	v_Local = a_Corner * 2.0;
	v_Color = tint;
	v_ViewDepth = -(u_Camera.ViewMatrix * vec4(world, 1.0)).z;
	gl_Position = u_Camera.ViewProjectionMatrix * vec4(world, 1.0);
}

#version 450 core
#pragma stage : frag
#include <Buffers.glslh>
#include <Samplers.glslh>
#include <GlassMask.glslh>

layout(location = 0) in vec2 v_TexCoord;
layout(location = 1) in vec2 v_Local;
layout(location = 2) in vec4 v_Color;
layout(location = 3) in float v_ViewDepth;

layout(location = 0) out vec4 o_Color;

layout(push_constant) uniform Batch
{
	vec4 Params;
	vec4 Ring;
} u_Batch;

layout(set = 0, binding = 0) uniform texture2D u_ParticleTextures[16];
layout(set = 1, binding = 17) uniform texture2D u_DepthTexture;

void main()
{
	vec4 color = v_Color;
	int slot = int(u_Batch.Params.x);
	if (slot >= 0)
		color *= SampleDefault(u_ParticleTextures[slot], v_TexCoord);
	else
		color.a *= 1.0 - smoothstep(0.25, 1.0, length(v_Local)); // no texture: a soft round dot

	// Glass in front dims a particle, in 3D as in 2D. Negative soft: the 2D overlay, where the pipeline tests depth.
	float soft = u_Batch.Params.y;
	float visible = GlassTransmittance();
	if (soft >= 0.0)
	{
		// The geometry behind the particle, in the same view-space depth as the particle.
		float sceneDepth = LinearizeDeviceDepth(texelFetch(sampler2D(u_DepthTexture, r_PointSampler), ivec2(gl_FragCoord.xy), 0).r);
		visible *= soft > 0.0 ? clamp((sceneDepth - v_ViewDepth) / soft, 0.0, 1.0) : (v_ViewDepth <= sceneDepth ? 1.0 : 0.0);
	}
	color.a *= visible;
	if (u_Batch.Params.w > 0.5)
		color.rgb *= visible; // premultiplied: the color carries the coverage too

	if (u_Batch.Params.z > 0.5)
		color.rgb *= color.a; // additive: light that is not covered adds nothing
	if (soft < 0.0)
	{
		// The 2D pass blends premultiplied for all three modes: alpha premultiplies here, additive covers nothing.
		if (u_Batch.Params.z > 0.5)
			color.a = 0.0;
		else if (u_Batch.Params.w < 0.5)
			color.rgb *= color.a;
	}
	o_Color = color;
}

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
#include <ParticleGraph.glslh>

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

#include <ParticleCurves.glslh>

// Point k of a trail (0 is the particle), in the system's space; samples are what ParticleSimulate.glsl stored.
vec3 TrailSample(uint history, int sampled, int k)
{
	return b_State.Data[history + uint(max(sampled - k + 1, 0)) % TRAIL_POINTS].xyz;
}

vec3 TrailPoint(uint history, vec3 head, int sampled, float phase, int segments, int k)
{
	k = clamp(k, 0, segments);
	if (k == 0)
		return head;
	vec3 p = TrailSample(history, sampled, k);
	return k == segments ? mix(p, TrailSample(history, sampled, k - 1), phase) : p; // the tail slides, it does not jump
}

void main()
{
	vec3 position = a_Position;
	vec2 size = a_Size;
	vec4 uv = a_UVRect;
	float angle = a_Rotation;
	vec4 tint = vec4(a_ColorRG, a_ColorBA);
	// A trail: segments instances of its path, then one for the particle itself.
	int segments = 0, segment = 0;
	uint history = 0u;
	int sampled = 0;
	float phase = 0.0;
	vec3 head = vec3(0.0);
	mat4 emitter = mat4(1.0);
	if (u_Batch.Ring.z > 0.0)
	{
		uint base = uint(u_Batch.Ring.x);
		segments = int(u_Records.Data[base + 35u].w);
		uint particle = uint(gl_InstanceIndex) / uint(segments + 1);
		segment = gl_InstanceIndex % (segments + 1);
		uint slot = u_Batch.Ring.w > 0.0 ? b_Sorted.Slots[uint(u_Batch.Ring.w) - 1u + particle]
			: (uint(u_Batch.Ring.y) + particle) % uint(u_Batch.Ring.z);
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
		emitter = mat4(u_Records.Data[base + 24u], u_Records.Data[base + 25u], u_Records.Data[base + 26u], u_Records.Data[base + 27u]);
		if (segments > 0)
		{
			uint interval = uint(u_Records.Data[base + 23u].w);
			uint since = uint(counts.z) - uint(origin.w);
			history = base + PARTICLE_HEADER + uint(u_Batch.Ring.z) * 3u + slot * TRAIL_POINTS;
			sampled = int(since / interval);
			phase = float(since % interval) / float(interval);
			head = positionRotation.xyz;
		}
		position = (emitter * vec4(positionRotation.xyz, 1.0)).xyz;
		angle = positionRotation.w;
		size = vec2(launch.z * max(0.0, SizeAt(base, uint(counts.y), t)));
		tint = u_Records.Data[base + 1u] * ColorAt(base, uint(counts.x), t);
		float graphSize = 1.0;
		ParticleGraphLook(base, ParticleGraphContext(age, lifetime, positionRotation.xyz, b_State.Data[record + 1u].xyz,
			floatBitsToUint(launch.w), counts.z * u_Records.Data[base].w), graphSize, tint);
		size *= graphSize;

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
	if (segment < segments)
	{
		// The tail is drawn first. This vertex is at point k of the path, offset to one side of it.
		int k = segments - 1 - segment + (a_Corner.x > 0.0 ? 1 : 0);
		vec3 tangent = TrailPoint(history, head, sampled, phase, segments, k - 1) - TrailPoint(history, head, sampled, phase, segments, k + 1);
		if (dot(tangent, tangent) < 1e-10)
			tangent = TrailPoint(history, head, sampled, phase, segments, k - 2) - TrailPoint(history, head, sampled, phase, segments, k + 2);
		vec3 side = cross(mat3(emitter) * tangent, u_Camera.InverseViewMatrix[2].xyz);
		side = dot(side, side) > 1e-12 ? normalize(side) : vec3(0.0);
		float along = float(k) / float(segments);
		float fade = 1.0 - along;
		world = (emitter * vec4(TrailPoint(history, head, sampled, phase, segments, k), 1.0)).xyz + side * (a_Corner.y * size.x * fade);
		v_TexCoord = vec2(mix(uv.x, uv.z, along), mix(uv.y, uv.w, a_Corner.y + 0.5));
		v_Local = vec2(0.0, a_Corner.y * 2.0); // the soft dot falls off across the trail only
		v_Color = u_Batch.Params.w > 0.5 ? tint * fade : vec4(tint.rgb, tint.a * fade);
		v_ViewDepth = -(u_Camera.ViewMatrix * vec4(world, 1.0)).z;
	}
	gl_Position = u_Camera.ViewProjectionMatrix * vec4(world, 1.0);
}

#version 450 core
#pragma stage : frag
#include <Buffers.glslh>
#include <Samplers.glslh>
#include <GlassMask.glslh>
#include <VolumetricFogSample.glslh>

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
	if (soft >= 0.0) // the 2D overlay has no depth in the fog
	{
		const vec4 fog = VolumetricFogAt(gl_FragCoord, v_ViewDepth);
		color.rgb *= fog.a;
		if (u_Batch.Params.z <= 0.5) // additive light only dims: the fog's own light is already behind it
			color.rgb += fog.rgb * (u_Batch.Params.w > 0.5 ? color.a : 1.0);
	}
	o_Color = color;
}

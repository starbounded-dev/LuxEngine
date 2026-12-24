// Mesh particles: the GPU ring's particles drawn as a mesh each, into the G-buffer, so deferred lighting, shadows on
// them, GI and ambient occlusion apply as to any opaque mesh. The state comes from ParticleSimulate.glsl.
// shortcut: they cast no shadow and the path tracer does not see them.

#version 450 core
#pragma stage : vert
#include <Buffers.glslh>
#include <ParticleRecords.glslh>
#include <ParticleGraph.glslh>

// PackedVertex.
layout(location = 0) in vec3 a_Position;
layout(location = 1) in vec4 a_QTangent;
layout(location = 2) in vec2 a_TexCoord;

#include <QTangent.glslh>

layout(push_constant) uniform Batch
{
	vec4 Ring;          // x region base, y first ring slot, z ring size
	vec4 Surface;       // x roughness, y metalness, z texture slot (negative: none)
	vec4 Transform[3];  // the submesh's transform, by rows
} u_Batch;

layout(std430, set = 1, binding = 231) readonly buffer ParticleState
{
	vec4 Data[];
} b_State;

layout(location = 0) out vec3 v_ViewNormal;
layout(location = 1) out vec2 v_TexCoord;
layout(location = 2) out vec4 v_Color;

#include <ParticleCurves.glslh>

vec3 Turn(vec3 v, vec3 axis, float s, float c)
{
	return v * c + cross(axis, v) * s + axis * dot(axis, v) * (1.0 - c);
}

void main()
{
	uint base = uint(u_Batch.Ring.x);
	uint slot = (uint(u_Batch.Ring.y) + uint(gl_InstanceIndex)) % uint(u_Batch.Ring.z);
	uint record = base + PARTICLE_HEADER + slot * 3u;
	vec4 origin = u_Records.Data[record];
	float lifetime = u_Records.Data[record + 1u].w;
	vec4 launch = u_Records.Data[record + 2u];
	vec4 counts = u_Records.Data[base + 2u];
	float age = (counts.z - origin.w) * u_Records.Data[base].w;
	if (age >= lifetime - 1e-5)
	{
		gl_Position = vec4(0.0);
		return;
	}
	float t = clamp(age / lifetime, 0.0, 1.0);
	vec4 positionRotation = b_State.Data[record];
	mat4 emitter = mat4(u_Records.Data[base + 24u], u_Records.Data[base + 25u], u_Records.Data[base + 26u], u_Records.Data[base + 27u]);
	vec3 position = (emitter * vec4(positionRotation.xyz, 1.0)).xyz;
	float size = launch.z * max(0.0, SizeAt(base, uint(counts.y), t));
	vec4 color = u_Records.Data[base + 1u] * ColorAt(base, uint(counts.x), t);
	ParticleGraphLook(base, ParticleGraphContext(age, lifetime, positionRotation.xyz, b_State.Data[record + 1u].xyz,
		floatBitsToUint(launch.w), counts.z * u_Records.Data[base].w), size, color);

	// Each particle tumbles about its own axis, taken from its seed.
	uint seed = floatBitsToUint(launch.w);
	vec3 axis = vec3(float(seed & 1023u), float((seed >> 10) & 1023u), float((seed >> 20) & 1023u)) / 511.5 - 1.0;
	axis = dot(axis, axis) > 1e-4 ? normalize(axis) : vec3(0.0, 1.0, 0.0);
	float s = sin(positionRotation.w), c = cos(positionRotation.w);

	mat4 mesh = transpose(mat4(u_Batch.Transform[0], u_Batch.Transform[1], u_Batch.Transform[2], vec4(0.0, 0.0, 0.0, 1.0)));
	vec3 local = (mesh * vec4(a_Position, 1.0)).xyz * size;
	vec3 normal = normalize(mat3(mesh) * QTangent_ToTBN(a_QTangent)[2]);
	// A local-space system's particles turn with the emitter.
	mat3 frame = mat3(normalize(emitter[0].xyz), normalize(emitter[1].xyz), normalize(emitter[2].xyz));
	vec3 world = position + frame * Turn(local, axis, s, c);

	v_ViewNormal = mat3(u_Camera.ViewMatrix) * (frame * Turn(normal, axis, s, c));
	v_TexCoord = a_TexCoord;
	v_Color = color;
	gl_Position = u_Camera.ViewProjectionMatrix * vec4(world, 1.0);
}

#version 450 core
#pragma stage : frag
#include <Buffers.glslh>
#include <Samplers.glslh>
#include <LuxGBuffer.glslh>

layout(location = 0) in vec3 v_ViewNormal;
layout(location = 1) in vec2 v_TexCoord;
layout(location = 2) in vec4 v_Color;

layout(location = 0) out vec4 o_GBufferBaseColor;
layout(location = 1) out vec4 o_GBufferViewNormal;
layout(location = 2) out vec4 o_GBufferMetalRoughAO;
layout(location = 3) out uvec2 o_GBufferMaterialObjectID;
layout(location = 4) out vec4 o_Emissive;

layout(push_constant) uniform Batch
{
	vec4 Ring;
	vec4 Surface;
	vec4 Transform[3];
} u_Batch;

layout(set = 0, binding = 0) uniform texture2D u_ParticleTextures[16];

void main()
{
	vec4 color = v_Color;
	int slot = int(u_Batch.Surface.z);
	if (slot >= 0)
		color *= SampleDefault(u_ParticleTextures[slot], v_TexCoord);
	// Opaque: a texel or a color faded below half is not drawn.
	if (color.a < 0.5)
		discard;

	// Color above 1 glows.
	o_Emissive = vec4(max(color.rgb - 1.0, vec3(0.0)), 1.0);

	LuxGBufferData gbuffer;
	gbuffer.BaseColor = min(color.rgb, vec3(1.0));
	gbuffer.Opacity = 1.0;
	gbuffer.ViewNormal = normalize(gl_FrontFacing ? v_ViewNormal : -v_ViewNormal);
	gbuffer.DiffuseTransmission = 0.0;
	gbuffer.Metalness = u_Batch.Surface.y;
	gbuffer.Roughness = u_Batch.Surface.x;
	gbuffer.AmbientOcclusion = 1.0;
	gbuffer.Specular = 0.5;
	gbuffer.MaterialID = 0xffffffffu;
	gbuffer.ObjectID = 0u;
	EncodeGBuffer(gbuffer, o_GBufferBaseColor, o_GBufferViewNormal, o_GBufferMetalRoughAO, o_GBufferMaterialObjectID);
}

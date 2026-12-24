// Mesh particles: the GPU ring's particles drawn as a mesh each, into the G-buffer, so deferred lighting, shadows on
// them, GI and ambient occlusion apply as to any opaque mesh. The state comes from ParticleSimulate.glsl.
// shortcut: they cast only the sun's shadow (ParticleShadow.glsl) and the path tracer does not see them: their places
// are known on the GPU only, and its acceleration structure is built from the CPU.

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

#include <ParticleMeshVertex.glslh>

void main()
{
	ParticleMeshVertex v;
	if (!PlaceParticleMesh(uint(u_Batch.Ring.x), uint(u_Batch.Ring.y), uint(u_Batch.Ring.z), u_Batch.Transform, a_Position, v))
	{
		gl_Position = vec4(0.0);
		return;
	}
	vec3 normal = normalize(mat3(v.Mesh) * QTangent_ToTBN(a_QTangent)[2]);
	v_ViewNormal = mat3(u_Camera.ViewMatrix) * (v.Frame * Turn(normal, v.Axis, v.Sine, v.Cosine));
	v_TexCoord = a_TexCoord;
	v_Color = v.Color;
	gl_Position = u_Camera.ViewProjectionMatrix * vec4(v.World, 1.0);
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

// Mesh and card shadows share the visible wind deformation and cutout.
#version 450 core
#pragma stage : vert
#include <Buffers.glslh>
#include <GrassCommon.glslh>
#include <Wind.glslh>
#include <GrassSway.glslh>

layout(location = 0) in vec3 a_Position;
layout(location = 1) in vec4 a_QTangent;
layout(location = 2) in vec2 a_TexCoord;

layout(std430, set = 1, binding = 406) readonly buffer GrassPropInstances { GrassProp Data[]; } b_Props;

layout(push_constant) uniform Part
{
	mat4 Local; // the submesh in its mesh
	vec4 Color; // x the cascade
} u_Part;

layout(location = 0) out vec2 v_TexCoord;

void main()
{
	GrassProp prop = b_Props.Data[gl_InstanceIndex];
	vec3 normal;
	vec3 point = GrassPart(prop, u_Part.Local, a_Position, a_TexCoord, v_TexCoord, normal);
	gl_Position = u_DirShadow.DirLightMatrices[int(u_Part.Color.x)] * vec4(prop.PositionScale.xyz + point, 1.0);
}

#version 450 core
#pragma stage : frag
#include <Samplers.glslh>

layout(location = 0) in vec2 v_TexCoord;

layout(set = 0, binding = 0) uniform texture2D u_PropAlbedo;

void main()
{
	if (texture(sampler2D(u_PropAlbedo, r_LinearSampler), v_TexCoord).a < 0.5)
		discard;
}

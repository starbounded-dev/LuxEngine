// A grass type's meshes in the sun's shadow map, at rest: they are cached with the static shadows, so they do not
// sway there.

#version 450 core
#pragma stage : vert
#include <Buffers.glslh>
#include <GrassCommon.glslh>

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
	vec3 point = (u_Part.Local * vec4(a_Position, 1.0)).xyz * prop.PositionScale.w;
	point.xz = mat2(prop.FacingLean.x, prop.FacingLean.y, -prop.FacingLean.y, prop.FacingLean.x) * point.xz;
	vec2 lean = prop.FacingLean.zw * 1.4;
	point.xz += lean * max(point.y, 0.0);
	point.y = point.y > 0.0 ? point.y / sqrt(1.0 + dot(lean, lean)) : point.y;
	v_TexCoord = vec2(a_TexCoord.x, 1.0 - a_TexCoord.y);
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

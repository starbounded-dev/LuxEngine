// A grass type's mesh, one instance a spot GrassProps.glsl chose: it sways in the scene's wind and lies down where
// something has pushed. Written into the G-buffer.

#version 450 core
#pragma stage : vert
#include <Buffers.glslh>
#include <GrassCommon.glslh>
#include <QTangent.glslh>
#include <Wind.glslh>
#include <GrassSway.glslh>

layout(location = 0) in vec3 a_Position;
layout(location = 1) in vec4 a_QTangent;
layout(location = 2) in vec2 a_TexCoord;

layout(std430, set = 1, binding = 406) readonly buffer GrassPropInstances { GrassProp Data[]; } b_Props;

layout(push_constant) uniform Part
{
	mat4 Local; // the submesh in its mesh
	vec4 Color;
} u_Part;

layout(location = 0) out vec3 v_ViewNormal;
layout(location = 1) out vec3 v_ViewPosition;
layout(location = 2) out vec2 v_TexCoord;

void main()
{
	GrassProp prop = b_Props.Data[gl_InstanceIndex];
	vec3 point = (u_Part.Local * vec4(a_Position, 1.0)).xyz * prop.PositionScale.w;
	vec3 normal = normalize(mat3(u_Part.Local) * QTangent_ToTBN(a_QTangent)[2]);
	mat2 turn = mat2(prop.FacingLean.x, prop.FacingLean.y, -prop.FacingLean.y, prop.FacingLean.x);
	point.xz = turn * point.xz;
	normal.xz = turn * normal.xz;

	point = GrassSway(prop, point);
	vec3 world = prop.PositionScale.xyz + point;
	v_ViewNormal = mat3(u_Camera.ViewMatrix) * normal;
	v_ViewPosition = (u_Camera.ViewMatrix * vec4(world, 1.0)).xyz;
	v_TexCoord = vec2(a_TexCoord.x, 1.0 - a_TexCoord.y);
	gl_Position = u_Camera.ViewProjectionMatrix * vec4(world, 1.0);
}

#version 450 core
#pragma stage : frag
#include <LuxGBuffer.glslh>
#include <Samplers.glslh>

layout(location = 0) in vec3 v_ViewNormal;
layout(location = 1) in vec3 v_ViewPosition;
// Tested at every sample, not once a pixel, or MSAA cannot smooth a cut-out edge (no effect with one sample).
layout(location = 2) sample in vec2 v_TexCoord;

layout(set = 0, binding = 0) uniform texture2D u_PropAlbedo;
layout(set = 0, binding = 1) uniform texture2D u_PropNormal;
layout(set = 0, binding = 2) uniform texture2D u_PropRoughness;

layout(push_constant) uniform Part
{
	mat4 Local;
	vec4 Color;
} u_Part;

layout(location = 0) out vec4 o_GBufferBaseColor;
layout(location = 1) out vec4 o_GBufferViewNormal;
layout(location = 2) out vec4 o_GBufferMetalRoughAO;
layout(location = 3) out uvec2 o_GBufferMaterialObjectID;
layout(location = 4) out vec4 o_Emissive;

void main()
{
	vec4 albedo = texture(sampler2D(u_PropAlbedo, r_LinearSampler), v_TexCoord) * vec4(u_Part.Color.rgb, 1.0);
	vec3 detail = texture(sampler2D(u_PropNormal, r_LinearSampler), v_TexCoord).xyz * 2.0 - 1.0;
	float roughness = texture(sampler2D(u_PropRoughness, r_LinearSampler), v_TexCoord).g;
	vec3 dx = dFdx(v_ViewPosition), dy = dFdy(v_ViewPosition);
	vec2 du = dFdx(v_TexCoord), dv = dFdy(v_TexCoord);
	if (albedo.a < 0.5)
		discard;
	vec3 normal = normalize(v_ViewNormal);
	if (dot(normal, v_ViewPosition) > 0.0)
		normal = -normal;

	if (u_Part.Color.a >= 0.0)
	{
		vec3 x = cross(dy, normal), y = cross(normal, dx);
		vec3 tangent = x * du.x + y * dv.x;
		vec3 bitangent = x * du.y + y * dv.y;
		float len = max(dot(tangent, tangent), dot(bitangent, bitangent));
		if (len > 1e-18)
			normal = normalize(normal * max(detail.z, 0.01) + (tangent * detail.x + bitangent * detail.y) * inversesqrt(len));
	}
	LuxGBufferData gbuffer;
	gbuffer.BaseColor = albedo.rgb;
	gbuffer.Opacity = 1.0;
	gbuffer.ViewNormal = normal;
	gbuffer.DiffuseTransmission = 0.35; // petals and plumes are thin
	gbuffer.Metalness = 0.0;
	gbuffer.Roughness = clamp(roughness * abs(u_Part.Color.a), 0.045, 1.0);
	gbuffer.AmbientOcclusion = 1.0;
	gbuffer.Specular = 0.2;
	gbuffer.MaterialID = 0xffffffffu;
	gbuffer.ObjectID = 0u;
	gbuffer.Baked = false;
	EncodeGBuffer(gbuffer, o_GBufferBaseColor, o_GBufferViewNormal, o_GBufferMetalRoughAO, o_GBufferMaterialObjectID);
	o_Emissive = vec4(0.0);
}

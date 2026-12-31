// Blade grass, drawn into the G-buffer: each instance is one cubic Bezier blade of 15 vertices, built from the
// vertex index alone (GrassGenerate.glsl wrote the instance). Tilt places the tip, bend pushes the middle, the
// derivative gives the normal; normals are rounded across the width and edge-on blades widened in view space.

#version 450 core
#pragma stage : vert
#include <Buffers.glslh>
#include <GrassCommon.glslh>

layout(std430, set = 1, binding = 401) readonly buffer GrassBlades
{
	GrassBlade Data[];
} b_Blades;

layout(location = 0) out vec3 v_ViewNormal;
layout(location = 1) out vec3 v_ViewPosition;
layout(location = 2) out vec2 v_Along; // x 0..1 from root to tip, y the colour variation
layout(location = 3) out vec3 v_ViewClumpNormal;
layout(location = 4) out float v_Far; // 0 near, 1 where single blades are too small to shade on their own

void main()
{
	GrassBlade blade = b_Blades.Data[gl_InstanceIndex];

	// Seven pairs of vertices up the blade, then the tip.
	int row = gl_VertexIndex / 2;
	float t = float(row) / 7.0;
	float side = gl_VertexIndex == 14 ? 0.0 : ((gl_VertexIndex & 1) == 0 ? -1.0 : 1.0);

	float height = blade.ClumpHeight.w;
	vec3 up = vec3(0.0, 1.0, 0.0);
	vec3 facing = vec3(blade.FacingWindType.x, 0.0, blade.FacingWindType.y);
	vec3 across = vec3(-facing.z, 0.0, facing.x);
	float tilt = blade.Shape.y;
	vec3 tip = (facing * sin(tilt) + up * cos(tilt)) * height;
	vec3 away = up * sin(tilt) - facing * cos(tilt);
	vec3 p1 = tip / 3.0 + away * blade.Shape.z * height;
	vec3 p2 = tip * (2.0 / 3.0) + away * blade.Shape.z * height;

	float s = 1.0 - t;
	vec3 point = 3.0 * s * s * t * p1 + 3.0 * s * t * t * p2 + t * t * t * tip;
	vec3 derivative = 3.0 * s * s * p1 + 6.0 * s * t * (p2 - p1) + 3.0 * t * t * (tip - p2);
	vec3 normal = normalize(cross(across, derivative));

	float halfWidth = 0.5 * blade.Shape.x * (1.0 - t * t);
	vec3 world = blade.PositionHash.xyz + point + across * side * halfWidth;

	vec4 view = u_Camera.ViewMatrix * vec4(world, 1.0);
	vec3 viewNormal = mat3(u_Camera.ViewMatrix) * normal;
	// Seen edge on a blade is a hair that rasterizes badly and leaves the field thin: push it open sideways.
	float edgeOn = 1.0 - abs(dot(viewNormal, normalize(view.xyz)));
	vec2 open = viewNormal.xy / max(length(viewNormal.xy), 1e-4);
	view.xy += open * side * halfWidth * smoothstep(0.6, 1.0, edgeOn) * 0.8;

	v_ViewNormal = mat3(u_Camera.ViewMatrix) * normalize(normal + across * side * 0.45);
	v_ViewPosition = view.xyz;
	// Far blades take their clump's normal and colour: their own would sparkle.
	v_Far = smoothstep(3.0, 16.0, length(view.xyz));
	vec3 clumpFacing = vec3(blade.ClumpHeight.x, 0.0, blade.ClumpHeight.y);
	v_ViewClumpNormal = mat3(u_Camera.ViewMatrix) * (up * sin(tilt) - clumpFacing * cos(tilt));
	v_Along = vec2(t, mix(blade.ClumpHeight.z, blade.PositionHash.w, 0.35 * (1.0 - v_Far)));
	gl_Position = u_Camera.ProjectionMatrix * view;
}

#version 450 core
#pragma stage : frag
#include <LuxGBuffer.glslh>

layout(location = 0) in vec3 v_ViewNormal;
layout(location = 1) in vec3 v_ViewPosition;
layout(location = 2) in vec2 v_Along;
layout(location = 3) in vec3 v_ViewClumpNormal;
layout(location = 4) in float v_Far;

layout(location = 0) out vec4 o_GBufferBaseColor;
layout(location = 1) out vec4 o_GBufferViewNormal;
layout(location = 2) out vec4 o_GBufferMetalRoughAO;
layout(location = 3) out uvec2 o_GBufferMaterialObjectID;
layout(location = 4) out vec4 o_Emissive;

void main()
{
	vec3 normal = normalize(v_ViewNormal);
	// Two sided: light the face the camera sees.
	if (dot(normal, v_ViewPosition) > 0.0)
		normal = -normal;
	// The clump normal is not flipped: it stays above the ground.
	normal = normalize(mix(normal, normalize(v_ViewClumpNormal), v_Far));

	float t = v_Along.x;
	LuxGBufferData gbuffer;
	gbuffer.BaseColor = mix(vec3(0.018, 0.045, 0.008), vec3(0.16, 0.27, 0.045), t) * mix(0.85, 1.15, v_Along.y);
	gbuffer.Opacity = 1.0;
	gbuffer.ViewNormal = normal;
	gbuffer.DiffuseTransmission = 0.0;
	gbuffer.Metalness = 0.0;
	gbuffer.Roughness = mix(0.55, 0.85, v_Far);
	gbuffer.AmbientOcclusion = mix(mix(0.3, 1.0, t), 0.7, v_Far);
	// Nothing shadows the blades yet: the root, which the field would cover, reflects least.
	gbuffer.Specular = mix(0.3 * t * t, 0.03, v_Far);
	gbuffer.MaterialID = 0xffffffffu;
	gbuffer.ObjectID = 0u;
	gbuffer.Baked = false;
	EncodeGBuffer(gbuffer, o_GBufferBaseColor, o_GBufferViewNormal, o_GBufferMetalRoughAO, o_GBufferMaterialObjectID);
	o_Emissive = vec4(0.0);
}

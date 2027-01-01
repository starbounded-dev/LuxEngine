// Blade grass, drawn into the G-buffer: each instance is one cubic Bezier blade of 15 vertices, built from the
// vertex index alone (GrassGenerate.glsl wrote the instance). Tilt places the tip, bend pushes the middle, the
// derivative gives the normal; normals are rounded across the width and edge-on blades widened in view space.

#version 450 core
#pragma stage : vert
#include <Buffers.glslh>
#include <Wind.glslh>
#include <GrassCommon.glslh>
#include <GrassCurve.glslh>

layout(std430, set = 1, binding = 401) readonly buffer GrassBlades
{
	GrassBlade Data[];
} b_Blades;

layout(location = 11) out flat float v_Crowding;
layout(location = 0) out vec3 v_ViewNormal;
layout(location = 1) out vec3 v_ViewPosition;
layout(location = 2) out vec2 v_Along; // x 0..1 from root to tip, y the colour variation
layout(location = 3) out vec3 v_ViewClumpNormal;
layout(location = 4) out float v_Far; // 0 near, 1 where single blades are too small to shade on their own
layout(location = 5) out float v_Side; // -1..1 across the width
layout(location = 6) out flat uint v_Kind;
layout(location = 7) out flat float v_Blade; // 0..1, this blade's own
layout(location = 8) out flat vec4 v_Tile;
layout(location = 9) out flat vec3 v_ViewUp;
layout(location = 10) out flat vec3 v_Meadow;

void main()
{
	GrassBlade blade = b_Blades.Data[gl_InstanceIndex];

	float t, side, halfWidth;
	vec3 point, derivative, across;
	GrassCurve(blade, v_Kind, t, side, point, derivative, across, halfWidth);
	uint level = uint(blade.FacingWindType.w) / 4u;
	vec3 up = vec3(0, 1, 0);
	float tilt = blade.Shape.y;
	vec3 normal = normalize(cross(across, derivative));



	v_Side = side;
	vec4 view = u_Camera.ViewMatrix * vec4(blade.PositionHash.xyz + point, 1.0);
	vec3 viewNormal = mat3(u_Camera.ViewMatrix) * normal;
	// The two edges are set apart on screen, across the blade's own direction there. Offsetting them in the world
	// lets a blade turned edge on, or far away, drop below a pixel and draw as a flashing dotted line.
	float pixel = 2.0 * length(view.xyz) / (abs(u_Camera.ProjectionMatrix[1][1]) * u_Grass.View.x);
	mat3 toView = mat3(u_Camera.ViewMatrix);
	vec3 along3 = toView * derivative - view.xyz * (dot(toView * derivative, view.xyz) / dot(view.xyz, view.xyz));
	vec2 perp = vec2(-along3.y, along3.x);
	perp = dot(perp, perp) > 1e-10 ? normalize(perp) : vec2(1.0, 0.0);
	float projected = dot((toView * across).xy, perp);
	float want = max(0.95 * pixel, 0.5 * halfWidth) * (1.0 - t * t * t * t);
	view.xy += perp * side * max(halfWidth * abs(projected), want);

	v_ViewNormal = toView * normalize(normal + across * side * (0.4 * smoothstep(-0.35, 0.35, projected) - 0.2));
	v_ViewPosition = view.xyz;
	// Far blades take their clump's normal and colour: their own would sparkle.
	v_Far = smoothstep(3.0, 16.0, length(view.xyz));
	vec3 clumpFacing = vec3(blade.ClumpHeight.x, 0.0, blade.ClumpHeight.y);
	v_ViewClumpNormal = mat3(u_Camera.ViewMatrix) * (up * sin(tilt) - clumpFacing * cos(tilt));
	v_Along = vec2(t, mix(blade.ClumpHeight.z, blade.PositionHash.w, 0.35 * (1.0 - v_Far)));
	v_Blade = blade.PositionHash.w;
	v_Crowding = fract(blade.FacingWindType.w);
	v_Meadow = LuxMeadowTint(blade.PositionHash.xz);
	v_ViewUp = mat3(u_Camera.ViewMatrix) * up;
	// The tile view: a colour a level, every other tile darker.
	v_Tile = vec4(0.0);
	if (u_Grass.View.y > 0.0)
	{
		const vec3 levels[7] = vec3[](vec3(0.02, 0.05, 0.6), vec3(0.0, 0.35, 0.4), vec3(0.02, 0.55, 0.08), vec3(0.45, 0.45, 0.0), vec3(0.6, 0.2, 0.0), vec3(0.6, 0.01, 0.01), vec3(0.25, 0.0, 0.6));
		v_Tile = vec4(levels[min(level, 6u)] * ((gl_InstanceIndex / int(u_Grass.BladeShape.w * u_Grass.BladeShape.w)) % 2 == 0 ? 1.0 : 0.55), 1.0);
	}
	gl_Position = u_Camera.ProjectionMatrix * view;
}

#version 450 core
#pragma stage : frag
#include <LuxGBuffer.glslh>
#include <GrassCommon.glslh>

layout(set = 1, binding = 408) uniform texture2D u_BladeDetail0;
layout(set = 1, binding = 409) uniform texture2D u_BladeDetail1;
layout(set = 1, binding = 410) uniform texture2D u_BladeDetail2;
layout(set = 1, binding = 411) uniform texture2D u_BladeDetail3;
layout(location = 11) in flat float v_Crowding;
layout(location = 0) in vec3 v_ViewNormal;
layout(location = 1) in vec3 v_ViewPosition;
layout(location = 2) in vec2 v_Along;
layout(location = 3) in vec3 v_ViewClumpNormal;
layout(location = 4) in float v_Far;
layout(location = 5) in float v_Side;
layout(location = 6) in flat uint v_Kind;
layout(location = 7) in flat float v_Blade;
layout(location = 8) in flat vec4 v_Tile;
layout(location = 9) in flat vec3 v_ViewUp;
layout(location = 10) in flat vec3 v_Meadow;

layout(location = 0) out vec4 o_GBufferBaseColor;
layout(location = 1) out vec4 o_GBufferViewNormal;
layout(location = 2) out vec4 o_GBufferMetalRoughAO;
layout(location = 3) out uvec2 o_GBufferMaterialObjectID;
layout(location = 4) out vec4 o_Emissive;

void main()
{
	vec3 normal = normalize(v_ViewNormal);
	// Two sided: light the face the camera sees.
	float facing = dot(normal, -normalize(v_ViewPosition));
	normal = normalize(normal * clamp(facing * 3.0, -1.0, 1.0) + v_ViewUp * (1.0 - smoothstep(0.0, 0.4, abs(facing))) + v_ViewUp * 0.08);
	// The clump normal is not flipped: it stays above the ground.
	normal = normalize(mix(normal, normalize(v_ViewClumpNormal), v_Far));

	float t = v_Along.x;
	LuxGBufferData gbuffer;
	GrassType type = u_Grass.Types[v_Kind];
	// Root to tip along the blade, clump to clump toward the type's second tip colour.
	vec3 tipColor = mix(type.TipColor.rgb, type.ClumpColor.rgb, smoothstep(0.4, 1.0, v_Along.y));
	// A pale midrib and darker veins beside it, gone where they are thinner than a pixel.
	float vein = type.ClumpColor.a * (1.0 - v_Far);
	vec2 uv = vec2(0.5 + 0.5 * v_Side, t);
	// Compute gradients before selecting a potentially different layer per fragment.
	vec2 dx = dFdx(uv), dy = dFdy(uv);
	vec2 detail;
	switch (v_Kind)
	{
		case 1u: detail = textureGrad(sampler2D(u_BladeDetail1, r_LinearSampler), uv, dx, dy).rg; break;
		case 2u: detail = textureGrad(sampler2D(u_BladeDetail2, r_LinearSampler), uv, dx, dy).rg; break;
		case 3u: detail = textureGrad(sampler2D(u_BladeDetail3, r_LinearSampler), uv, dx, dy).rg; break;
		default: detail = textureGrad(sampler2D(u_BladeDetail0, r_LinearSampler), uv, dx, dy).rg; break;
	}
	float veins = 1.0 + vein * (detail.r - 0.5);
	gbuffer.BaseColor = mix(type.RootColor.rgb, tipColor, t) * mix(0.85, 1.15, v_Along.y) * veins;
	// A meadow is never all alive: about one blade in eight is straw, and many are dry at the tip. Both take their
	// brightness from the type's own colour, and fade where single blades are too small to see.
	float pick = fract(v_Blade * 61.7);
	float dry = (pick > 0.88 ? 0.85 : smoothstep(0.75, 1.0, t) * step(0.55, pick)) * (1.0 - v_Far);
	gbuffer.BaseColor = mix(gbuffer.BaseColor, dot(gbuffer.BaseColor, vec3(0.2126, 0.7152, 0.0722)) * vec3(1.7, 1.25, 0.55), dry);
	if (GrassSeed(v_Blade))
		gbuffer.BaseColor = mix(gbuffer.BaseColor, tipColor * vec3(1.6, 1.05, 0.65), smoothstep(0.68, 0.85, t));
	gbuffer.Opacity = 1.0;
	gbuffer.ViewNormal = normal;
	// Thin toward the tip: the sun shows through.
	gbuffer.DiffuseTransmission = type.TipColor.a * smoothstep(0.0, 0.6, t);
	// Far away a blade is a pixel or two: in its own root and tip colours it would flicker as it moves. It goes toward
	// the colour of the ground beneath it (Scene.cpp's far grass colour), which keeps the field calm.
	vec3 field = 0.58 * mix(type.RootColor.rgb, mix(type.TipColor.rgb, type.ClumpColor.rgb, 0.25), 0.5);
	float distant = smoothstep(5.0, 70.0, length(v_ViewPosition));
	gbuffer.BaseColor = mix(gbuffer.BaseColor, field * mix(0.85, 1.35, t), 0.8 * distant);
	gbuffer.BaseColor *= v_Meadow;
	gbuffer.BaseColor = mix(gbuffer.BaseColor, v_Tile.rgb, v_Tile.a);
	// And it is lit as that ground is, or blades facing away from the sun are black specks on it.
	gbuffer.ViewNormal = normalize(mix(gbuffer.ViewNormal, v_ViewUp, distant));
	gbuffer.DiffuseTransmission *= 1.0 - distant;
	gbuffer.Metalness = 0.0;
	// Glossier along the middle of the blade than at its edges.
	gbuffer.Roughness = mix(clamp(type.RootColor.a + (detail.g - 0.5) * 0.3, 0.16, 1.0), 0.85, v_Far);
	gbuffer.AmbientOcclusion = mix(mix(type.Surface.y, 1.0, t), 0.7, v_Far);
	// Denser clump centres admit less sky between neighbouring stems.
	gbuffer.AmbientOcclusion *= 1.0 - v_Crowding * (1.0 - t) * (1.0 - v_Far);
	gbuffer.Specular = mix(type.Surface.x * t * t, 0.03, v_Far);
	gbuffer.MaterialID = 0xffffffffu;
	gbuffer.ObjectID = 0u;
	gbuffer.Baked = false;
	EncodeGBuffer(gbuffer, o_GBufferBaseColor, o_GBufferViewNormal, o_GBufferMetalRoughAO, o_GBufferMaterialObjectID);
	o_Emissive = vec4(0.0);
}

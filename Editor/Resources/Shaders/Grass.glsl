// Blade grass, drawn into the G-buffer: each instance is one cubic Bezier blade of 15 vertices, built from the
// vertex index alone (GrassGenerate.glsl wrote the instance). Tilt places the tip, bend pushes the middle, the
// derivative gives the normal; normals are rounded across the width and edge-on blades widened in view space.

#version 450 core
#pragma stage : vert
#include <Buffers.glslh>
#include <Wind.glslh>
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
layout(location = 5) out float v_Side; // -1..1 across the width
layout(location = 6) out flat uint v_Kind;
layout(location = 7) out flat float v_Blade; // 0..1, this blade's own
layout(location = 8) out flat vec4 v_Tile;
layout(location = 9) out flat vec3 v_ViewUp;
layout(location = 10) out flat vec3 v_Meadow;

void main()
{
	GrassBlade blade = b_Blades.Data[gl_InstanceIndex];

	// Pairs of vertices up the blade, then the tip: seven pairs near the camera, three further away.
	v_Kind = uint(blade.FacingWindType.w) % 4u;
	uint level = uint(blade.FacingWindType.w) / 4u;
	int pairs = level > 0u ? 3 : 7;
	int row = gl_VertexIndex / 2;
	float along = float(row) / float(pairs);
	// Near the end of the first level the 15 vertices slide onto the 7 of the next, so nothing pops.
	if (level == 0u)
		along = mix(along, round(along * 3.0) / 3.0, smoothstep(0.7, 1.0, distance(blade.PositionHash.xyz, u_Grass.CameraRange.xyz) / u_Grass.BladeShape.x));
	// The bias moves vertices to where the blade bends most: the tip above 1, the root below.
	float t = pow(along, u_Grass.Types[v_Kind].Shape.z);
	v_Side = 0.0;
	float side = gl_VertexIndex == 2 * pairs ? 0.0 : ((gl_VertexIndex & 1) == 0 ? -1.0 : 1.0);

	float height = blade.ClumpHeight.w;
	vec3 up = vec3(0.0, 1.0, 0.0);
	vec3 facing = vec3(blade.FacingWindType.x, 0.0, blade.FacingWindType.y);
	vec3 across = vec3(-facing.z, 0.0, facing.x);
	float tilt = blade.Shape.y;
	vec3 tip = (facing * sin(tilt) + up * cos(tilt)) * height;
	vec3 away = up * sin(tilt) - facing * cos(tilt);
	vec3 p1 = tip / 3.0 + away * blade.Shape.z * height;
	vec3 p2 = tip * (2.0 / 3.0) + away * blade.Shape.z * height;
	p1 += across * blade.Shape.w * height * 0.2;
	p2 += across * blade.Shape.w * height * 0.3;

	// Each blade bobs in the wind at its own beat, more toward the tip, in waves that travel downwind.
	float wind = blade.FacingWindType.z;
	if (wind > 0.0)
	{
		float phase = u_RendererData.Wind.w * (2.5 + 0.35 * wind) + 6.2831853 * blade.PositionHash.w
			- dot(blade.PositionHash.xz, u_RendererData.Wind.xy) * 1.3;
		float amplitude = 0.14 * min(wind / 4.0, 1.0) * height;
		p2 += away * sin(phase + 1.2) * amplitude * 0.5;
		tip += away * sin(phase) * amplitude;
	}

	float s = 1.0 - t;
	vec3 point = 3.0 * s * s * t * p1 + 3.0 * s * t * t * p2 + t * t * t * tip;
	vec3 derivative = 3.0 * s * s * p1 + 6.0 * s * t * (p2 - p1) + 3.0 * t * t * (tip - p2);
	vec3 normal = normalize(cross(across, derivative));

	float halfWidth = 0.5 * blade.Shape.x * (1.0 - t * t);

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
	float want = max(0.75 * pixel, 0.5 * halfWidth) * (1.0 - t * t * t * t);
	view.xy += perp * side * max(halfWidth * abs(projected), want);

	v_ViewNormal = toView * normalize(normal + across * side * (projected < 0.0 ? -0.45 : 0.45));
	v_ViewPosition = view.xyz;
	// Far blades take their clump's normal and colour: their own would sparkle.
	v_Far = smoothstep(3.0, 16.0, length(view.xyz));
	vec3 clumpFacing = vec3(blade.ClumpHeight.x, 0.0, blade.ClumpHeight.y);
	v_ViewClumpNormal = mat3(u_Camera.ViewMatrix) * (up * sin(tilt) - clumpFacing * cos(tilt));
	v_Along = vec2(t, mix(blade.ClumpHeight.z, blade.PositionHash.w, 0.35 * (1.0 - v_Far)));
	v_Blade = blade.PositionHash.w;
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
	if (dot(normal, v_ViewPosition) > 0.0)
		normal = -normal;
	// The clump normal is not flipped: it stays above the ground.
	normal = normalize(mix(normal, normalize(v_ViewClumpNormal), v_Far));

	float t = v_Along.x;
	LuxGBufferData gbuffer;
	GrassType type = u_Grass.Types[v_Kind];
	// Root to tip along the blade, clump to clump toward the type's second tip colour.
	vec3 tipColor = mix(type.TipColor.rgb, type.ClumpColor.rgb, smoothstep(0.4, 1.0, v_Along.y));
	// A pale midrib and darker veins beside it, gone where they are thinner than a pixel.
	float vein = type.ClumpColor.a * (1.0 - v_Far);
	float veins = 1.0 + vein * (0.35 * exp(-30.0 * v_Side * v_Side) - 0.15 * (0.5 - 0.5 * cos(9.42478 * v_Side)));
	gbuffer.BaseColor = mix(type.RootColor.rgb, tipColor, t) * mix(0.85, 1.15, v_Along.y) * veins;
	// A meadow is never all alive: about one blade in eight is straw, and many are dry at the tip. Both take their
	// brightness from the type's own colour, and fade where single blades are too small to see.
	float pick = fract(v_Blade * 61.7);
	float dry = (pick > 0.88 ? 0.85 : smoothstep(0.75, 1.0, t) * step(0.55, pick)) * (1.0 - v_Far);
	gbuffer.BaseColor = mix(gbuffer.BaseColor, dot(gbuffer.BaseColor, vec3(0.2126, 0.7152, 0.0722)) * vec3(1.7, 1.25, 0.55), dry);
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
	gbuffer.Roughness = mix(type.RootColor.a + 0.15 * v_Side * v_Side, 0.85, v_Far);
	gbuffer.AmbientOcclusion = mix(mix(type.Surface.y, 1.0, t), 0.7, v_Far);
	// Nothing shadows the blades yet: the root, which the field would cover, reflects least.
	gbuffer.Specular = mix(type.Surface.x * t * t, 0.03, v_Far);
	gbuffer.MaterialID = 0xffffffffu;
	gbuffer.ObjectID = 0u;
	gbuffer.Baked = false;
	EncodeGBuffer(gbuffer, o_GBufferBaseColor, o_GBufferViewNormal, o_GBufferMetalRoughAO, o_GBufferMaterialObjectID);
	o_Emissive = vec4(0.0);
}

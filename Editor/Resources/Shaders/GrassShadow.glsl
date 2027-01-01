// Individual blade shadows and a dithered terrain canopy share the sun cascades.
#version 450 core
#pragma stage : vert
#include <Buffers.glslh>
// Not Samplers.glslh: its implicit-lod helpers do not compile in a vertex stage.
layout(set = 3, binding = 1) uniform sampler r_PointSampler;
layout(set = 3, binding = 2) uniform sampler r_LinearSampler;
#include <GrassCommon.glslh>
#include <GrassTerrain.glslh>

layout(push_constant) uniform Patch
{
	ivec4 First; // xy the first 8 m tile, z cascade, w tiles a side
} u_Patch;

layout(location = 0) out float v_Height;
layout(location = 1) out float v_Coverage;

const int quads = 32; // a side of a tile: 25 cm

#include <GrassCurve.glslh>
layout(std430, set = 1, binding = 401) readonly buffer GrassBlades { GrassBlade Data[]; } b_Blades;
void main()
{
	if (u_Patch.First.w == 0)
	{
		GrassBlade blade = b_Blades.Data[gl_InstanceIndex];
		uint kind;
		float t, side, halfWidth;
		vec3 point, derivative, across;
		GrassCurve(blade, kind, t, side, point, derivative, across, halfWidth);
		vec3 world = blade.PositionHash.xyz + point + across * halfWidth * side;
		gl_Position = u_DirShadow.DirLightMatrices[u_Patch.First.z] * vec4(world, 1.0);
		v_Height = -1.0;
		// Lose coverage before a tile can leave the near caster list.
		v_Coverage = 1.0 - smoothstep(7.0, 13.0, distance(blade.PositionHash.xz, u_Grass.CameraRange.xz));
		return;
	}
	ivec2 vertex = ivec2(gl_VertexIndex % (quads + 1), gl_VertexIndex / (quads + 1));
	ivec2 tile = u_Patch.First.xy + ivec2(gl_InstanceIndex % u_Patch.First.w, gl_InstanceIndex / u_Patch.First.w);
	ivec2 cell = tile * quads + vertex; // the same along the shared edge of two tiles
	vec2 local = vec2(cell) * (u_Grass.BladeShape.z / float(quads));

	float size = u_Grass.Terrain.x;
	vec2 grid = (local + 0.5 * size) / u_Grass.Terrain.y;
	bool outside = any(lessThan(grid, vec2(0.0))) || any(greaterThan(grid, vec2(u_Grass.Terrain.z - 1.0)));
	grid = clamp(grid, vec2(0.0), vec2(u_Grass.Terrain.z - 1.0));

	vec4 weights = textureLod(sampler2D(u_GrassMask, r_LinearSampler), (grid + 0.5) / u_Grass.Terrain.z, 0.0);
	float grown = 0.0, tall = 0.0;
	for (int layer = 0; layer < 4; layer++)
	{
		float weight = weights[layer] * u_Grass.Types[layer].Surface.w;
		grown += weight;
		tall += weight * u_Grass.Types[layer].Size.x;
	}
	// A ragged top, so the edge of the shadow is not a sheet's.
	uint n = uint(cell.x) * 1597334677u ^ uint(cell.y) * 3812015801u;
	float ragged = mix(0.35, 0.9, float((n * 1597334677u) >> 8) / 16777216.0);
	v_Height = outside || grown <= 0.0 ? 0.0 : tall / grown * min(grown, 1.0) * ragged
		* (1.0 - clamp(length(TrailLean(local, 0.0)), 0.0, 1.0)); // nothing stands in a track

	vec3 world = (u_Grass.Model * vec4(local.x, TerrainHeight(grid) + v_Height, local.y, 1.0)).xyz;
	// The 50 m canopy snaps by 5 m. Its nearest edge is always at least
	// 22.5 local metres away. Fade radially inside that inscribed circle.
	v_Coverage = 0.55 * (1.0 - smoothstep(12.0, 22.0, distance(local, u_Grass.View.zw)));
	gl_Position = u_DirShadow.DirLightMatrices[u_Patch.First.z] * vec4(world, 1.0);
}

#version 450 core
#pragma stage : frag

layout(location = 0) in float v_Height;
layout(location = 1) in float v_Coverage;

void main()
{
	// Bare ground casts nothing; grass covers a little over half.
	float dither = fract(52.9829189 * fract(dot(floor(gl_FragCoord.xy), vec2(0.06711056, 0.00583715))));
	if (dither >= v_Coverage || (v_Height >= 0.0 && v_Height < 0.08))
		discard;
}

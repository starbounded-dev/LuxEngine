// Places a grass type's mesh (flowers, plumes) over its painted layer: one instance a possible spot on a jittered
// lattice around the camera, as the talk places artist assets by compute. GrassRenderer draws them indirectly.

#version 450 core
#pragma stage : comp
#include <Buffers.glslh>
#include <Samplers.glslh>
#include <GrassCommon.glslh>
#include <GrassTerrain.glslh>

layout(local_size_x = 8, local_size_y = 8) in;

layout(std430, set = 1, binding = 406) writeonly buffer GrassPropInstances { GrassProp Data[]; } b_Props;
layout(std430, set = 1, binding = 407) buffer GrassPropArguments { uint Data[]; } b_Arguments;

layout(push_constant) uniform Spots
{
	ivec4 Cell; // xy the first lattice cell, z the grass type, w signed part count (negative disables cards) for its mesh's submeshes
} u_Spots;

vec4 Random(uvec3 v)
{
	v = v * 1664525u + 1013904223u;
	v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y;
	v ^= v >> 16u;
	v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y;
	return vec4(v, v.x ^ v.z) / 4294967295.0;
}

void main()
{
	uint kind = uint(u_Spots.Cell.z);
	GrassType type = u_Grass.Types[kind];
	ivec2 cell = u_Spots.Cell.xy + ivec2(gl_GlobalInvocationID.xy);
	vec4 random = Random(uvec3(uvec2(cell), 11u + kind));
	vec2 local = (vec2(cell) + random.xy) / sqrt(type.Shape.w);
	float size = u_Grass.Terrain.x;
	vec2 grid = (local + 0.5 * size) / u_Grass.Terrain.y;
	if (any(lessThan(grid, vec2(0.0))) || any(greaterThan(grid, vec2(u_Grass.Terrain.z - 1.0))))
		return;

	// Only where its layer is painted, thinner toward the paint's edge.
	vec4 weights = textureLod(sampler2D(u_GrassMask, r_LinearSampler), (grid + 0.5) / u_Grass.Terrain.z, 0.0);
	if (random.z >= weights[kind])
		return;

	vec3 position = (u_Grass.Model * vec4(local.x, TerrainHeight(grid), local.y, 1.0)).xyz;
	float distanceToCamera = distance(position, u_Grass.CameraRange.xyz);
	float scale = mix(0.75, 1.25, random.w) * (1.0 - smoothstep(0.8 * GRASS_PROP_REACH, GRASS_PROP_REACH, distanceToCamera));
	if (scale < 0.05)
		return;
	vec4 clip = u_Camera.ViewProjectionMatrix * vec4(position, 1.0);
	float reach = 2.0 * max(abs(u_Camera.ProjectionMatrix[0][0]), abs(u_Camera.ProjectionMatrix[1][1]));
	// Near ones are kept whatever the view: they cast shadows into it.
	// Keep a nested, world-stable sample of the distant population.
	float farMix = smoothstep(28.0, 55.0, distanceToCamera);
	float keep = mix(1.0, 0.25, farMix);
	if (Random(uvec3(uvec2(cell), 37u + kind)).x >= keep)
		return;
	scale *= inversesqrt(keep);
	if (distanceToCamera > 48.0 && (clip.w < -2.0 || abs(clip.x) > clip.w + reach || abs(clip.y) > clip.w + reach))
		return;

	// Jitter the switch per plant, never per frame. One bank per representation
	// keeps the vertex and indirect work proportional to the chosen geometry.
	bool card = u_Spots.Cell.w > 0 && distanceToCamera > 30.0 + 10.0 * Random(uvec3(uvec2(cell), 53u + kind)).y;
	uint bank = kind + (card ? 4u : 0u);
	uint first = bank * 4u * 5u + 1u;
	uint index = atomicAdd(b_Arguments.Data[first], 1u);
	if (index >= GRASS_PROPS_PER_TYPE)
	{
		atomicMin(b_Arguments.Data[first], GRASS_PROPS_PER_TYPE);
		return;
	}
	for (int submesh = 1; submesh < abs(u_Spots.Cell.w); submesh++)
		atomicAdd(b_Arguments.Data[first + uint(submesh) * 5u], 1u);

	// Pushed over like the blades around it (xy of the lean is local XZ, turned to the world's).
	vec2 push = TrailLean(local, 1.0);
	vec3 way = mat3(u_Grass.Model) * vec3(push.x, 0.0, push.y);
	GrassProp prop;
	prop.PositionScale = vec4(position, scale);
	float yaw = random.z * 571.0;
	prop.FacingLean = vec4(cos(yaw), sin(yaw), way.xz);
	b_Props.Data[bank * GRASS_PROPS_PER_TYPE + index] = prop;
}

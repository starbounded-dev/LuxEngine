// Blade grass, after Sucker Punch's "Procedural Grass in Ghost of Tsushima" (GDC 2021): one thread per possible
// blade of a tile. A grid position plus a random offset, distance and view culling, the terrain's height and
// grass mask there, then 16 floats for each surviving blade into the tile's slot and one more instance in the
// tile's indirect draw.

#version 450 core
#pragma stage : comp
#include <Buffers.glslh>
#include <Samplers.glslh>
#include <GrassCommon.glslh>

layout(local_size_x = 8, local_size_y = 8) in;

layout(std430, set = 1, binding = 401) writeonly buffer GrassBlades
{
	GrassBlade Data[];
} b_Blades;

// DrawIndexedIndirectCommand: five uints a tile, the second the instance count.
layout(std430, set = 1, binding = 402) buffer GrassArguments
{
	uint Data[];
} b_Arguments;

layout(set = 1, binding = 403) uniform texture2D u_GrassHeights; // local metres, one texel a terrain sample
layout(set = 1, binding = 404) uniform texture2D u_GrassMask;    // the terrain's paint weights; layer 0 grows grass

layout(push_constant) uniform Tile
{
	ivec4 Cell; // xy tile coordinates in tiles from the terrain's centre, z slot
} u_Tile;

// pcg3d: Jarzynski and Olano, "Hash Functions for GPU Rendering".
vec3 Random(uvec3 v)
{
	v = v * 1664525u + 1013904223u;
	v.x += v.y * v.z;
	v.y += v.z * v.x;
	v.z += v.x * v.y;
	v ^= v >> 16u;
	v.x += v.y * v.z;
	v.y += v.z * v.x;
	v.z += v.x * v.y;
	return vec3(v >> 8u) / 16777216.0;
}

// On the rendered and collided triangles: each quad splits along its (0,0)-(1,1) diagonal (Terrain::GetHeight).
float TerrainHeight(vec2 grid)
{
	ivec2 cell = min(ivec2(grid), ivec2(int(u_Grass.Terrain.z) - 2));
	vec2 f = grid - vec2(cell);
	float h00 = texelFetch(sampler2D(u_GrassHeights, r_PointSampler), cell, 0).r;
	float h11 = texelFetch(sampler2D(u_GrassHeights, r_PointSampler), cell + 1, 0).r;
	if (f.y >= f.x)
	{
		float h01 = texelFetch(sampler2D(u_GrassHeights, r_PointSampler), cell + ivec2(0, 1), 0).r;
		return h00 + (h11 - h01) * f.x + (h01 - h00) * f.y;
	}
	float h10 = texelFetch(sampler2D(u_GrassHeights, r_PointSampler), cell + ivec2(1, 0), 0).r;
	return h00 + (h10 - h00) * f.x + (h11 - h10) * f.y;
}

const float c_ClumpSize = 0.7;  // metres between clump points
const float c_ClumpPull = 0.3;  // how far a blade moves to its clump's point

// The nearest of the jittered points around a position, one in each cell of a grid over the whole terrain.
vec2 NearestClump(vec2 position, out vec3 random)
{
	ivec2 home = ivec2(floor(position / c_ClumpSize));
	float best = 1e9;
	vec2 nearest = position;
	for (int z = -1; z <= 1; z++)
	{
		for (int x = -1; x <= 1; x++)
		{
			ivec2 cell = home + ivec2(x, z);
			vec3 jitter = Random(uvec3(uvec2(cell), 3u));
			vec2 point = (vec2(cell) + jitter.xy) * c_ClumpSize;
			float d = dot(point - position, point - position);
			if (d < best)
			{
				best = d;
				nearest = point;
				random = Random(uvec3(uvec2(cell), 4u));
			}
		}
	}
	return nearest;
}

void main()
{
	uint perSide = uint(u_Grass.BladeShape.w);
	float tileSize = u_Grass.BladeShape.z;
	float spacing = tileSize / float(perSide);
	ivec2 lane = u_Tile.Cell.xy * int(perSide) + ivec2(gl_GlobalInvocationID.xy);
	vec3 random = Random(uvec3(uvec2(lane), 1u));
	vec3 more = Random(uvec3(uvec2(lane), 2u));
	vec2 local = (vec2(lane) + random.xy) * spacing;

	vec3 clump;
	vec2 centre = NearestClump(local, clump);
	vec2 away = local - centre;
	local = mix(local, centre, c_ClumpPull);

	float size = u_Grass.Terrain.x;
	vec2 grid = (local + 0.5 * size) / u_Grass.Terrain.y;
	if (any(lessThan(grid, vec2(0.0))) || any(greaterThan(grid, vec2(u_Grass.Terrain.z - 1.0))))
		return;

	vec3 position = (u_Grass.Model * vec4(local.x, TerrainHeight(grid), local.y, 1.0)).xyz;
	float range = u_Grass.CameraRange.w;
	float distanceToCamera = distance(position, u_Grass.CameraRange.xyz);
	if (distanceToCamera > range)
		return;

	float mask = texture(sampler2D(u_GrassMask, r_LinearSampler), (grid + 0.5) / u_Grass.Terrain.z).r;
	float height = u_Grass.BladeShape.x * mix(0.7, 1.3, clump.x) * mix(0.8, 1.2, random.z) * mask * (1.0 - smoothstep(0.75 * range, range, distanceToCamera));
	if (height < 0.02)
		return;

	// The view frustum's sides, with the blade's reach as a margin.
	vec4 clip = u_Camera.ViewProjectionMatrix * vec4(position + vec3(0.0, 0.5 * height, 0.0), 1.0);
	float reach = height * max(abs(u_Camera.ProjectionMatrix[0][0]), abs(u_Camera.ProjectionMatrix[1][1]));
	if (clip.w < -height || abs(clip.x) > clip.w + reach || abs(clip.y) > clip.w + reach)
		return;

	// A blade leans out from its clump's centre, the clump as a whole one way, and each blade its own a little.
	float clumpAngle = 6.2831853 * clump.y;
	vec2 clumpFacing = vec2(cos(clumpAngle), sin(clumpAngle));
	float angle = 6.2831853 * more.x;
	vec2 lean = clumpFacing + 0.8 * away / max(length(away), 1e-4) + 0.7 * vec2(cos(angle), sin(angle));
	vec3 facing = mat3(u_Grass.Model) * vec3(lean.x, 0.0, lean.y);
	vec3 clumpWorld = mat3(u_Grass.Model) * vec3(clumpFacing.x, 0.0, clumpFacing.y);
	GrassBlade blade;
	blade.PositionHash = vec4(position, more.y);
	blade.FacingWindType = vec4(facing.xz / max(length(facing.xz), 1e-4), 0.0, 0.0);
	blade.ClumpHeight = vec4(clumpWorld.xz / max(length(clumpWorld.xz), 1e-4), clump.z, height);
	blade.Shape = vec4(u_Grass.BladeShape.y * mix(0.75, 1.25, more.z), mix(0.25, 0.85, more.y), mix(0.08, 0.3, random.x), 0.0);

	uint slot = uint(u_Tile.Cell.z);
	uint index = atomicAdd(b_Arguments.Data[slot * 5u + 1u], 1u);
	b_Blades.Data[slot * perSide * perSide + index] = blade;
}

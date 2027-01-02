// Blade grass, after Sucker Punch's "Procedural Grass in Ghost of Tsushima" (GDC 2021): one thread per possible
// blade of a tile. A grid position plus a random offset, distance and view culling, the terrain's height and
// grass mask there, then 16 floats for each surviving blade into the tile's slot and one more instance in the
// tile's indirect draw.

#version 450 core
#pragma stage : comp
#include <Buffers.glslh>
#include <Samplers.glslh>
#include <GrassCommon.glslh>
#include <GrassTerrain.glslh>
#include <Wind.glslh>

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

layout(push_constant) uniform Tile
{
	ivec4 Cell; // xy tile coordinates in 5 m tiles from the terrain's centre, z slot, w lane stride (1, 2, 4 ... 64)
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

// The nearest of the jittered points around a position, one in each cell of a grid over the whole terrain.
vec2 NearestClump(vec2 position, float size, out vec3 random)
{
	ivec2 home = ivec2(floor(position / size));
	float best = 1e9;
	vec2 nearest = position;
	for (int z = -1; z <= 1; z++)
	{
		for (int x = -1; x <= 1; x++)
		{
			ivec2 cell = home + ivec2(x, z);
			vec3 jitter = Random(uvec3(uvec2(cell), 3u));
			vec2 point = (vec2(cell) + jitter.xy) * size;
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

// Interpolating opposite vectors through zero flips a blade during a gust.
vec2 TurnGrass(vec2 direction, vec2 target, float amount)
{
	if (amount <= 0.0 || dot(target, target) < 1e-8)
		return direction;
	float angle = atan(direction.x * target.y - direction.y * target.x, dot(direction, target)) * amount;
	return mat2(cos(angle), sin(angle), -sin(angle), cos(angle)) * direction;
}

void main()
{
	uint perSide = uint(u_Grass.BladeShape.w);
	float tileSize = u_Grass.BladeShape.z;
	float spacing = tileSize / float(perSide);
	// A tile twice as large takes every second blade of the same lattice each way, so the blades that carry on
	// into the next level stand exactly where they stood.
	int stride = u_Tile.Cell.w;
	ivec2 lane = u_Tile.Cell.xy * int(perSide) + ivec2(gl_GlobalInvocationID.xy) * stride;
	vec3 random = Random(uvec3(uvec2(lane), 1u));
	vec3 more = Random(uvec3(uvec2(lane), 2u));
	vec3 extra = Random(uvec3(uvec2(lane), 5u));
	// A blade belongs to the levels up to the number of times two divides its place in the lattice.
	int widest = int(u_Grass.BladeShape.y);
	int last = (lane.x | lane.y) == 0 ? widest : min(findLSB(lane.x | lane.y), widest);
	// Placed anywhere in its last level's cell, so the few blades of a far tile do not stand in rows. It depends on
	// the lattice place alone: a blade never moves as levels change.
	vec2 local = (vec2(lane) + random.xy * float(1 << last)) * spacing;
	float size = u_Grass.Terrain.x;

	// The blade's kind: one of the layers painted here, as likely as its paint weight, so two kinds of grass
	// mix blade by blade across a painted edge.
	vec2 uv = ((local + 0.5 * size) / u_Grass.Terrain.y + 0.5) / u_Grass.Terrain.z;
	vec4 weights = texture(sampler2D(u_GrassMask, r_LinearSampler), uv);
	weights *= vec4(u_Grass.Types[0].Surface.w, u_Grass.Types[1].Surface.w, u_Grass.Types[2].Surface.w, u_Grass.Types[3].Surface.w);
	float grown = weights.x + weights.y + weights.z + weights.w;
	if (grown <= 0.0)
		return;
	if (extra.z >= smoothstep(0.0, 1.0, grown))
		return;
	float pick = extra.x * grown;
	uint kind = pick < weights.x ? 0u : (pick < weights.x + weights.y ? 1u : (pick < weights.x + weights.y + weights.z ? 2u : 3u));
	GrassType type = u_Grass.Types[kind];

	vec3 clump;
	vec2 centre = NearestClump(local, type.Clump.x, clump);
	vec2 away = local - centre;
	local = mix(local, centre, type.Clump.y);

	vec2 grid = (local + 0.5 * size) / u_Grass.Terrain.y;
	if (any(lessThan(grid, vec2(0.0))) || any(greaterThan(grid, vec2(u_Grass.Terrain.z - 1.0))))
		return;

	vec3 position = (u_Grass.Model * vec4(local.x, TerrainHeight(grid), local.y, 1.0)).xyz;
	vec3 groundUp = TerrainWorldNormal(grid);
	float range = u_Grass.CameraRange.w;
	float distanceToCamera = distance(position, u_Grass.CameraRange.xyz);
	if (distanceToCamera > range)
		return;

	// A blade shrinks away before its last level ends, and the ones that carry on widen to cover for those that left.
	float keep = 1.0;
	float widen = 1.0;
	for (int level = 0; level < widest; level++)
	{
		float end = u_Grass.BladeShape.x * float(1 << level);
		float gone = smoothstep(0.7 * end, end, distanceToCamera);
		widen *= mix(1.0, 1.7, gone);
		if (level == last)
			keep = 1.0 - gone;
	}

	// Paint also sets how tall: a faded edge of paint grows short grass.
	float height = (GrassSeed(more.y) ? 1.24 : 1.0) * type.Size.x * (1.0 + type.Size.y * (2.0 * random.z - 1.0)) * (1.0 + type.Shape.x * (2.0 * clump.x - 1.0))
		* mix(0.65, 1.0, min(grown, 1.0)) * keep * (1.0 - smoothstep(0.8 * range, range, distanceToCamera));
	if (height < 0.02)
		return;

	// The view frustum's sides, with the blade's reach as a margin.
	vec4 clip = u_Camera.ViewProjectionMatrix * vec4(position + groundUp * 0.5 * height, 1.0);
	float reach = height * max(abs(u_Camera.ProjectionMatrix[0][0]), abs(u_Camera.ProjectionMatrix[1][1]));
	if (clip.w < -height || abs(clip.x) > clip.w + reach || abs(clip.y) > clip.w + reach)
		return;

	// A blade leans with its clump, out from the clump's centre, and a little its own way.
	// Test a conservative box against a terrain cross-section. A whole projected
	// box must fit inside one terrain cell's lower height bound.
	if (distanceToCamera > 12.0 && height < 1.0 && widen * type.Size.z < 0.5)
	{
		mat4 inverseModel = inverse(u_Grass.Model);
		vec3 eye = (inverseModel * vec4(u_Grass.CameraRange.xyz, 1.0)).xyz;
		vec3 root = vec3(local.x, TerrainHeight(grid), local.y);
		vec3 extent = (2.0 * height + widen * type.Size.z) * vec3(length(inverseModel[0].xyz),
			length(inverseModel[1].xyz), length(inverseModel[2].xyz));
		vec3 probe = mix(eye, root, 0.25);
		vec2 sampleGrid = (probe.xz + 0.5 * size) / u_Grass.Terrain.y;
		vec2 margin = min(fract(sampleGrid), 1.0 - fract(sampleGrid));
		if (all(greaterThanEqual(sampleGrid, vec2(0))) && all(lessThan(sampleGrid, vec2(u_Grass.Terrain.z - 1.0)))
			&& all(greaterThan(margin * u_Grass.Terrain.y, extent.xz * 0.25)))
		{
			ivec2 cell = ivec2(sampleGrid);
			float floorHeight = 1e30;
			for (int i = 0; i < 4; ++i)
				floorHeight = min(floorHeight, texelFetch(sampler2D(u_GrassHeights, r_PointSampler), cell + ivec2(i & 1, i >> 1), 0).r);
			if (probe.y + extent.y * 0.25 < floorHeight)
				return;
		}
	}

	float clumpAngle = 6.2831853 * clump.y;
	vec2 clumpFacing = vec2(cos(clumpAngle), sin(clumpAngle));
	float angle = 6.2831853 * more.x;
	vec2 own = vec2(cos(angle), sin(angle));
	vec2 lean = clumpFacing * type.Clump.z + away / max(length(away), 1e-4) * type.Clump.w + own * type.Shape.y;
	lean = dot(lean, lean) > 1e-6 ? lean : own;
	vec3 facing = mat3(u_Grass.Model) * vec3(lean.x, 0.0, lean.y);
	vec3 clumpWorld = mat3(u_Grass.Model) * vec3(clumpFacing.x, 0.0, clumpFacing.y);
	vec2 facingXZ = facing.xz / max(length(facing.xz), 1e-4);
	vec2 clumpXZ = clumpWorld.xz / max(length(clumpWorld.xz), 1e-4);

	// The wind turns blades and clumps its way and leans them over: the clump too, so gusts show far away.
	float wind = LuxWindSpeed(position.xz);
	float turned = clamp(wind * 0.1, 0.0, 0.85);
	vec2 downwind = u_RendererData.Wind.xy;
	facingXZ = TurnGrass(facingXZ, downwind, turned);
	facingXZ = dot(facingXZ, facingXZ) > 1e-6 ? normalize(facingXZ) : downwind;
	clumpXZ = TurnGrass(clumpXZ, downwind, turned);
	clumpXZ = dot(clumpXZ, clumpXZ) > 1e-6 ? normalize(clumpXZ) : downwind;

	// Pushed over by a body, or lying in its track.
	vec2 push = TrailLean(local, 1.0);
	float down = clamp(length(push), 0.0, 1.0);
	if (down > 0.02)
	{
		vec3 world = mat3(u_Grass.Model) * vec3(push.x, 0.0, push.y);
		vec2 way = world.xz / max(length(world.xz), 1e-4);
		facingXZ = TurnGrass(facingXZ, way, min(down * 2.0, 1.0));
		facingXZ = dot(facingXZ, facingXZ) > 1e-6 ? normalize(facingXZ) : way;
		clumpXZ = TurnGrass(clumpXZ, way, min(down * 2.0, 1.0));
		clumpXZ = dot(clumpXZ, clumpXZ) > 1e-6 ? normalize(clumpXZ) : way;
		wind *= 1.0 - down;
	}

	GrassBlade blade;
	blade.PositionHash = vec4(position, more.y);
	// Facing as an angle; the ground normal XZ packed beside it. Clump facing stays world XZ.
	uint packedX = uint(clamp(groundUp.x * 0.5 + 0.5, 0.0, 1.0) * 4095.0 + 0.5);
	uint packedZ = uint(clamp(groundUp.z * 0.5 + 0.5, 0.0, 1.0) * 4095.0 + 0.5);
	blade.FacingWindType = vec4(atan(facingXZ.y, facingXZ.x), float(packedX | (packedZ << 12)) / 16777215.0, wind,
		float(kind + 4u * uint(findLSB(stride))) + 0.35 * min(grown, 1.0) * (1.0 - smoothstep(0.0, type.Clump.x, length(away))));
	blade.ClumpHeight = vec4(clumpXZ, clump.z, height);
	float tilt = min(mix(type.Lean.x, type.Lean.y, more.y) + min(wind * 0.05, 0.7), 1.5);
	blade.Shape = vec4(type.Size.z * mix(0.75, 1.25, more.z) * widen, mix(tilt, 1.5, down),
		mix(type.Lean.z, type.Lean.w, random.x) * (1.0 - 0.8 * down), type.Size.w * (2.0 * extra.y - 1.0));

	uint slot = uint(u_Tile.Cell.z);
	uint index = atomicAdd(b_Arguments.Data[slot * 5u + 1u], 1u);
	b_Blades.Data[slot * perSide * perSide + index] = blade;
}

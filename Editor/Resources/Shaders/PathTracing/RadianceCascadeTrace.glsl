// ----------------------------------------------------------
// -- Lux radiance cascades: trace one cascade and merge it --
// ----------------------------------------------------------
//
// One invocation per ray of the cascade (probe x octahedral cell). The ray covers the cascade's world-space interval [0, r0 * 4^level]. A hit returns
// the emission plus one sampled direct light (next-event estimation) at the hit and ends the interval (T = 0). A miss leaves T = 1
// and takes the merged radiance of the next cascade, bilinearly from the four surrounding parent probes weighted by depth and normal
// (RCProbeWeight). Past the last cascade a miss is the environment. Rays below the probe's horizon carry no light for it.
// Dispatched from the last cascade down to level 0; see docs/RADIANCE_CASCADES.md.
//
#version 460 core
#pragma stage : comp
#extension GL_EXT_ray_query : require
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_samplerless_texture_functions : require

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#include <PathTraceCommon.glslh>
#include <RadianceCascadeCommon.glslh>

layout(set = 1, binding = 200) uniform texture2D u_RCProbePos;      // xyz position, a = 1 where the probe sees a surface
layout(set = 1, binding = 201) uniform texture2D u_RCProbeNormal;   // xyz normal, a = world size of a pixel at the probe
layout(set = 1, binding = 204) uniform texture2D u_RCParent;
layout(set = 1, binding = 208) uniform texture2D u_RCProbeLinks;    // visibility of each probe's four parents (RadianceCascadeLinks.glsl)        // merged radiance of the cascade above
layout(rgba16f, set = 1, binding = 205) uniform writeonly image2D o_RCCascade;

vec3 RCMergeParent(RCConfig cfg, ivec2 probe, ivec2 cell, ivec2 atlas, vec3 P, vec3 N, float footprint)
{
	const vec4 links = texelFetch(u_RCProbeLinks, atlas, 0);
	const uint parentLevel = cfg.Level + 1u;
	const ivec2 parentGrid = ivec2(RCProbeGrid(parentLevel, cfg.Spacing));
	const ivec2 atlasOrigin = RCAtlasOrigin(parentLevel, cfg.Spacing);
	const int parentTile = int(1u << (cfg.Log2Tile + parentLevel));
	const vec2 q = (vec2(probe) + 0.5) * 0.5 - 0.5;
	const ivec2 base = ivec2(floor(q));
	const vec2 f = q - vec2(base);
	const float tolerance = footprint * float(cfg.Spacing << parentLevel) * 0.5;

	vec3 sum = vec3(0.0);
	float weightSum = 0.0;
	vec3 nearest = vec3(0.0);
	float nearestBilinear = -1.0;
	for (int i = 0; i < 4; i++)
	{
		const ivec2 o = ivec2(i & 1, i >> 1);
		const ivec2 parent = clamp(base + o, ivec2(0), parentGrid - 1);
		const vec4 parentPos = texelFetch(u_RCProbePos, atlasOrigin + parent, 0);
		if (parentPos.w < 0.5)
			continue;
		const vec4 parentNormal = texelFetch(u_RCProbeNormal, atlasOrigin + parent, 0);
		const float bilinear = (o.x == 0 ? 1.0 - f.x : f.x) * (o.y == 0 ? 1.0 - f.y : f.y);
		// The four parent directions inside this cell.
		const ivec2 texel = parent * parentTile + cell * 2;
		const vec3 radiance = 0.25 * (texelFetch(u_RCParent, texel, 0).rgb + texelFetch(u_RCParent, texel + ivec2(1, 0), 0).rgb
			+ texelFetch(u_RCParent, texel + ivec2(0, 1), 0).rgb + texelFetch(u_RCParent, texel + ivec2(1, 1), 0).rgb);
		const float weight = bilinear * RCProbeWeight(P, N, tolerance, parentPos.xyz, parentNormal.xyz) * links[i];
		sum += radiance * weight;
		weightSum += weight;
		if (bilinear > nearestBilinear)
		{
			nearestBilinear = bilinear;
			nearest = radiance;
		}
	}
	if (weightSum > 1e-5)
		return sum / weightSum;
	return nearestBilinear >= 0.0 ? nearest : vec3(0.0);
}

void main()
{
	const ivec2 texel = ivec2(gl_GlobalInvocationID.xy);
	const RCConfig cfg = RCGetConfig();
	const uint tile = 1u << (cfg.Log2Tile + cfg.Level);
	const uvec2 grid = RCProbeGrid(cfg.Level, cfg.Spacing);
	if (texel.x >= int(grid.x * tile) || texel.y >= int(grid.y * tile))
		return;

	const ivec2 probe = texel / int(tile);
	const ivec2 cell = texel % int(tile);
	const ivec2 atlas = RCAtlasOrigin(cfg.Level, cfg.Spacing) + probe;
	const vec4 probePos = texelFetch(u_RCProbePos, atlas, 0);
	if (probePos.w < 0.5)
	{
		imageStore(o_RCCascade, texel, vec4(0.0));
		return;
	}
	const vec4 probeNormal = texelFetch(u_RCProbeNormal, atlas, 0);
	const vec3 P = probePos.xyz;
	const vec3 N = probeNormal.xyz;
	const float footprint = probeNormal.w;

	const uint frame = u_Push.SizeFrameBounces.z;
	g_Rng = PCG(uint(texel.x) + PCG(uint(texel.y) + PCG(frame * 6151u + cfg.Level * 977u + 11u)));
	const vec2 jitter = vec2(Rand(), Rand());
	const vec3 dir = RCOctDecode((vec2(cell) + jitter) / float(tile));
	if (dot(dir, N) <= 0.0)
	{
		imageStore(o_RCCascade, texel, vec4(0.0));
		return;
	}

	const float r0 = RCBaseInterval();
	const float tMin = RCIntervalStart(cfg.Level, r0);
	const float tMax = RCIntervalEnd(cfg.Level, cfg.Levels, r0);
	const bool last = cfg.Level + 1u >= cfg.Levels;
	g_ConeWidth = footprint;
	g_ConeAngle = 0.002;
	g_TraceTMax = tMax - tMin;
	Surface s;
	const bool hit = TraceClosest(P + N * 2e-3 + dir * tMin, dir, s);

	vec3 radiance = vec3(0.0);
	if (hit)
		radiance = s.Emission + DirectLight(s, -dir, true);
	else if (last)
		radiance = Environment(dir);
	else
		radiance = RCMergeParent(cfg, probe, cell, atlas, P, N, footprint);
	imageStore(o_RCCascade, texel, vec4(FinishPathTraceSample(radiance, 16.0), 1.0));
}

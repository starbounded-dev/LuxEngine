// ------------------------------------------------------------
// -- Lux radiance cascades: probe-to-parent visibility links --
// ------------------------------------------------------------
//
// One invocation per texel of the probe atlas, after RadianceCascadeProbes.glsl. For each of a probe's four bilinear parents one segment
// ray tests whether the parent can see the probe. RadianceCascadeTrace.glsl multiplies the merge weights by these links, so radiance does
// not leak through walls thinner than the parent spacing. Top-level probes have no parents (all links 1). See docs/RADIANCE_CASCADES.md.
//
#version 460 core
#pragma stage : comp
#extension GL_EXT_ray_query : require
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_samplerless_texture_functions : require

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#include <PathTraceCommon.glslh>
#include <RadianceCascadeCommon.glslh>

layout(set = 1, binding = 200) uniform texture2D u_RCProbePos;
layout(set = 1, binding = 201) uniform texture2D u_RCProbeNormal;
layout(rgba16f, set = 1, binding = 207) uniform writeonly image2D o_RCProbeLinks;

void main()
{
	const ivec2 texel = ivec2(gl_GlobalInvocationID.xy);
	const RCConfig cfg = RCGetConfig();
	int level;
	ivec2 probe;
	RCDecodeAtlas(texel, cfg, level, probe);
	if (level < 0)
		return;

	const vec4 pos = texelFetch(u_RCProbePos, texel, 0);
	if (pos.w < 0.5)
	{
		imageStore(o_RCProbeLinks, texel, vec4(0.0));
		return;
	}
	if (uint(level) + 1u >= cfg.Levels)
	{
		imageStore(o_RCProbeLinks, texel, vec4(1.0));
		return;
	}

	const vec3 normal = texelFetch(u_RCProbeNormal, texel, 0).xyz;
	const uint parentLevel = uint(level) + 1u;
	const ivec2 parentGrid = ivec2(RCProbeGrid(parentLevel, cfg.Spacing));
	const ivec2 atlasOrigin = RCAtlasOrigin(parentLevel, cfg.Spacing);
	const ivec2 base = ivec2(floor((vec2(probe) + 0.5) * 0.5 - 0.5));
	vec4 links = vec4(0.0);
	for (int i = 0; i < 4; i++)
	{
		const ivec2 parent = clamp(base + ivec2(i & 1, i >> 1), ivec2(0), parentGrid - 1);
		const vec4 parentPos = texelFetch(u_RCProbePos, atlasOrigin + parent, 0);
		if (parentPos.w < 0.5)
			continue;
		const vec3 parentNormal = texelFetch(u_RCProbeNormal, atlasOrigin + parent, 0).xyz;
		links[i] = RCSegmentVisible(pos.xyz, normal, parentPos.xyz, parentNormal) ? 1.0 : 0.0;
	}
	imageStore(o_RCProbeLinks, texel, links);
}

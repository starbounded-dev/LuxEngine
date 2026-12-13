// -----------------------------------------------------------
// -- Lux radiance cascades: probe placement (primary rays) --
// -----------------------------------------------------------
//
// One invocation per texel of the probe atlas. A primary ray through the probe's pixel finds the visible surface; its position
// (a = 1 when a surface was hit) and normal (a = world size of one pixel there) are what the cascade trace and the resolve use as
// the probe. Probes sit on a fixed pixel grid, so they do not shimmer with the per-frame ray jitter.
//
#version 460 core
#pragma stage : comp
#extension GL_EXT_ray_query : require
#extension GL_EXT_nonuniform_qualifier : require

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#include <PathTraceCommon.glslh>
#include <PathTraceCamera.glslh>
#include <RadianceCascadeCommon.glslh>

layout(rgba32f, set = 1, binding = 202) uniform writeonly image2D o_RCProbePos;
layout(rgba16f, set = 1, binding = 203) uniform writeonly image2D o_RCProbeNormal;

void main()
{
	const ivec2 texel = ivec2(gl_GlobalInvocationID.xy);
	const RCConfig cfg = RCGetConfig();
	int level;
	ivec2 probe;
	RCDecodeAtlas(texel, cfg, level, probe);
	if (level < 0)
		return;

	const ivec2 size = ivec2(u_Push.SizeFrameBounces.xy);
	const ivec2 pixel = min(ivec2((vec2(probe) + 0.5) * float(cfg.Spacing << uint(level))), size - 1);
	const vec2 uv = (vec2(pixel) + 0.5) / vec2(size);
	vec3 origin, dir;
	GeneratePathTraceCameraRay(uv, u_Push.SizeFrameBounces.y, origin, dir, g_InitialConeWidth, g_InitialConeAngle);
	g_ConeWidth = g_InitialConeWidth;
	g_ConeAngle = g_InitialConeAngle;
	Surface s;
	const bool hit = TraceClosest(origin, dir, s);
	const float viewDistance = hit ? length(s.P - origin) : 0.0;
	if (!hit || (u_Camera.IsOrthographic != 0 && viewDistance >= PathTraceOrthographicFarDistance()))
	{
		imageStore(o_RCProbePos, texel, vec4(0.0));
		imageStore(o_RCProbeNormal, texel, vec4(0.0, 1.0, 0.0, 0.0));
		return;
	}
	imageStore(o_RCProbePos, texel, vec4(s.P, 1.0));
	imageStore(o_RCProbeNormal, texel, vec4(s.N, g_InitialConeWidth + g_InitialConeAngle * viewDistance));
}

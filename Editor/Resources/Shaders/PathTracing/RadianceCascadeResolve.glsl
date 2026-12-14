// ------------------------------------------------------------
// -- Lux radiance cascades: resolve level 0 to the RTGI image --
// ------------------------------------------------------------
//
// One invocation per RTGI pixel. A primary ray finds the visible surface (as RTGITrace.glsl does), then the merged level 0 radiance
// of the four nearest probes, weighted by depth and normal, is cosine-integrated about the surface normal. The result is the mean
// incident radiance (irradiance / pi) in the same image, with the same history blend, as RTGITrace.glsl writes, so the RTGI
// filters, the temporal denoiser and the composite run unchanged. See docs/RADIANCE_CASCADES.md.
//
#version 460 core
#pragma stage : comp
#extension GL_EXT_ray_query : require
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_samplerless_texture_functions : require

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#include <PathTraceCommon.glslh>
#include <PathTraceCamera.glslh>
#include <RadianceCascadeCommon.glslh>

layout(set = 1, binding = 200) uniform texture2D u_RCProbePos;
layout(set = 1, binding = 201) uniform texture2D u_RCProbeNormal;
layout(set = 1, binding = 206) uniform texture2D u_RCFinal;                        // merged level 0 radiance
layout(rgba16f, set = 1, binding = 90) uniform image2D o_RTGIAccum;                // rgb mean incident radiance, a = 1 where a surface was hit
layout(rgba16f, set = 1, binding = 91) uniform writeonly image2D o_RTGIAlbedo;     // rgb albedo * (1 - metalness), a = hit distance
layout(rgba16f, set = 1, binding = 92) uniform writeonly image2D o_RTGINormal;     // xyz world normal

void main()
{
	const uvec2 pixel = gl_GlobalInvocationID.xy;
	if (pixel.x >= u_Push.SizeFrameBounces.x || pixel.y >= u_Push.SizeFrameBounces.y)
		return;

	const uint frame = u_Push.SizeFrameBounces.z;
	const vec2 uv = (vec2(pixel) + vec2(0.5)) / vec2(u_Push.SizeFrameBounces.xy);
	vec3 origin, dir;
	GeneratePathTraceCameraRay(uv, u_Push.SizeFrameBounces.y, origin, dir, g_InitialConeWidth, g_InitialConeAngle);
	g_ConeWidth = g_InitialConeWidth;
	g_ConeAngle = g_InitialConeAngle;
	Surface s;
	const bool hit = TraceClosest(origin, dir, s);
	const float viewDistance = hit ? length(s.P - origin) : 0.0;
	if (!hit || (u_Camera.IsOrthographic != 0 && viewDistance >= PathTraceOrthographicFarDistance()))
	{
		imageStore(o_RTGIAccum, ivec2(pixel), vec4(0.0));
		imageStore(o_RTGIAlbedo, ivec2(pixel), vec4(0.0));
		imageStore(o_RTGINormal, ivec2(pixel), vec4(0.0));
		return;
	}

	const RCConfig cfg = RCGetConfig();
	const ivec2 grid = ivec2(RCProbeGrid(0u, cfg.Spacing));
	const int tile = int(1u << cfg.Log2Tile);
	const float footprint = g_InitialConeWidth + g_InitialConeAngle * viewDistance;
	const float tolerance = footprint * float(cfg.Spacing) * 0.5;
	const vec2 q = (vec2(pixel) + 0.5) / float(cfg.Spacing) - 0.5;
	const ivec2 base = ivec2(floor(q));
	const vec2 f = q - vec2(base);

	vec3 incident = vec3(0.0);
	float weightSum = 0.0;
	vec3 nearest = vec3(0.0);
	float nearestBilinear = -1.0;
	for (int i = 0; i < 4; i++)
	{
		const ivec2 o = ivec2(i & 1, i >> 1);
		const ivec2 probe = clamp(base + o, ivec2(0), grid - 1);
		const vec4 probePos = texelFetch(u_RCProbePos, probe, 0);
		if (probePos.w < 0.5)
			continue;
		const vec4 probeNormal = texelFetch(u_RCProbeNormal, probe, 0);

		// Cosine-weighted mean of the probe's directions, about this pixel's normal. A uniform field integrates to itself.
		vec3 lit = vec3(0.0);
		float cosSum = 0.0;
		for (int cy = 0; cy < tile; cy++)
		{
			for (int cx = 0; cx < tile; cx++)
			{
				const vec3 d = RCOctDecode((vec2(cx, cy) + 0.5) / float(tile));
				const float c = max(dot(d, s.N), 0.0);
				lit += c * texelFetch(u_RCFinal, probe * tile + ivec2(cx, cy), 0).rgb;
				cosSum += c;
			}
		}
		const vec3 probeIncident = lit / max(cosSum, 1e-4);

		const float bilinear = (o.x == 0 ? 1.0 - f.x : f.x) * (o.y == 0 ? 1.0 - f.y : f.y);
		float weight = bilinear * RCProbeWeight(s.P, s.N, tolerance, probePos.xyz, probeNormal.xyz);
		// A probe the pixel cannot see (across a thin wall) must not light it.
		if (weight > 1e-4 && !RCSegmentVisible(s.P, s.N, probePos.xyz, probeNormal.xyz))
			weight = 0.0;
		incident += probeIncident * weight;
		weightSum += weight;
		if (bilinear > nearestBilinear)
		{
			nearestBilinear = bilinear;
			nearest = probeIncident;
		}
	}
	if (weightSum > 1e-5)
		incident /= weightSum;
	else
		incident = nearestBilinear >= 0.0 ? nearest : vec3(0.0);
	incident = FinishPathTraceSample(incident, 16.0);

	// The same running mean (restarting at frame 0) as RTGITrace.glsl.
	const float alpha = frame == 0u ? 1.0 : max(1.0 / float(frame + 1u), 1.0 / float(max(u_Push.Counts.w, 1u)));
	const vec3 history = alpha < 1.0 ? mix(imageLoad(o_RTGIAccum, ivec2(pixel)).rgb, incident, alpha) : incident;
	imageStore(o_RTGIAccum, ivec2(pixel), vec4(history, 1.0));
	imageStore(o_RTGIAlbedo, ivec2(pixel), vec4(s.Albedo * (1.0 - s.Metal), viewDistance));
	imageStore(o_RTGINormal, ivec2(pixel), vec4(s.N, 0.0));
}

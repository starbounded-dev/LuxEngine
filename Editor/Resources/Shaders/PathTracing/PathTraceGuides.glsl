// ------------------------------------------------------------------
// -- Lux fast path tracer: what the filter reads, packed once       --
// ------------------------------------------------------------------
//
// Divides the accumulated radiance by the surface's reflectance and packs normal and depth, so each tap of the filter
// (PathTraceResolve.glsl) costs two fetches instead of five. The next frame's reprojection reads the same guides.
//
#version 460 core
#pragma stage : comp
#extension GL_EXT_samplerless_texture_functions : require

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#include <PathTraceFast.glslh>

layout(set = 1, binding = 222) uniform texture2D u_PTFAccumulated;                    // rgb mean radiance, a = samples
layout(rgba16f, set = 1, binding = 223) uniform writeonly image2D o_PTFLight;       // radiance / reflectance, a = samples
layout(rgba16f, set = 1, binding = 224) uniform writeonly image2D o_PTFGuide;       // xyz world normal, w = view depth (0 = sky)
layout(rgba16f, set = 1, binding = 225) uniform writeonly image2D o_PTFReflectance;

void main()
{
	const ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	const ivec2 size = imageSize(o_PTFLight);
	if (any(greaterThanEqual(pixel, size)))
		return;
	const float deviceDepth = texelFetch(u_PTFDepth, pixel, 0).r;
	const bool sky = deviceDepth <= 1e-6;
	const vec3 reflectance = sky ? vec3(1.0) : PTFReflectance(texelFetch(u_PTFBaseColor, pixel, 0).rgb, texelFetch(u_PTFMetalRough, pixel, 0).x);
	const vec4 accumulated = texelFetch(u_PTFAccumulated, pixel, 0);
	imageStore(o_PTFLight, pixel, min(vec4(accumulated.rgb / reflectance, accumulated.a), vec4(65504.0)));
	imageStore(o_PTFGuide, pixel, sky ? vec4(0.0)
		: vec4(normalize(mat3(u_Camera.InverseViewMatrix) * texelFetch(u_PTFNormal, pixel, 0).xyz), LinearizeDeviceDepth(deviceDepth)));
	imageStore(o_PTFReflectance, pixel, vec4(reflectance, 0.0));
}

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
#extension GL_EXT_ray_query : require

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#define LUX_PTF_SURFACE
#include <PathTraceFast.glslh>

layout(set = 1, binding = 222) uniform texture2D u_PTFAccumulated;                    // rgb mean radiance, a = samples
layout(rgba16f, set = 1, binding = 223) uniform writeonly image2D o_PTFLight;       // radiance / reflectance, a = samples
layout(rgba16f, set = 1, binding = 224) uniform writeonly image2D o_PTFGuide;       // xyz world normal, w = view depth (0 = sky)
layout(rgba16f, set = 1, binding = 225) uniform writeonly image2D o_PTFReflectance;

layout(push_constant) uniform PathTraceGuidesPush
{
	uvec4 Glass; // x: 1 = the scene has refractive glass
} u_Push;

void main()
{
	const ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	const ivec2 size = imageSize(o_PTFLight);
	if (any(greaterThanEqual(pixel, size)))
		return;
	const PTFSurface s = PTFReadSurface(pixel, size, u_Push.Glass.x != 0u);
	const vec4 accumulated = texelFetch(u_PTFAccumulated, pixel, 0);
	imageStore(o_PTFLight, pixel, min(vec4(accumulated.rgb / s.Reflectance, accumulated.a), vec4(65504.0)));
	imageStore(o_PTFGuide, pixel, vec4(s.Normal, s.Depth));
	imageStore(o_PTFReflectance, pixel, vec4(s.Reflectance, 0.0));
}

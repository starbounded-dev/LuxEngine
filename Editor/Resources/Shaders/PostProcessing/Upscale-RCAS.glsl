// Sharpening after the upscale: AMD FidelityFX FSR 1 RCAS, ported from ffx_fsr1.h (MIT).
#version 450 core
#pragma stage : comp

#include <Samplers.glslh>

layout(set = 1, binding = 0, rgba8) restrict writeonly uniform image2D o_Output;
layout(set = 1, binding = 1) uniform texture2D u_InputTex;

layout(push_constant) uniform PushConstants
{
	float Sharpness; // 0 leaves the image unchanged, 1 is the strongest
	float _pad0;
	float _pad1;
	float _pad2;
} u_Uniforms;

layout(local_size_x = 8, local_size_y = 8) in;

void main()
{
	const ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	const ivec2 size = imageSize(o_Output);
	if (any(greaterThanEqual(pixel, size)))
		return;

	const vec2 texel = 1.0 / vec2(size);
	const vec2 uv = (vec2(pixel) + 0.5) * texel;
	//    b
	//  d e f
	//    h
	const vec3 b = textureLod(sampler2D(u_InputTex, r_PointSampler), uv + texel * vec2(0, -1), 0.0).rgb;
	const vec3 d = textureLod(sampler2D(u_InputTex, r_PointSampler), uv + texel * vec2(-1, 0), 0.0).rgb;
	const vec3 e = textureLod(sampler2D(u_InputTex, r_PointSampler), uv, 0.0).rgb;
	const vec3 f = textureLod(sampler2D(u_InputTex, r_PointSampler), uv + texel * vec2(1, 0), 0.0).rgb;
	const vec3 h = textureLod(sampler2D(u_InputTex, r_PointSampler), uv + texel * vec2(0, 1), 0.0).rgb;

	const vec3 lo = min(min(b, d), min(f, h));
	const vec3 hi = max(max(b, d), max(f, h));
	// The most negative lobe that keeps the result inside 0..1.
	const vec3 hitMin = min(lo, e) / max(4.0 * hi, vec3(1.0e-5));
	const vec3 hitMax = (1.0 - max(hi, e)) / min(4.0 * lo - 4.0, vec3(-1.0e-5));
	const vec3 lobes = max(-hitMin, hitMax);
	const float lobe = max(-0.1875, min(max(lobes.r, max(lobes.g, lobes.b)), 0.0)) * u_Uniforms.Sharpness;

	imageStore(o_Output, pixel, vec4(clamp((lobe * (b + d + f + h) + e) / (4.0 * lobe + 1.0), 0.0, 1.0), 1.0));
}

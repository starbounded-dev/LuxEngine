#version 460 core
#pragma stage : comp
#extension GL_EXT_samplerless_texture_functions : require

// Spatial-only smoothing of the quarter-resolution march (its start offsets are dithered): a Gaussian that does
// not cross scene depth edges, narrow for near clouds and wide for far ones, where the march's long strides and
// cloud detail smaller than a pixel would otherwise show as grain and clumps. No history.

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#include <Buffers.glslh>

layout(set = 1, binding = 245) uniform texture2D u_CloudSceneDepth;
layout(set = 1, binding = 248) uniform texture2D u_CloudColor;
layout(set = 1, binding = 263) uniform texture2D u_CloudDistance; // mean cloud distance per march pixel
layout(rgba16f, set = 1, binding = 255) uniform writeonly image2D o_CloudDenoised;

layout(push_constant) uniform CloudDenoiseSettings
{
	vec4 Settings; // x: strength 0..1, y: depth downscale
} u_Denoise;

float ViewDepth(ivec2 lowPixel)
{
	const int downscale = int(u_Denoise.Settings.y);
	const ivec2 pixel = min(lowPixel * downscale + downscale / 2, textureSize(u_CloudSceneDepth, 0) - 1);
	const float deviceDepth = texelFetch(u_CloudSceneDepth, pixel, 0).r;
	if (deviceDepth <= 0.0) // reverse Z: the sky is 0
		return 1.0e9;
	const vec4 p = u_Camera.InverseProjectionMatrix * vec4(0.0, 0.0, deviceDepth, 1.0);
	return -p.z / p.w;
}

void main()
{
	const ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	const ivec2 size = imageSize(o_CloudDenoised);
	if (any(greaterThanEqual(pixel, size)))
		return;

	const vec4 centre = texelFetch(u_CloudColor, pixel, 0);
	const float depth = ViewDepth(pixel);
	// The nearest cloud around this pixel, so the sky beside a near cloud does not smear its outline.
	float nearest = 1.0e9;
	for (int y = -1; y <= 1; y++)
		for (int x = -1; x <= 1; x++)
			nearest = min(nearest, texelFetch(u_CloudDistance, clamp(pixel + ivec2(x, y), ivec2(0), size - 1), 0).r);
	// Falloff per squared texel: 1.6 keeps near clouds sharp, 0.35 is a wide 5x5.
	const float falloff = mix(1.6, 0.35, smoothstep(3000.0, 10000.0, nearest));
	vec4 sum = vec4(0.0);
	float total = 0.0;
	for (int y = -2; y <= 2; y++)
		for (int x = -2; x <= 2; x++)
		{
			const ivec2 texel = clamp(pixel + ivec2(x, y), ivec2(0), size - 1);
			const float relative = abs(ViewDepth(texel) - depth) / max(depth, 0.001);
			const float weight = exp(-falloff * float(x * x + y * y) - relative * 20.0);
			sum += texelFetch(u_CloudColor, texel, 0) * weight;
			total += weight;
		}
	imageStore(o_CloudDenoised, pixel, mix(centre, sum / total, clamp(u_Denoise.Settings.x, 0.0, 1.0)));
}

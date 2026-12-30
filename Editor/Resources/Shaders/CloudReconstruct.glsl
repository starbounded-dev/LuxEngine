#version 460 core
#pragma stage : comp
#extension GL_EXT_samplerless_texture_functions : require

// "Rebuild over 4 Frames" (off by default, after Red Dead Redemption 2): the march casts one ray per 2x2 tile of a
// half-resolution image, a different corner each frame. The other three pixels come from the last frame's image,
// found again by the cloud's distance and held inside the range of this frame's rays around them. Against trails:
// that clamp, rays that stop at another scene depth are left out of it, and no history off screen or after a cut.

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#include <Buffers.glslh>
#include <Samplers.glslh>

layout(set = 1, binding = 245) uniform texture2D u_CloudSceneDepth;
layout(set = 1, binding = 266) uniform texture2D u_CloudFresh;          // this frame's rays, one per tile
layout(set = 1, binding = 267) uniform texture2D u_CloudFreshDistance;
layout(set = 1, binding = 268) uniform texture2D u_CloudHistory;        // last frame's half-resolution image
layout(rgba16f, set = 1, binding = 269) uniform writeonly image2D o_CloudColor;
layout(r32f, set = 1, binding = 270) uniform writeonly image2D o_CloudDistance;

layout(push_constant) uniform CloudReconstructSettings
{
	uvec4 Phase; // xy: the tile corner traced this frame, z: the history can be used
} u_Reconstruct;

float ViewDepth(ivec2 halfPixel)
{
	const ivec2 pixel = min(halfPixel * 2 + 1, textureSize(u_CloudSceneDepth, 0) - 1);
	const float deviceDepth = texelFetch(u_CloudSceneDepth, pixel, 0).r;
	if (deviceDepth <= 0.0) // reverse Z: the sky is 0
		return 1.0e9;
	const vec4 p = u_Camera.InverseProjectionMatrix * vec4(0.0, 0.0, deviceDepth, 1.0);
	return -p.z / p.w;
}

void main()
{
	const ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	const ivec2 size = imageSize(o_CloudColor);
	if (any(greaterThanEqual(pixel, size)))
		return;

	const ivec2 freshSize = textureSize(u_CloudFresh, 0);
	const ivec2 corner = ivec2(u_Reconstruct.Phase.xy);
	const ivec2 tile = pixel / 2;
	const float distance = texelFetch(u_CloudFreshDistance, tile, 0).r;
	if (all(equal(pixel - tile * 2, corner)))
	{
		imageStore(o_CloudColor, pixel, texelFetch(u_CloudFresh, tile, 0));
		imageStore(o_CloudDistance, pixel, vec4(distance));
		return;
	}

	// The fresh rays around this pixel that stop at about its scene depth.
	const float depth = ViewDepth(pixel);
	vec4 low = vec4(1.0e9);
	vec4 high = vec4(-1.0e9);
	vec4 near = vec4(0.0);
	float nearWeight = 0.0;
	float bestDifference = 1.0e9;
	ivec2 best = tile;
	for (int y = -1; y <= 1; y++)
		for (int x = -1; x <= 1; x++)
		{
			const ivec2 other = clamp(tile + ivec2(x, y), ivec2(0), freshSize - 1);
			const ivec2 at = min(other * 2 + corner, size - 1);
			const float difference = abs(ViewDepth(at) - depth) / max(depth, 0.001);
			if (difference < bestDifference)
			{
				bestDifference = difference;
				best = other;
			}
			if (difference > 0.1)
				continue;
			const vec4 value = texelFetch(u_CloudFresh, other, 0);
			low = min(low, value);
			high = max(high, value);
			const vec2 away = vec2(at - pixel);
			const float weight = exp(-0.5 * dot(away, away));
			near += value * weight;
			nearWeight += weight;
		}
	// With no history: this frame's rays blended, or the one closest in depth.
	vec4 result = nearWeight > 0.0 ? near / nearWeight : texelFetch(u_CloudFresh, best, 0);

	if (u_Reconstruct.Phase.z != 0u && nearWeight > 0.0)
	{
		const vec2 uv = (vec2(pixel) + 0.5) / vec2(size);
		const vec4 nearPoint = u_Camera.InverseProjectionMatrix * vec4(2.0 * uv.x - 1.0, 1.0 - 2.0 * uv.y, 1.0, 1.0);
		const vec3 direction = normalize(mat3(u_Camera.InverseViewMatrix) * (nearPoint.xyz / nearPoint.w));
		// Where this part of the cloud was on screen; clear sky counts as very far.
		const vec3 position = u_Camera.InverseViewMatrix[3].xyz + direction * min(distance, 1.0e5);
		const vec4 clip = u_Camera.PreviousViewProjectionMatrix * vec4(position, 1.0);
		if (clip.w > 0.0)
		{
			const vec2 previous = vec2(0.5, -0.5) * clip.xy / clip.w + 0.5;
			if (all(greaterThanEqual(previous, vec2(0.0))) && all(lessThanEqual(previous, vec2(1.0))))
				result = clamp(textureLod(sampler2D(u_CloudHistory, r_LinearSampler), previous, 0.0), low, high);
		}
	}
	imageStore(o_CloudColor, pixel, result);
	imageStore(o_CloudDistance, pixel, vec4(distance));
}

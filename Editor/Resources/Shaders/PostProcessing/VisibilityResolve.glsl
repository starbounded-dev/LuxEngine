// Depth-only hardware multisampling with spatial colour reconstruction. The
// centre shading sample remains the source of truth on a continuous surface.
#version 450 core
#extension GL_EXT_samplerless_texture_functions : require
#pragma stage : comp

layout(set = 1, binding = 0, rgba8) restrict writeonly uniform image2D o_Output;
layout(set = 1, binding = 1) uniform texture2D u_InputTex;
layout(set = 1, binding = 17) uniform texture2D u_DepthTexture;
layout(set = 1, binding = 337) uniform texture2DMS u_VisibilityDepth;

layout(push_constant) uniform PushConstants
{
	float Gamma;
} u_Uniforms;

layout(local_size_x = 8, local_size_y = 8) in;

// Projected depth is affine over one triangle. A centred sample pattern has
// the same mean as a centre sample, including on sloped surfaces. A different
// sample pattern simply takes the more conservative neighbourhood path.
bool LuxVisibilityInterior(float centre, float sampleMean)
{
	return abs(sampleMean - centre) <= max(centre * 1e-5, 1e-8);
}

// Use the shallower one-sided derivative on each axis. A silhouette must not
// inflate the admissible depth range all the way to the next object.
float LuxVisibilityTolerance(float centre, vec4 neighbours)
{
	vec4 delta = abs(neighbours - centre);
	float slope = min(delta.x, delta.y) + min(delta.z, delta.w);
	return max(1e-8, centre * 1e-5) + min(0.5 * slope, centre * 0.005);
}

// Only a shaded pixel on the other surface may replace a centre sample.
// Limit extrapolation on thin geometry with no nearby representative.
float LuxVisibilityWeight(float centre, float depth, float neighbour, float tolerance)
{
	float separation = abs(depth - centre);
	if (separation <= tolerance)
		return 0.0;
	float radius = max(min(0.5 * separation, 0.02 * depth), 1e-8);
	float match = max(1.0 - abs(depth - neighbour) / radius, 0.0);
	return match * match;
}

float FetchDepth(ivec2 pixel, ivec2 limit)
{
	return texelFetch(u_DepthTexture, clamp(pixel, ivec2(0), limit), 0).r;
}

#define MAX_SAMPLES 8

void main()
{
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	ivec2 size = imageSize(o_Output);
	if (any(greaterThanEqual(pixel, size)))
		return;

	vec4 colour = texelFetch(u_InputTex, pixel, 0);
	float centre = texelFetch(u_DepthTexture, pixel, 0).r;
	int count = min(textureSamples(u_VisibilityDepth), MAX_SAMPLES);
	float depths[MAX_SAMPLES];
	float mean = 0.0;
	for (int s = 0; s < count; ++s)
	{
		depths[s] = texelFetch(u_VisibilityDepth, pixel, s).r;
		mean += depths[s];
	}

	if (LuxVisibilityInterior(centre, mean / float(count)))
	{
		imageStore(o_Output, pixel, colour);
		return;
	}

	ivec2 limit = size - 1;
	vec4 adjacent = vec4(FetchDepth(pixel + ivec2(-1, 0), limit), FetchDepth(pixel + ivec2(1, 0), limit),
		FetchDepth(pixel + ivec2(0, -1), limit), FetchDepth(pixel + ivec2(0, 1), limit));
	float tolerance = LuxVisibilityTolerance(centre, adjacent);
	float weights[MAX_SAMPLES];
	vec3 sums[MAX_SAMPLES];
	for (int s = 0; s < count; ++s)
	{
		weights[s] = 0.0;
		sums[s] = vec3(0.0);
	}
	vec3 gamma = vec3(u_Uniforms.Gamma);
	const ivec2 offsets[8] = ivec2[](ivec2(-1,0), ivec2(1,0), ivec2(0,-1), ivec2(0,1),
		ivec2(-1,-1), ivec2(1,-1), ivec2(-1,1), ivec2(1,1));
	for (int i = 0; i < 8; ++i)
	{
		ivec2 q = pixel + offsets[i];
		if (any(lessThan(q, ivec2(0))) || any(greaterThanEqual(q, size)))
			continue;
		float neighbour = i < 4 ? adjacent[i] : texelFetch(u_DepthTexture, q, 0).r;
		vec3 linear = vec3(0.0);
		bool decoded = false;
		for (int s = 0; s < count; ++s)
		{
			float weight = LuxVisibilityWeight(centre, depths[s], neighbour, tolerance) * (i < 4 ? 1.0 : 0.5);
			if (weight <= 0.0)
				continue;
			// Composite has already encoded display gamma. Average in linear light.
			if (!decoded)
			{
				linear = pow(texelFetch(u_InputTex, q, 0).rgb, gamma);
				decoded = true;
			}
			sums[s] += linear * weight;
			weights[s] += weight;
		}
	}

	vec3 base = pow(colour.rgb, gamma);
	vec3 resolved = vec3(0.0);
	for (int s = 0; s < count; ++s)
		resolved += weights[s] > 1e-5 ? sums[s] / weights[s] : base;
	imageStore(o_Output, pixel, vec4(pow(resolved / float(count), 1.0 / gamma), colour.a));
}

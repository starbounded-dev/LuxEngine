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
bool LuxVisibilityInterior(float centre, vec4 depths)
{
	float epsilon = max(centre * 1e-5, 1e-8);
	return abs(dot(depths, vec4(0.25)) - centre) <= epsilon;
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
vec4 LuxVisibilityWeight(float centre, vec4 depths, float neighbour, float tolerance)
{
	vec4 separation = abs(depths - centre);
	vec4 radius = max(min(0.5 * separation, 0.02 * depths), vec4(1e-8));
	vec4 match = max(vec4(1.0) - abs(depths - neighbour) / radius, vec4(0.0));
	return mix(vec4(0.0), match * match, greaterThan(separation, vec4(tolerance)));
}

float FetchDepth(ivec2 pixel, ivec2 limit)
{
	return texelFetch(u_DepthTexture, clamp(pixel, ivec2(0), limit), 0).r;
}

void main()
{
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	ivec2 size = imageSize(o_Output);
	if (any(greaterThanEqual(pixel, size)))
		return;

	vec4 colour = texelFetch(u_InputTex, pixel, 0);
	float centre = texelFetch(u_DepthTexture, pixel, 0).r;
	vec4 depths;
	depths.x = texelFetch(u_VisibilityDepth, pixel, 0).r;
	depths.y = texelFetch(u_VisibilityDepth, pixel, 1).r;
	// Duplicate each observation for 2x so both paths use the same weights.
	if (textureSamples(u_VisibilityDepth) == 4)
	{
		depths.z = texelFetch(u_VisibilityDepth, pixel, 2).r;
		depths.w = texelFetch(u_VisibilityDepth, pixel, 3).r;
	}
	else
		depths.zw = depths.xy;

	if (LuxVisibilityInterior(centre, depths))
	{
		imageStore(o_Output, pixel, colour);
		return;
	}

	ivec2 limit = size - 1;
	vec4 adjacent = vec4(FetchDepth(pixel + ivec2(-1, 0), limit), FetchDepth(pixel + ivec2(1, 0), limit),
		FetchDepth(pixel + ivec2(0, -1), limit), FetchDepth(pixel + ivec2(0, 1), limit));
	float tolerance = LuxVisibilityTolerance(centre, adjacent);
	vec4 weights = vec4(0.0);
	mat4x3 samples = mat4x3(0.0);
	vec3 gamma = vec3(u_Uniforms.Gamma);
	const ivec2 offsets[8] = ivec2[](ivec2(-1,0), ivec2(1,0), ivec2(0,-1), ivec2(0,1),
		ivec2(-1,-1), ivec2(1,-1), ivec2(-1,1), ivec2(1,1));
	for (int i = 0; i < 8; ++i)
	{
		ivec2 q = pixel + offsets[i];
		if (any(lessThan(q, ivec2(0))) || any(greaterThanEqual(q, size)))
			continue;
		float neighbour = i < 4 ? adjacent[i] : texelFetch(u_DepthTexture, q, 0).r;
		vec4 weight = LuxVisibilityWeight(centre, depths, neighbour, tolerance) * (i < 4 ? 1.0 : 0.5);
		if (any(greaterThan(weight, vec4(0.0))))
		{
			// Composite has already encoded display gamma. Average in linear light.
			vec3 linear = pow(texelFetch(u_InputTex, q, 0).rgb, gamma);
			samples += outerProduct(linear, weight);
			weights += weight;
		}
	}

	vec3 base = pow(colour.rgb, gamma);
	vec3 resolved = vec3(0.0);
	for (int i = 0; i < 4; ++i)
		resolved += weights[i] > 1e-5 ? samples[i] / weights[i] : base;
	imageStore(o_Output, pixel, vec4(pow(0.25 * resolved, 1.0 / gamma), colour.a));
}

// ------------------------------------------------------------------
// -- Lux fast path tracer: a clean picture from a few samples      --
// ------------------------------------------------------------------
//
// The fast path tracer traces one pixel of each 4x4 block per frame. This edge-aware a-trous filter fills the pixels that have no
// sample yet and removes the noise of those with few, on radiance divided by the surface's reflectance so textures stay sharp.
// Each tap counts by its number of samples. A pixel with enough samples of its own is passed through untouched, so the picture
// converges to exactly the accumulated path-traced image. The last iteration also keeps this frame's guides for the
// reprojection (PathTraceReproject.glsl). See docs/GI_PLAN.md.
//
#version 460 core
#pragma stage : comp
#extension GL_EXT_samplerless_texture_functions : require

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#include <PathTraceFast.glslh>

layout(set = 1, binding = 217) uniform texture2D u_PTFInput; // first iteration: accumulated radiance; then demodulated. a = samples
layout(rgba16f, set = 1, binding = 218) uniform writeonly image2D o_PTFOutput;
layout(rgba16f, set = 1, binding = 219) uniform writeonly image2D o_PTFGuide;
layout(rgba16f, set = 1, binding = 220) uniform writeonly image2D o_PTFReflectance;

layout(push_constant) uniform PathTraceResolvePush
{
	uvec4 StepFirstLast; // x: distance between taps, y: first iteration, z: last iteration
} u_Push;

// From here on the filter fades out; at the second count a pixel shows only its own samples.
// Below this many samples a pixel's brightness says little, so the first iteration does not compare it.
const float PTF_KEEP_EDGES = 64.0;
const float PTF_FADE_START = 64.0;
const float PTF_FADE_END = 1024.0;

float Lum(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }

void main()
{
	const ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	const ivec2 size = imageSize(o_PTFOutput);
	if (any(greaterThanEqual(pixel, size)))
		return;
	const bool first = u_Push.StepFirstLast.y != 0u, last = u_Push.StepFirstLast.z != 0u;

	const float deviceDepth = texelFetch(u_PTFDepth, pixel, 0).r;
	const bool sky = deviceDepth <= 1e-6;
	const vec3 P = PTFViewPosition(pixel, size, sky ? 1.0 : deviceDepth);
	const vec3 N = texelFetch(u_PTFNormal, pixel, 0).xyz;
	const vec2 metalRough = texelFetch(u_PTFMetalRough, pixel, 0).xy;
	const vec3 reflectance = sky ? vec3(1.0) : PTFReflectance(texelFetch(u_PTFBaseColor, pixel, 0).rgb, metalRough.x);

	const vec4 centre = texelFetch(u_PTFInput, pixel, 0);
	const vec3 own = first ? centre.rgb / reflectance : centre.rgb;
	vec3 result = own;
	float samples = centre.a;
	if (centre.a < PTF_FADE_END)
	{
		const float planeTolerance = 0.01 + 0.01 * abs(P.z);
		float ownLum = Lum(own);
		if (first && centre.a >= PTF_KEEP_EDGES)
		{
			// One pixel's mean is still noisy: a dark one among lit neighbours would reject them all and stay dark.
			vec2 local = vec2(ownLum, 1.0) * centre.a;
			for (int i = 0; i < 4; i++)
			{
				const ivec2 q = clamp(pixel + ivec2((i & 1) * 2 - 1, (i & 2) - 1), ivec2(0), size - 1);
				if (sky != (texelFetch(u_PTFDepth, q, 0).r <= 1e-6) || dot(N, texelFetch(u_PTFNormal, q, 0).xyz) < 0.7)
					continue;
				const vec4 tap = texelFetch(u_PTFInput, q, 0);
				const vec3 tapReflectance = sky ? vec3(1.0) : PTFReflectance(texelFetch(u_PTFBaseColor, q, 0).rgb, texelFetch(u_PTFMetalRough, q, 0).x);
				local += vec2(Lum(tap.rgb / tapReflectance), 1.0) * tap.a;
			}
			ownLum = local.x / local.y;
		}
		// The noise left in a mean falls with the square root of its sample count.
		const float sigma = 6.0 * (ownLum + 0.02) / sqrt(max(centre.a, 1.0));
		const int radius = first && centre.a < 4.0 ? 3 : (centre.a < PTF_FADE_START ? 2 : 1);
		vec3 sum = vec3(0.0);
		float weightSum = 0.0, sampleSum = 0.0;
		for (int y = -radius; y <= radius; y++)
		{
			for (int x = -radius; x <= radius; x++)
			{
				if (x == 0 && y == 0)
					continue;
				const ivec2 q = pixel + ivec2(x, y) * int(u_Push.StepFirstLast.x);
				if (any(lessThan(q, ivec2(0))) || any(greaterThanEqual(q, size)))
					continue;
				const vec4 tap = texelFetch(u_PTFInput, q, 0);
				if (tap.a <= 0.0)
					continue;
				const float z = texelFetch(u_PTFDepth, q, 0).r;
				if (sky != (z <= 1e-6))
					continue;
				float weight = exp(-float(x * x + y * y) / (0.5 * float(radius * radius)));
				vec3 value = tap.rgb;
				if (!sky)
				{
					weight *= pow(max(dot(N, texelFetch(u_PTFNormal, q, 0).xyz), 0.0), 16.0);
					weight *= exp(-abs(dot(PTFViewPosition(q, size, z) - P, N)) / planeTolerance);
					if (first)
						value /= PTFReflectance(texelFetch(u_PTFBaseColor, q, 0).rgb, texelFetch(u_PTFMetalRough, q, 0).x);
				}
				if (centre.a >= PTF_KEEP_EDGES || !first)
					weight *= exp(-abs(Lum(value) - ownLum) / sigma);
				sum += value * (weight * tap.a);
				weightSum += weight * tap.a;
				sampleSum += weight * tap.a;
			}
		}
		if (centre.a > 0.0)
		{
			vec3 kept = own;
			// A lone bright sample among darker neighbours waits for more samples before it shows.
			if (first && centre.a < 16.0 && weightSum > 1e-4)
				kept *= min(1.0, 4.0 * (Lum(sum / weightSum) + 0.01) / max(Lum(own), 1e-6));
			sum += kept * centre.a;
			weightSum += centre.a;
			sampleSum += centre.a;
		}
		if (weightSum > 1e-6)
		{
			result = mix(sum / weightSum, own, smoothstep(PTF_FADE_START, PTF_FADE_END, centre.a));
			// Never let the filter's reach look like convergence: only a pixel's own samples reach the pass-through count.
			samples = max(centre.a, min(sampleSum, PTF_FADE_START));
		}
	}

	if (!last)
	{
		imageStore(o_PTFOutput, pixel, vec4(min(result, vec3(65504.0)), min(samples, 65504.0)));
		return;
	}
	imageStore(o_PTFOutput, pixel, vec4(min(result * reflectance, vec3(65504.0)), 1.0));
	imageStore(o_PTFGuide, pixel, vec4(normalize(mat3(u_Camera.InverseViewMatrix) * N), sky ? 0.0 : -P.z));
	imageStore(o_PTFReflectance, pixel, vec4(reflectance, 0.0));
}

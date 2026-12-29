// ------------------------------------------------------------------
// -- Lux fast path tracer: a clean picture from a few samples      --
// ------------------------------------------------------------------
//
// The fast path tracer traces one pixel of each 4x4 block per frame. This edge-aware a-trous filter fills the pixels that have no
// sample yet and removes the noise of those with few, on radiance divided by the surface's reflectance so textures stay sharp.
// Each tap counts by its number of samples. A pixel with enough samples of its own is passed through untouched, so the picture
// converges to the accumulated path-traced image. PathTraceGuides.glsl prepares the inputs. See docs/GI_PLAN.md.
//
#version 460 core
#pragma stage : comp
#extension GL_EXT_samplerless_texture_functions : require
#extension GL_EXT_control_flow_attributes : require

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#include <PathTraceFast.glslh>

layout(set = 1, binding = 217) uniform texture2D u_PTFInput; // radiance / reflectance, a = samples
layout(rgba16f, set = 1, binding = 218) uniform writeonly image2D o_PTFOutput;
layout(set = 1, binding = 219) uniform texture2D u_PTFGuide; // xyz world normal, w = view depth (0 = sky)
layout(set = 1, binding = 220) uniform texture2D u_PTFReflectance;

layout(push_constant) uniform PathTraceResolvePush
{
	uvec4 StepFirstLast; // x: distance between taps, y: first iteration, z: last iteration, w: bit 0 faster filter, bits 8-19 trace grid
} u_Push;

// From here on the filter fades out; at the second count a pixel shows only its own samples.
// Below this many samples a pixel's brightness says little, so the first iteration does not compare it.
const float PTF_KEEP_EDGES = 64.0;
const float PTF_FADE_START = 64.0;
const float PTF_FADE_END = 1024.0;

float Lum(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }

void FilterTap(ivec2 offset, int radius, ivec2 pixel, ivec2 size, bool sky, bool first, float samples,
	vec3 N, vec3 plane, float depth, float ownLum, float sigma,
	inout vec3 sum, inout float weightSum, inout vec3 peakContribution, inout float peakWeight, inout float peakLum)
{
	const int x = offset.x, y = offset.y;
	const ivec2 q = pixel + ivec2(x, y) * int(u_Push.StepFirstLast.x);
	if (any(lessThan(q, ivec2(0))) || any(greaterThanEqual(q, size)))
		return;
	const vec4 tap = texelFetch(u_PTFInput, q, 0);
	const vec4 tapGuide = texelFetch(u_PTFGuide, q, 0);
	if (tap.a <= 0.0 || sky != (tapGuide.w <= 0.0))
		return;
	float falloff = float(x * x + y * y) / (0.5 * float(radius * radius));
	float facing = 1.0;
	if (!sky)
	{
		facing = max(dot(N, tapGuide.xyz), 0.0);
		facing *= facing;
		facing *= facing;
		facing *= facing;
		facing *= facing; // ^16
		falloff += abs(dot(plane.xy, vec2(offset)) * tapGuide.w + plane.z * (tapGuide.w - depth));
	}
	if (samples >= PTF_KEEP_EDGES || !first)
		falloff += abs(Lum(tap.rgb) - ownLum) / sigma;
	const float weight = facing * exp(-falloff);
	sum += tap.rgb * (weight * tap.a);
	weightSum += weight * tap.a;
	if (first && !sky && samples < PTF_KEEP_EDGES && weight > 0.05 && Lum(tap.rgb) > peakLum)
	{
		peakLum = Lum(tap.rgb);
		peakWeight = weight * tap.a;
		peakContribution = tap.rgb * peakWeight;
	}
}

void main()
{
	const ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	const ivec2 size = imageSize(o_PTFOutput);
	if (any(greaterThanEqual(pixel, size)))
		return;
	const bool first = u_Push.StepFirstLast.y != 0u, last = u_Push.StepFirstLast.z != 0u;

	const vec4 guide = texelFetch(u_PTFGuide, pixel, 0);
	const bool sky = guide.w <= 0.0;
	const vec3 ray = PTFViewPositionAt(pixel, size, 1.0);
	const vec3 N = guide.xyz;
	const vec3 viewN = N * mat3(u_Camera.InverseViewMatrix);

	const vec4 centre = texelFetch(u_PTFInput, pixel, 0);
	const vec3 own = centre.rgb;
	// Only one phase in each 4x4 block changed. Keep the previous first-pass
	// result when none of its taps can reach that phase. Reprojection and
	// resets send a zero grid and always rebuild every pixel.
	const uint grid = u_Push.StepFirstLast.w;
	if (first && bitfieldExtract(grid, 8, 4) == 4u && centre.a >= 4.0)
	{
		const ivec2 phase = ivec2(bitfieldExtract(grid, 12, 4), bitfieldExtract(grid, 16, 4));
		const ivec2 distanceToPhase = abs(((pixel - phase + 2) & 3) - 2);
		if (centre.a >= PTF_KEEP_EDGES)
		{
			// The radius-one square includes the four local luminance taps.
			if (max(distanceToPhase.x, distanceToPhase.y) > 1)
				return;
		}
		else if ((grid & 1u) != 0u && distanceToPhase.x + distanceToPhase.y > 2)
			return;
	}
	vec3 result = own;
	float samples = centre.a;
	if (centre.a < PTF_FADE_END)
	{
		// For perspective rays the direction varies linearly across the screen.
		// Project the centre ray and the two per-tap increments onto the normal once.
		const vec2 focal = vec2(u_Camera.ProjectionMatrix[0][0], u_Camera.ProjectionMatrix[1][1]);
		const vec2 delta = vec2(2.0, -2.0) * float(u_Push.StepFirstLast.x) / (vec2(size) * focal);
		const vec3 plane = vec3(delta * viewN.xy, dot(ray, viewN)) / (0.01 + 0.01 * abs(guide.w));
		float ownLum = Lum(own);
		if (first && centre.a >= PTF_KEEP_EDGES)
		{
			// One pixel's mean is still noisy: a dark one among lit neighbours would reject them all and stay dark.
			vec2 local = vec2(ownLum, 1.0) * centre.a;
			for (int i = 0; i < 4; i++)
			{
				const ivec2 q = clamp(pixel + ivec2((i & 1) * 2 - 1, (i & 2) - 1), ivec2(0), size - 1);
				const vec4 tapGuide = texelFetch(u_PTFGuide, q, 0);
				if (sky != (tapGuide.w <= 0.0) || (!sky && dot(N, tapGuide.xyz) < 0.7))
					continue;
				const vec4 tap = texelFetch(u_PTFInput, q, 0);
				local += vec2(Lum(tap.rgb), 1.0) * tap.a;
			}
			ownLum = local.x / local.y;
		}
		// The noise left in a mean falls with the square root of its sample count.
		const float sigma = 6.0 * (ownLum + 0.02) / sqrt(max(centre.a, 1.0));
		const int radius = first && centre.a < 4.0 ? 3 : (centre.a < PTF_FADE_START ? 2 : 1);
		// The faster filter reads a diamond of 12 pixels instead of a square. The second pass uses four taps at radius one.
		const bool sparse = (radius == 2 || (!first && radius == 1)) && (u_Push.StepFirstLast.w & 1u) != 0u;
		vec3 sum = vec3(0.0);
		float weightSum = 0.0;
		// Limit an isolated bright neighbour before it spreads to an entire block.
		// Keep the original samples intact for accumulation and final convergence.
		vec3 peakContribution = vec3(0.0);
		float peakWeight = 0.0, peakLum = 0.0;
		// Fixed footprints let the compiler issue independent loads. Keep row order
		// so edge rejection, peak selection and floating point sums stay unchanged.
		if (sparse && radius == 1)
		{
			const ivec2 crossTaps[4] = ivec2[](ivec2(0,-1), ivec2(-1,0), ivec2(1,0), ivec2(0,1));
			[[unroll]] for (int i = 0; i < 4; ++i)
				FilterTap(crossTaps[i], 1, pixel, size, sky, first, centre.a, N, plane, guide.w, ownLum, sigma,
					sum, weightSum, peakContribution, peakWeight, peakLum);
		}
		else if (sparse)
		{
			const ivec2 diamond[12] = ivec2[](ivec2(0,-2), ivec2(-1,-1), ivec2(0,-1), ivec2(1,-1),
				ivec2(-2,0), ivec2(-1,0), ivec2(1,0), ivec2(2,0), ivec2(-1,1), ivec2(0,1), ivec2(1,1), ivec2(0,2));
			[[unroll]] for (int i = 0; i < 12; ++i)
				FilterTap(diamond[i], 2, pixel, size, sky, first, centre.a, N, plane, guide.w, ownLum, sigma,
					sum, weightSum, peakContribution, peakWeight, peakLum);
		}
		else if (radius == 1)
		{
			[[unroll]] for (int y = -1; y <= 1; ++y)
			{
				[[unroll]] for (int x = -1; x <= 1; ++x)
				{
					if (x != 0 || y != 0)
						FilterTap(ivec2(x, y), 1, pixel, size, sky, first, centre.a, N, plane, guide.w, ownLum, sigma,
							sum, weightSum, peakContribution, peakWeight, peakLum);
				}
			}
		}
		else if (radius == 2)
		{
			[[unroll]] for (int y = -2; y <= 2; ++y)
			{
				[[unroll]] for (int x = -2; x <= 2; ++x)
				{
					if (x != 0 || y != 0)
						FilterTap(ivec2(x, y), 2, pixel, size, sky, first, centre.a, N, plane, guide.w, ownLum, sigma,
							sum, weightSum, peakContribution, peakWeight, peakLum);
				}
			}
		}
		else
		{
			for (int y = -radius; y <= radius; y++)
			{
				[[unroll]] for (int x = -3; x <= 3; x++)
				{
					if (abs(x) > radius || (x == 0 && y == 0))
						continue;
					FilterTap(ivec2(x, y), radius, pixel, size, sky, first, centre.a, N, plane, guide.w, ownLum, sigma,
						sum, weightSum, peakContribution, peakWeight, peakLum);
				}
			}
		}
		if (peakWeight > 0.0 && weightSum - peakWeight > 2.0 && peakLum > Lum(own))
		{
			float others = max(0.0, Lum(sum - peakContribution)) / (weightSum - peakWeight);
			float limit = 4.0 * (max(others, Lum(own)) + 0.01);
			float confidence = 1.0 - smoothstep(8.0, PTF_KEEP_EDGES, centre.a);
			sum -= peakContribution * (confidence * max(0.0, 1.0 - limit / peakLum));
		}
		if (centre.a > 0.0)
		{
			vec3 kept = own;
			// A lone bright sample among darker neighbours waits for more samples before it shows.
			if (first && centre.a < 16.0 && weightSum > 1e-4)
				kept *= min(1.0, 4.0 * (Lum(sum / weightSum) + 0.01) / max(Lum(own), 1e-6));
			sum += kept * centre.a;
			weightSum += centre.a;
		}
		if (weightSum > 1e-6)
		{
			result = mix(sum / weightSum, own, smoothstep(PTF_FADE_START, PTF_FADE_END, centre.a));
			// Never let the filter's reach look like convergence: only a pixel's own samples reach the pass-through count.
			samples = max(centre.a, min(weightSum, PTF_FADE_START));
		}
	}

	if (!last)
	{
		imageStore(o_PTFOutput, pixel, vec4(min(result, vec3(65504.0)), min(samples, 65504.0)));
		return;
	}
	imageStore(o_PTFOutput, pixel, vec4(min(result * texelFetch(u_PTFReflectance, pixel, 0).rgb, vec3(65504.0)), 1.0));
}

// --------------------------------------------------------------
// -- Lux fast path tracer: carry the samples to a moved camera --
// --------------------------------------------------------------
//
// When the camera or the scene moves, the accumulated samples are moved to where their surfaces are now instead of being thrown
// away. Four neighbours of the previous position are tested by normal and depth against the guides PathTraceGuides.glsl kept, and
// the carried sample count is capped so that new samples replace old ones. A reset clears every pixel. See docs/GI_PLAN.md.
//
#version 460 core
#pragma stage : comp
#extension GL_EXT_samplerless_texture_functions : require
#extension GL_EXT_ray_query : require

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#define LUX_PTF_SURFACE
#include <PathTraceFast.glslh>

layout(set = 1, binding = 213) uniform texture2D u_PTFPrevAccum;       // rgb mean radiance, a = samples
layout(set = 1, binding = 214) uniform texture2D u_PTFPrevGuide;       // xyz world normal, w = view depth (0 = sky)
layout(set = 1, binding = 215) uniform texture2D u_PTFPrevReflectance;
layout(rgba32f, set = 1, binding = 216) uniform writeonly image2D o_PTFAccum;

layout(push_constant) uniform PathTraceReprojectPush
{
	mat4 PreviousViewProjection;
	vec4 Params; // x: largest sample count to carry (0 = reset), y: 1 = the scene has refractive glass
} u_Push;

void main()
{
	const ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	const ivec2 size = imageSize(o_PTFAccum);
	if (any(greaterThanEqual(pixel, size)))
		return;
	if (u_Push.Params.x <= 0.0)
	{
		imageStore(o_PTFAccum, pixel, vec4(0.0));
		return;
	}

	const PTFSurface s = PTFReadSurface(pixel, size, u_Push.Params.y > 0.0);
	const bool sky = s.Sky;
	const vec3 viewPosition = PTFViewPositionAt(pixel, size, sky ? 1.0 : s.Depth);
	const vec4 world = u_Camera.InverseViewMatrix * vec4(viewPosition, sky ? 0.0 : 1.0); // the sky only turns
	const vec4 clip = u_Push.PreviousViewProjection * world;
	if (clip.w <= 1e-5)
	{
		imageStore(o_PTFAccum, pixel, vec4(0.0));
		return;
	}

	const vec2 position = vec2(clip.x / clip.w * 0.5 + 0.5, 0.5 - clip.y / clip.w * 0.5) * vec2(size) - 0.5;
	const ivec2 base = ivec2(floor(position));
	const vec2 f = position - vec2(base);
	vec3 light = vec3(0.0);
	float samples = 0.0, coverage = 0.0;
	for (int i = 0; i < 4; i++)
	{
		const ivec2 q = base + ivec2(i & 1, i >> 1);
		if (any(lessThan(q, ivec2(0))) || any(greaterThanEqual(q, size)))
			continue;
		const vec4 guide = texelFetch(u_PTFPrevGuide, q, 0);
		if (sky != (guide.w <= 0.0) || (!sky && (dot(guide.xyz, s.Normal) < 0.85 || abs(guide.w - clip.w) > 0.02 * clip.w + 0.01)))
			continue;
		const float w = ((i & 1) != 0 ? f.x : 1.0 - f.x) * ((i >> 1) != 0 ? f.y : 1.0 - f.y);
		const vec4 previous = texelFetch(u_PTFPrevAccum, q, 0);
		const vec3 reflectance = sky ? vec3(1.0) : max(texelFetch(u_PTFPrevReflectance, q, 0).rgb, vec3(0.02));
		light += previous.rgb / reflectance * (previous.a * w);
		samples += previous.a * w;
		coverage += w;
	}
	if (samples <= 1e-4 || coverage <= 1e-3)
	{
		imageStore(o_PTFAccum, pixel, vec4(0.0));
		return;
	}
	light /= samples;
	samples /= coverage;
	// A reflection moves with the viewer, and so does what glass shows: those surfaces forget their samples sooner.
	const float limit = u_Push.Params.x * mix(0.12, 1.0, s.Glass ? 0.0 : smoothstep(0.1, 0.5, s.Rough));
	imageStore(o_PTFAccum, pixel, vec4(light * s.Reflectance, min(samples, limit)));
}

// Spatial upscale: AMD FidelityFX Super Resolution 1 EASU (edge adaptive), ported from ffx_fsr1.h (MIT).
// Runs on the tone-mapped image, from the render resolution to the output resolution. No history.
#version 450 core
#pragma stage : comp

#include <Samplers.glslh>

layout(set = 1, binding = 0, rgba8) restrict writeonly uniform image2D o_Output;
layout(set = 1, binding = 1) uniform texture2D u_InputTex;

layout(push_constant) uniform PushConstants
{
	vec4 Sizes; // input width, height, output width, height
} u_Uniforms;

layout(local_size_x = 8, local_size_y = 8) in;

vec3 Fetch(vec2 fp, vec2 offset)
{
	return textureLod(sampler2D(u_InputTex, r_PointSampler), (fp + offset + 0.5) / u_Uniforms.Sizes.xy, 0.0).rgb;
}

float Luma(vec3 c) { return c.b * 0.5 + (c.r * 0.5 + c.g); }

// One of the four bilinear quadrants: accumulates edge direction and length. a..e is a plus shape centred on c.
void Set(inout vec2 dir, inout float len, float w, float a, float b, float c, float d, float e)
{
	float lenX = max(abs(d - c), abs(c - b));
	float dirX = d - b;
	lenX = clamp(abs(dirX) / max(lenX, 1.0 / 32768.0), 0.0, 1.0);
	float lenY = max(abs(e - c), abs(c - a));
	float dirY = e - a;
	lenY = clamp(abs(dirY) / max(lenY, 1.0 / 32768.0), 0.0, 1.0);
	dir += vec2(dirX, dirY) * w;
	len += (lenX * lenX + lenY * lenY) * w;
}

void Tap(inout vec3 color, inout float weight, vec2 off, vec2 dir, vec2 len, float lob, float clp, vec3 c)
{
	vec2 v = vec2(dot(off, dir), dot(off, vec2(-dir.y, dir.x))) * len;
	float d2 = min(dot(v, v), clp);
	float wB = 2.0 / 5.0 * d2 - 1.0;
	float wA = lob * d2 - 1.0;
	wB *= wB;
	wA *= wA;
	wB = 25.0 / 16.0 * wB - (25.0 / 16.0 - 1.0);
	float w = wB * wA;
	color += c * w;
	weight += w;
}

void main()
{
	const ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(vec2(pixel), u_Uniforms.Sizes.zw)))
		return;

	vec2 pp = (vec2(pixel) + 0.5) * u_Uniforms.Sizes.xy / u_Uniforms.Sizes.zw - 0.5;
	const vec2 fp = floor(pp);
	pp -= fp;

	//    b c
	//  e f g h
	//  i j k l
	//    n o
	const vec3 b = Fetch(fp, vec2(0, -1)), c = Fetch(fp, vec2(1, -1));
	const vec3 e = Fetch(fp, vec2(-1, 0)), f = Fetch(fp, vec2(0, 0)), g = Fetch(fp, vec2(1, 0)), h = Fetch(fp, vec2(2, 0));
	const vec3 i = Fetch(fp, vec2(-1, 1)), j = Fetch(fp, vec2(0, 1)), k = Fetch(fp, vec2(1, 1)), l = Fetch(fp, vec2(2, 1));
	const vec3 n = Fetch(fp, vec2(0, 2)), o = Fetch(fp, vec2(1, 2));

	const float bL = Luma(b), cL = Luma(c), eL = Luma(e), fL = Luma(f), gL = Luma(g), hL = Luma(h);
	const float iL = Luma(i), jL = Luma(j), kL = Luma(k), lL = Luma(l), nL = Luma(n), oL = Luma(o);

	vec2 dir = vec2(0.0);
	float len = 0.0;
	Set(dir, len, (1.0 - pp.x) * (1.0 - pp.y), bL, eL, fL, gL, jL);
	Set(dir, len, pp.x * (1.0 - pp.y), cL, fL, gL, hL, kL);
	Set(dir, len, (1.0 - pp.x) * pp.y, fL, iL, jL, kL, nL);
	Set(dir, len, pp.x * pp.y, gL, jL, kL, lL, oL);

	float dirR = dot(dir, dir);
	const bool zero = dirR < 1.0 / 32768.0;
	dir = zero ? vec2(1.0, 0.0) : dir * inversesqrt(dirR);

	len = len * 0.5;
	len *= len;
	const float stretch = dot(dir, dir) / max(abs(dir.x), abs(dir.y));
	const vec2 len2 = vec2(1.0 + (stretch - 1.0) * len, 1.0 - 0.5 * len);
	const float lob = 0.5 + ((1.0 / 4.0 - 0.04) - 0.5) * len;
	const float clp = 1.0 / lob;

	vec3 color = vec3(0.0);
	float weight = 0.0;
	Tap(color, weight, vec2(0, -1) - pp, dir, len2, lob, clp, b);
	Tap(color, weight, vec2(1, -1) - pp, dir, len2, lob, clp, c);
	Tap(color, weight, vec2(-1, 1) - pp, dir, len2, lob, clp, i);
	Tap(color, weight, vec2(0, 1) - pp, dir, len2, lob, clp, j);
	Tap(color, weight, vec2(0, 0) - pp, dir, len2, lob, clp, f);
	Tap(color, weight, vec2(-1, 0) - pp, dir, len2, lob, clp, e);
	Tap(color, weight, vec2(1, 1) - pp, dir, len2, lob, clp, k);
	Tap(color, weight, vec2(2, 1) - pp, dir, len2, lob, clp, l);
	Tap(color, weight, vec2(2, 0) - pp, dir, len2, lob, clp, h);
	Tap(color, weight, vec2(1, 0) - pp, dir, len2, lob, clp, g);
	Tap(color, weight, vec2(1, 2) - pp, dir, len2, lob, clp, o);
	Tap(color, weight, vec2(0, 2) - pp, dir, len2, lob, clp, n);

	// Clamp to the four nearest texels so the negative lobe cannot ring.
	const vec3 lo = min(min(f, g), min(j, k));
	const vec3 hi = max(max(f, g), max(j, k));
	imageStore(o_Output, pixel, vec4(min(hi, max(lo, color / weight)), 1.0));
}

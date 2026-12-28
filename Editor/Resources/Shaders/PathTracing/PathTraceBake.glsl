// ------------------------------------------
// -- Lux lightmap baker (editor-only, GPU) --
// ------------------------------------------
//
// One invocation per lightmap texel. A texel stores a world position and normal (written by the CPU
// rasteriser of the mesh's lightmap UVs); each dispatch adds one cosine-weighted hemisphere path to a
// running mean, so after N dispatches the texel holds the mean incident radiance (irradiance / pi). That
// is *indirect* light only: rays leave the texel, and whatever they hit is shaded fully (direct light,
// emission, further bounces). The raster renderer keeps its own direct lighting and adds
// albedo * (1 - metalness) * this value as indirect diffuse (GBuffer_Static.glsl).
//
#version 460 core
#pragma stage : comp
#extension GL_EXT_ray_query : require
#extension GL_EXT_nonuniform_qualifier : require

layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;

#include <PathTraceCommon.glslh>

struct LMTexel
{
	vec4 Position; // world position, w unused
	vec4 Normal;   // world normal, w = 1 for a texel covered by geometry
};

layout(std430, set = 1, binding = 80) readonly buffer LMTexels { LMTexel Texels[]; };
// Two running means per texel: [2i] = radiance, a = share of rays that first hit a back face;
// [2i + 1] = luminance-weighted ray direction, w = luminance.
layout(std430, set = 1, binding = 81) buffer LMAccum { vec4 Accum[]; };

void main()
{
	const uvec2 texelCoordinate = gl_GlobalInvocationID.xy;
	if (any(greaterThanEqual(texelCoordinate, u_Push.SizeFrameBounces.xy)))
		return;
	const uint index = texelCoordinate.y * u_Push.SizeFrameBounces.x + texelCoordinate.x;

	const LMTexel texel = Texels[index];
	if (texel.Normal.w < 0.5)
		return;

	const uint frame = u_Push.SizeFrameBounces.z;
	g_Rng = PCG(index + PCG(frame * 9781u + 7u));

	vec3 n = normalize(texel.Normal.xyz);
	vec3 t, b;
	Basis(n, t, b);
	float u1 = Rand(), u2 = Rand();
	float r = sqrt(u1);
	float phi = 2.0 * PI * u2;
	vec3 dir = normalize(t * (r * cos(phi)) + b * (r * sin(phi)) + n * sqrt(max(1.0 - u1, 0.0)));

	const vec3 origin = texel.Position.xyz + n * 2e-3;
	float hitDistance;
	bool backface;
	const float buried = TraceDistance(origin, dir, 65504.0, hitDistance, backface) && backface ? 1.0 : 0.0;
	vec3 incident = TracePath(origin, dir, u_Push.SizeFrameBounces.w);
	float peak = max(incident.r, max(incident.g, incident.b));
	if (peak > 64.0)
		incident *= 64.0 / peak;

	const float luminance = dot(incident, vec3(0.2126, 0.7152, 0.0722));
	const float weight = 1.0 / float(frame + 1u);
	const vec4 light = frame == 0u ? vec4(0.0) : Accum[2u * index];
	const vec4 weighted = frame == 0u ? vec4(0.0) : Accum[2u * index + 1u];
	Accum[2u * index] = mix(light, vec4(incident, buried), weight);
	Accum[2u * index + 1u] = mix(weighted, vec4(dir * luminance, luminance), weight);
}

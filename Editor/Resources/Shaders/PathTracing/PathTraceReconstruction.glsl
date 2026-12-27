#version 460 core
#pragma stage : comp
#extension GL_EXT_ray_query : require
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_samplerless_texture_functions : require

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#define LUX_PATH_TRACE_RECONSTRUCTION
#include <PathTracePixel.glslh>

layout(rg16f,   set = 1, binding = 186) uniform writeonly image2D o_RRMotion;
layout(r32f,    set = 1, binding = 187) uniform writeonly image2D o_RRViewDepth;
layout(rgba16f, set = 1, binding = 188) uniform writeonly image2D o_RRNormals;
layout(rgba16f, set = 1, binding = 189) uniform writeonly image2D o_RRDiffuseAlbedo;
layout(rgba16f, set = 1, binding = 190) uniform writeonly image2D o_RRSpecularAlbedo;
layout(r32f,    set = 1, binding = 191) uniform writeonly image2D o_RRSpecularHitDistance;
// Per traced instance, the rows that take a world position to where it was last frame.
layout(std430, set = 1, binding = 192) readonly buffer RRObjectMotion { uvec4 ObjectMotionCount; vec4 ObjectMotion[]; };

float ReflectedHitDistance(vec3 origin, vec3 direction)
{
	float distance;
	bool backface;
	TraceDistance(origin, direction, 65504.0, distance, backface);
	return distance;
}

vec3 SpecularGuide(Surface surface, vec3 viewDirection)
{
	// Split-sum environment BRDF with the same analytic fit as LuxEnvBRDFApprox.
	float NoV = max(dot(surface.N, viewDirection), 0.0);
	vec4 r = surface.Rough * vec4(-1.0, -0.0275, -0.572, 0.022) + vec4(1.0, 0.0425, 1.04, -0.04);
	float a004 = min(r.x * r.x, exp2(-9.28 * NoV)) * r.x + r.y;
	vec2 scaleBias = vec2(-1.04, 1.04) * a004 + r.zw;
	return clamp(surface.F0 * scaleBias.x + scaleBias.y, vec3(0.0), vec3(1.0));
}

void main()
{
	const uvec2 pixel = gl_GlobalInvocationID.xy;
	const uvec2 size = u_Push.SizeFrameBounces.xy;
	if (any(greaterThanEqual(pixel, size)))
		return;

	const uint frame = u_Push.SizeFrameBounces.z;
	// MediumCenter.w packs the output height (low 16 bits) and the light samples per pixel.
	const uint packedOutput = uint(u_Push.MediumCenter.w);
	const uint samples = max(packedOutput >> 16u, 1u);
	g_Rng = PCG(pixel.x + PCG(pixel.y + PCG(frame * 9781u + 1u)));
	const vec2 jitter = vec2(uintBitsToFloat(u_Push.Counts.z), uintBitsToFloat(u_Push.Counts.w));
	const vec2 uv = (vec2(pixel) + 0.5 + jitter) / vec2(size);
	vec3 origin, direction;
	// Twice the output height: NVIDIA's extra -1 mip bias, so textures stay sharp through the upscale.
	GeneratePathTraceCameraRay(uv, (packedOutput & 0xFFFFu) * 2u, origin, direction, g_InitialConeWidth, g_InitialConeAngle);

	// Every sample shares the camera ray, so the input still matches the guides and the jitter given to DLSS.
	vec3 radiance = vec3(0.0);
	for (uint i = 0u; i < samples; ++i)
	{
		g_ConeWidth = g_InitialConeWidth;
		g_ConeAngle = g_InitialConeAngle;
		radiance += FinishPathTraceSample(TracePath(origin, direction, u_Push.SizeFrameBounces.w));
	}
	radiance /= float(samples);
	const ivec2 p = ivec2(pixel);
	imageStore(o_PathTraceImage, p, vec4(min(radiance, vec3(65504.0)), 1.0));

	// Use the same primary ray for all guides. The sky's motion is only rotational.
	// Reset the ray cone before shading the first surface after the illumination path.
	g_ConeWidth = g_InitialConeWidth;
	g_ConeAngle = g_InitialConeAngle;
	Surface surface;
	const bool hit = TraceClosest(origin, direction, surface);
	vec3 previousP = surface.P;
	if (hit && g_HitInstance < ObjectMotionCount.x)
	{
		const vec4 p = vec4(surface.P, 1.0);
		const uint row = 3u * g_HitInstance;
		previousP = vec3(dot(ObjectMotion[row], p), dot(ObjectMotion[row + 1u], p), dot(ObjectMotion[row + 2u], p));
	}
	const vec4 previousClip = u_Camera.PreviousViewProjectionMatrix * (hit ? vec4(previousP, 1.0) : vec4(direction, 0.0));
	const vec2 previousUV = previousClip.w > 0.0
		? previousClip.xy / previousClip.w * vec2(0.5, -0.5) + 0.5 : uv;
	imageStore(o_RRMotion, p, vec4(previousUV - uv, 0.0, 0.0));
	if (!hit)
	{
		imageStore(o_RRViewDepth, p, vec4(1.0e6));
		imageStore(o_RRNormals, p, vec4(-direction, 1.0));
		imageStore(o_RRDiffuseAlbedo, p, vec4(clamp(radiance, 0.0, 1.0), 1.0));
		imageStore(o_RRSpecularAlbedo, p, vec4(0.0));
		imageStore(o_RRSpecularHitDistance, p, vec4(65504.0));
		return;
	}

	float viewDepth = -(u_Camera.ViewMatrix * vec4(surface.P, 1.0)).z;
	float distance = ReflectedHitDistance(surface.P + surface.N * 1e-3, reflect(direction, surface.N));
	imageStore(o_RRViewDepth, p, vec4(viewDepth));
	imageStore(o_RRNormals, p, vec4(surface.N, surface.Rough));
	imageStore(o_RRDiffuseAlbedo, p, vec4(surface.Albedo * (1.0 - surface.Metal), 1.0));
	imageStore(o_RRSpecularAlbedo, p, vec4(SpecularGuide(surface, -direction), 1.0));
	imageStore(o_RRSpecularHitDistance, p, vec4(distance));
}

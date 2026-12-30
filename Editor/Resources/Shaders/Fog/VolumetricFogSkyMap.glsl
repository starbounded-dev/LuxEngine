#version 460 core
#pragma stage : comp
#extension GL_EXT_samplerless_texture_functions : require

// Volumetric fog: how much of the sky each place on the terrain sees. Computed when the terrain changes.

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#include <Buffers.glslh>
#include <Samplers.glslh>
#include <VolumetricFog.glslh>

layout(set = 1, binding = 320) uniform texture2D u_FogTerrain;
layout(rgba32f, set = 1, binding = 327) uniform writeonly image2D o_FogSkyMap; // visibility, ground height

void main()
{
	const ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	const ivec2 size = imageSize(o_FogSkyMap);
	if (any(greaterThanEqual(pixel, size)))
		return;

	const float width = 1.0 / u_Fog.Terrain.z;
	const vec2 uv = (vec2(pixel) + 0.5) / vec2(size);
	const float ground = textureLod(sampler2D(u_FogTerrain, r_LinearSampler), uv, 0.0).r;
	float visibility = 0.0;
	for (int a = 0; a < 16; a++)
	{
		const float angle = (float(a) + 0.5) * 6.2831853 / 16.0;
		const vec2 direction = vec2(cos(angle), sin(angle));
		float slope = 0.0; // tangent of the horizon's elevation
		float distance = width / 512.0;
		for (int i = 0; i < 24 && distance < width; i++, distance *= 1.3)
		{
			const vec2 at = uv + direction * distance * u_Fog.Terrain.z;
			if (any(lessThan(at, vec2(0.0))) || any(greaterThan(at, vec2(1.0))))
				break;
			slope = max(slope, (textureLod(sampler2D(u_FogTerrain, r_LinearSampler), at, 0.0).r - ground - 2.0) / distance);
		}
		visibility += 1.0 / (1.0 + slope * slope); // cos^2 of the horizon: its share of a cosine-weighted sky
	}
	imageStore(o_FogSkyMap, pixel, vec4(visibility / 16.0, ground, 0.0, 0.0));
}

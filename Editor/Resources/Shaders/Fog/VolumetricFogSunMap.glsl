#version 460 core
#pragma stage : comp
#extension GL_EXT_samplerless_texture_functions : require

// Volumetric fog, step 0: a top-down map around the camera of what the terrain and the clouds take from the sun,
// and how much cloud is overhead (for rain fog). After the RDR2 terrain shadow map (Bauer 2019).

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#include <Buffers.glslh>
#include <Samplers.glslh>
#include <CloudSunShadow.glslh>
#include <VolumetricFog.glslh>

layout(set = 1, binding = 320) uniform texture2D u_FogTerrain;
layout(rgba32f, set = 1, binding = 322) uniform writeonly image2D o_FogSunMap;

void main()
{
	const ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	const ivec2 size = imageSize(o_FogSunMap);
	if (any(greaterThanEqual(pixel, size)))
		return;

	const vec2 xz = u_Fog.SunMap.xy + ((vec2(pixel) + 0.5) / vec2(size) - 0.5) / u_Fog.SunMap.z;
	const vec3 sun = u_Scene.DirectionalLights.Direction;
	float shadowHeight = -1.0e6;
	float occluder = 0.0;
	if (u_Fog.Map2.w != 0.0 && sun.y > 0.0)
	{
		const float flatLength = max(length(sun.xz), 1e-4);
		const vec2 step = sun.xz / flatLength;
		const float slope = sun.y / flatLength;
		const float reach = 1.0 / u_Fog.Terrain.z; // the terrain's width
		float distance = 0.0;
		for (int i = 0; i < 96; i++)
		{
			distance += max(reach / 512.0, distance * 0.04);
			const vec2 uv = (xz + step * distance - u_Fog.Terrain.xy) * u_Fog.Terrain.z;
			if (distance > reach)
				break;
			if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))))
				continue;
			// The height a ray from here to this sample needs to clear it.
			const float height = textureLod(sampler2D(u_FogTerrain, r_LinearSampler), uv, 0.0).r - distance * slope;
			if (height > shadowHeight)
			{
				shadowHeight = height;
				occluder = distance;
			}
		}
	}
	const vec3 ground = vec3(xz.x, u_Fog.SunMap.w, xz.y);
	const float cloudSun = sun.y > 0.0 ? CloudSunTransmittance(ground, sun) : 1.0;
	// Tilted, not straight up: the cloud shell's quadratic cancels to nothing for a vertical ray.
	const float cover = u_Fog.Map2.y > 0.0 ? 1.0 - CloudSunTransmittance(ground, normalize(vec3(0.3, 1.0, 0.0))) : 0.0;
	imageStore(o_FogSunMap, pixel, vec4(shadowHeight, occluder, cloudSun, cover));
}

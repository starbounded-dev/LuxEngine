#version 460 core
#pragma stage : comp
#extension GL_EXT_samplerless_texture_functions : require

// Volumetric fog, step 4: march the fog behind the froxels at half resolution, with a jittered start blended over
// frames. Fog volumes and local lights stay in the froxels.

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#include <Buffers.glslh>
#include <Samplers.glslh>
#include <VolumetricFog.glslh>
#include <Water.glslh>
#include <VolumetricFogMedium.glslh>
#include <FogSkyOcclusion.glslh>

layout(set = 1, binding = 1) uniform textureCube u_EnvIrradianceTex;
layout(set = 1, binding = 314) uniform texture2D u_FogDepth;
layout(set = 1, binding = 316) uniform texture2D u_FogClouds;
layout(set = 1, binding = 317) uniform texture2D u_FogCloudDistance;
layout(set = 1, binding = 323) uniform texture2D u_FogFarHistory;
layout(rgba16f, set = 1, binding = 324) uniform writeonly image2D o_FogFar; // rgb in-scattered light, a transmittance

const int STEPS = 32;

void main()
{
	const ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	const ivec2 size = imageSize(o_FogFar);
	if (any(greaterThanEqual(pixel, size)))
		return;

	const ivec2 full = min(pixel * 2 + 1, textureSize(u_FogDepth, 0) - 1);
	const vec2 uv = (vec2(full) + 0.5) / vec2(textureSize(u_FogDepth, 0));
	const vec3 unit = FogViewPosition(uv, 1.0);
	const float stretch = length(unit);
	const float deviceDepth = texelFetch(u_FogDepth, full, 0).r;
	float travel = u_Fog.FarRange.x;
	if (deviceDepth > 1e-6)
		travel = min(travel, LinearizeDeviceDepth(deviceDepth) * stretch);
	int water;
	travel = WaterHit(u_Camera.InverseViewMatrix[3].xyz, normalize(mat3(u_Camera.InverseViewMatrix) * unit), travel, water);
	const ivec2 cloudTexel = ivec2(uv * vec2(textureSize(u_FogClouds, 0)));
	const float cloudTransmittance = texelFetch(u_FogClouds, cloudTexel, 0).a;
	if (cloudTransmittance < 0.999)
		travel = mix(min(texelFetch(u_FogCloudDistance, cloudTexel, 0).r, travel), travel, cloudTransmittance);

	const float start = u_Fog.Medium.w * stretch;
	vec3 radiance = vec3(0.0);
	float transmittance = 1.0;
	if (travel > start)
	{
		const vec3 origin = u_Camera.InverseViewMatrix[3].xyz;
		const vec3 direction = normalize(mat3(u_Camera.InverseViewMatrix) * unit);
		const vec3 sky = 0.5 * (textureLod(samplerCube(u_EnvIrradianceTex, r_LinearSampler), vec3(0.0, 1.0, 0.0), 0.0).rgb
			+ textureLod(samplerCube(u_EnvIrradianceTex, r_LinearSampler), vec3(0.0, -1.0, 0.0), 0.0).rgb)
			* u_Scene.EnvironmentMapIntensity * u_Fog.Phase.z;
		const vec3 sun = u_Scene.DirectionalLights.Radiance * u_Scene.DirectionalLights.Multiplier * u_Fog.Phase.w;
		const float cosSun = dot(direction, u_Scene.DirectionalLights.Direction);
		// Interleaved gradient noise, moved on each frame.
		const float jitter = fract(52.9829189 * fract(dot(vec2(pixel), vec2(0.06711056, 0.00583715))) + u_Fog.Grid.y);
		float previous = start;
		for (int i = 0; i < STEPS && transmittance > 0.003; i++)
		{
			const float next = start * pow(travel / start, float(i + 1) / float(STEPS));
			const float stepLength = next - previous;
			const vec3 world = origin + direction * (previous + stepLength * jitter);
			previous = next;
			const float extinction = FogHeightDensity(world.y) + FogMapDensity(world);
			if (extinction <= 1e-7)
				continue;
			vec3 light = sky * FogSkyVisibility(world, r_LinearSampler);
			if (u_Scene.DirectionalLights.Multiplier > 0.0)
				light += sun * FogSunMapVisibility(world) * FogPhase(cosSun, u_Fog.Albedo.w, extinction);
			const float stepTransmittance = exp(-extinction * stepLength);
			radiance += transmittance * (u_Fog.Albedo.rgb * light + u_Fog.Emissive.rgb) * (1.0 - stepTransmittance);
			transmittance *= stepTransmittance;
		}
	}

	vec4 result = vec4(radiance, transmittance);
	if (u_Fog.Emissive.w > 0.0 && travel > start)
	{
		const vec3 world = (u_Camera.InverseViewMatrix * vec4(unit * (travel / stretch), 1.0)).xyz;
		const vec4 previous = u_Camera.PreviousViewProjectionMatrix * vec4(world, 1.0);
		const vec2 previousUV = vec2(previous.x, -previous.y) / max(previous.w, 1e-4) * 0.5 + 0.5;
		if (previous.w > 0.0 && all(greaterThanEqual(previousUV, vec2(0.0))) && all(lessThanEqual(previousUV, vec2(1.0))))
			result = mix(result, textureLod(sampler2D(u_FogFarHistory, r_LinearSampler), previousUV, 0.0), min(u_Fog.Emissive.w, 0.85));
	}
	imageStore(o_FogFar, pixel, result);
}

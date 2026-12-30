#version 460 core
#pragma stage : comp
#extension GL_EXT_samplerless_texture_functions : require

// Volumetric fog, step 4: lay it over the opaque scene, the sky and the clouds. Past the froxels the height fog
// is integrated in closed form, lit by the sun and sky without shadows.

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#include <Buffers.glslh>
#include <Samplers.glslh>
#include <VolumetricFog.glslh>

layout(set = 1, binding = 1) uniform textureCube u_EnvIrradianceTex;
layout(set = 1, binding = 312) uniform texture3D u_FogIntegrated;
layout(set = 1, binding = 313) uniform texture2D u_FogScene;
layout(set = 1, binding = 314) uniform texture2D u_FogDepth;
layout(rgba16f, set = 1, binding = 315) uniform writeonly image2D o_FogResult;
// Quarter-resolution clouds: their transmittance (a) and mean hit distance. White without clouds.
layout(set = 1, binding = 316) uniform texture2D u_FogClouds;
layout(set = 1, binding = 317) uniform texture2D u_FogCloudDistance;

float HeightTransmittance(float entryHeight, float exitHeight, float distance)
{
	const vec2 exponents = -u_Fog.Medium.z * (vec2(entryHeight, exitHeight) - u_Fog.Medium.y);
	const float difference = abs(exponents.y - exponents.x);
	const float span = difference > 1e-3 ? (1.0 - exp(-difference)) / difference : exp(-0.5 * difference);
	const float peak = u_Fog.Medium.x * exp(clamp(max(exponents.x, exponents.y), -80.0, 40.0));
	return exp(-min(distance * peak * span, 80.0));
}

void main()
{
	const ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	const ivec2 size = imageSize(o_FogResult);
	if (any(greaterThanEqual(pixel, size)))
		return;

	const vec2 uv = (vec2(pixel) + 0.5) / vec2(size);
	const vec3 unit = FogViewPosition(uv, 1.0); // metres along the ray per metre of view depth
	const float stretch = length(unit);
	const float deviceDepth = texelFetch(u_FogDepth, pixel, 0).r;
	float travel = u_Fog.FarRange.x; // sky
	if (deviceDepth > 1e-6)
		travel = min(travel, LinearizeDeviceDepth(deviceDepth) * stretch);

	// Where clouds cover the pixel, the fog ends at the cloud rather than at what is behind it.
	const ivec2 cloudTexel = ivec2(uv * vec2(textureSize(u_FogClouds, 0)));
	const float cloudTransmittance = texelFetch(u_FogClouds, cloudTexel, 0).a;
	if (cloudTransmittance < 0.999)
		travel = mix(min(texelFetch(u_FogCloudDistance, cloudTexel, 0).r, travel), travel, cloudTransmittance);

	const float depth = travel / stretch;
	const float w = clamp(FogDepthSlice(depth), 0.0, 1.0) * float(FOG_GRID.z);
	// Texel z holds the light up to the far face of slice z; in front of the first face it fades to nothing.
	vec4 fog = textureLod(sampler3D(u_FogIntegrated, r_LinearSampler), vec3(uv, (w - 0.5) / float(FOG_GRID.z)), 0.0);
	fog = mix(vec4(0.0, 0.0, 0.0, 1.0), fog, clamp(w, 0.0, 1.0));

	const float nearEnd = u_Fog.Medium.w * stretch;
	if (travel > nearEnd)
	{
		const float originHeight = u_Camera.InverseViewMatrix[3].y;
		const vec3 direction = normalize(mat3(u_Camera.InverseViewMatrix) * unit);
		const float transmittance = HeightTransmittance(originHeight + nearEnd * direction.y, originHeight + travel * direction.y, travel - nearEnd);
		const vec3 sky = 0.5 * (textureLod(samplerCube(u_EnvIrradianceTex, r_LinearSampler), vec3(0.0, 1.0, 0.0), 0.0).rgb
			+ textureLod(samplerCube(u_EnvIrradianceTex, r_LinearSampler), vec3(0.0, -1.0, 0.0), 0.0).rgb);
		vec3 source = sky * u_Scene.EnvironmentMapIntensity * u_Fog.Phase.z;
		if (u_Scene.DirectionalLights.Multiplier > 0.0)
			source += u_Scene.DirectionalLights.Radiance * u_Scene.DirectionalLights.Multiplier * u_Fog.Phase.w
				* (FogPhase(dot(direction, u_Scene.DirectionalLights.Direction), u_Fog.Albedo.w, FogHeightDensity(originHeight + nearEnd * direction.y))
					+ u_Fog.Counts.w * FogRainbow(direction, u_Scene.DirectionalLights.Direction));
		const vec3 radiance = u_Fog.Albedo.rgb * source + u_Fog.Emissive.rgb;
		fog.rgb += fog.a * radiance * (1.0 - transmittance);
		fog.a *= transmittance;
	}

	vec4 scene = texelFetch(u_FogScene, pixel, 0);
	scene.rgb = scene.rgb * fog.a + fog.rgb;
	imageStore(o_FogResult, pixel, scene);
}

#version 460 core
#pragma stage : comp
#extension GL_EXT_samplerless_texture_functions : require

// Volumetric fog, step 5: lay the froxels and the far march over the opaque scene, the sky and the clouds.

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#include <Buffers.glslh>
#include <Samplers.glslh>
#include <VolumetricFog.glslh>

layout(set = 1, binding = 312) uniform texture3D u_FogIntegrated;
layout(set = 1, binding = 313) uniform texture2D u_FogScene;
layout(set = 1, binding = 314) uniform texture2D u_FogDepth;
layout(rgba16f, set = 1, binding = 315) uniform writeonly image2D o_FogResult;
// Quarter-resolution clouds: their transmittance (a) and mean hit distance. White without clouds.
layout(set = 1, binding = 316) uniform texture2D u_FogClouds;
layout(set = 1, binding = 317) uniform texture2D u_FogCloudDistance;
layout(set = 1, binding = 325) uniform texture2D u_FogFar;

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

	// The half-resolution march behind the froxels: of the four nearest texels, weigh those at this pixel's depth.
	if (travel > u_Fog.Medium.w * stretch)
	{
		const ivec2 farSize = textureSize(u_FogFar, 0);
		const vec2 position = (vec2(pixel) - 1.0) * 0.5;
		const ivec2 base = ivec2(floor(position));
		const vec2 f = position - vec2(base);
		const float linear = deviceDepth > 1e-6 ? LinearizeDeviceDepth(deviceDepth) : 1.0e6;
		vec4 sum = vec4(0.0);
		float total = 0.0;
		for (int i = 0; i < 4; i++)
		{
			const ivec2 offset = ivec2(i & 1, i >> 1);
			const ivec2 texel = clamp(base + offset, ivec2(0), farSize - 1);
			const float sampleDevice = texelFetch(u_FogDepth, min(texel * 2 + 1, textureSize(u_FogDepth, 0) - 1), 0).r;
			const float sampleDepth = sampleDevice > 1e-6 ? LinearizeDeviceDepth(sampleDevice) : 1.0e6;
			const vec2 bilinear = mix(1.0 - f, f, vec2(offset));
			const float weight = max(bilinear.x * bilinear.y, 1e-3) * exp(-abs(sampleDepth - linear) / linear * 20.0) + 1e-8;
			sum += texelFetch(u_FogFar, texel, 0) * weight;
			total += weight;
		}
		const vec4 far = sum / total;
		fog.rgb += fog.a * far.rgb;
		fog.a *= far.a;
	}

	// The rainbow is as strong as the fog in front of the pixel is thick.
	if (u_Fog.Counts.w > 0.0 && u_Scene.DirectionalLights.Multiplier > 0.0)
		fog.rgb += u_Fog.Counts.w * (1.0 - fog.a) * u_Scene.DirectionalLights.Radiance * u_Scene.DirectionalLights.Multiplier
			* FogRainbow(normalize(mat3(u_Camera.InverseViewMatrix) * unit), u_Scene.DirectionalLights.Direction);

	vec4 scene = texelFetch(u_FogScene, pixel, 0);
	scene.rgb = scene.rgb * fog.a + fog.rgb;
	imageStore(o_FogResult, pixel, scene);
}

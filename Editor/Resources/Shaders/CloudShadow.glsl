#version 460 core
#pragma stage : comp
#extension GL_EXT_samplerless_texture_functions : require

// How much sunlight reaches each opaque surface through the clouds. Deferred lighting multiplies the sun by it.

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#include <Buffers.glslh>
#include <CloudSunlight.glslh>
#include <CloudLayer.glslh>

layout(set = 1, binding = 245) uniform texture2D u_CloudSceneDepth;
layout(r8, set = 1, binding = 254) uniform writeonly image2D o_CloudShadow;

void main()
{
	const ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	const ivec2 size = imageSize(o_CloudShadow);
	if (any(greaterThanEqual(pixel, size)))
		return;

	float transmittance = 1.0;
	const float deviceDepth = texelFetch(u_CloudSceneDepth, pixel, 0).r;
	if (deviceDepth > 0.0 && u_Scene.DirectionalLights.Multiplier > 0.0) // reverse Z: the sky is 0
	{
		const vec2 uv = (vec2(pixel) + 0.5) / vec2(size);
		const vec4 viewPoint = u_Camera.InverseProjectionMatrix * vec4(2.0 * uv.x - 1.0, 1.0 - 2.0 * uv.y, deviceDepth, 1.0);
		const vec3 world = (u_Camera.InverseViewMatrix * vec4(viewPoint.xyz / viewPoint.w, 1.0)).xyz;
		const vec3 sun = u_Scene.DirectionalLights.Direction;
		float depth = CloudSunOpticalDepth(world, sun);
		for (uint i = 0u; i < min(u_CloudLayers.Count.x, 3u); i++)
		{
			const GPUCloudLayer layer = u_CloudLayers.Layers[i];
			float entry, exit;
			if (CloudShellInterval(world, sun, layer.Shape.x, layer.Shape.x + layer.Shape.y, 60000.0, entry, exit))
				depth += CloudLayerSunDepth(i, world + sun * entry, sun);
		}
		transmittance = exp(-depth);
	}
	imageStore(o_CloudShadow, pixel, vec4(transmittance));
}

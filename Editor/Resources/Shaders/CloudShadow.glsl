#version 460 core
#pragma stage : comp
#extension GL_EXT_samplerless_texture_functions : require

// How much sunlight reaches each opaque surface through the clouds. r: the direct beam; deferred lighting
// multiplies the sun by it. g: all sunlight through the cloud, the beam plus what the cloud scatters downward.

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#include <Buffers.glslh>
#include <CloudSunShadow.glslh>

layout(set = 1, binding = 245) uniform texture2D u_CloudSceneDepth;
layout(rg8, set = 1, binding = 254) uniform writeonly image2D o_CloudShadow;

// Total (direct plus diffuse) transmittance of a plane-parallel, non-absorbing cloud layer over black ground:
// the Eddington two-stream solution, Meador & Weaver (1980), J. Atmos. Sci. 37. sunHeight is the cosine of the
// sun's zenith angle; direct is the beam's transmittance along the slant path, exp(-tau / sunHeight).
float CloudTotalTransmittance(float direct, float sunHeight)
{
	const float g = 0.85; // scattering asymmetry of water droplets (Hansen & Travis 1974)
	const float tau = -log(max(direct, 1.0e-30)) * sunHeight; // vertical optical depth
	const float total = (2.0 + 3.0 * sunHeight + (2.0 - 3.0 * sunHeight) * direct) / (4.0 + 3.0 * (1.0 - g) * tau);
	return clamp(total, direct, 1.0);
}

void main()
{
	const ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	const ivec2 size = imageSize(o_CloudShadow);
	if (any(greaterThanEqual(pixel, size)))
		return;

	float transmittance = 1.0;
	float total = 1.0;
	const float deviceDepth = texelFetch(u_CloudSceneDepth, pixel, 0).r;
	if (deviceDepth > 0.0 && u_Scene.DirectionalLights.Multiplier > 0.0) // reverse Z: the sky is 0
	{
		const vec2 uv = (vec2(pixel) + 0.5) / vec2(size);
		const vec4 viewPoint = u_Camera.InverseProjectionMatrix * vec4(2.0 * uv.x - 1.0, 1.0 - 2.0 * uv.y, deviceDepth, 1.0);
		const vec3 world = (u_Camera.InverseViewMatrix * vec4(viewPoint.xyz / viewPoint.w, 1.0)).xyz;
		transmittance = CloudSunTransmittance(world, u_Scene.DirectionalLights.Direction);
		const float sunHeight = u_Scene.DirectionalLights.Direction.y;
		total = sunHeight > 0.0 ? CloudTotalTransmittance(transmittance, sunHeight) : transmittance;
	}
	imageStore(o_CloudShadow, pixel, vec4(transmittance, total, 0.0, 0.0));
}

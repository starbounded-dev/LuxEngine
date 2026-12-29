#version 460 core
#pragma stage : comp
#extension GL_EXT_samplerless_texture_functions : require

// Depth-aware upsample of the quarter-resolution march, then scene * transmittance + radiance. The weights
// never use alpha: that bled dark texels in the old SSR upscale.

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

const float CloudHazeDistance = 45000.0; // metres; matches the sky clouds in VolumetricClouds.glsl

#include <Buffers.glslh>
#include <Common.glslh>
#include <Samplers.glslh>

layout(set = 1, binding = 0) uniform textureCube u_EnvRadianceTex;
layout(set = 1, binding = 245) uniform texture2D u_CloudSceneDepth;
layout(set = 1, binding = 248) uniform texture2D u_CloudColor;
layout(set = 1, binding = 249) uniform texture2D u_CloudSceneColor;
layout(rgba16f, set = 1, binding = 250) uniform writeonly image2D o_CloudComposite;

layout(push_constant) uniform CloudCompositeSettings
{
	uvec4 View; // debug view (Lux::CloudDebugView), depth downscale, aerial perspective on
} u_Composite;

float ViewDepth(ivec2 pixel)
{
	const float deviceDepth = texelFetch(u_CloudSceneDepth, pixel, 0).r;
	if (deviceDepth <= 0.0) // reverse Z: the sky is 0
		return 1.0e9;
	const vec4 p = u_Camera.InverseProjectionMatrix * vec4(0.0, 0.0, deviceDepth, 1.0);
	return -p.z / p.w;
}

void main()
{
	const ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	const ivec2 size = imageSize(o_CloudComposite);
	if (any(greaterThanEqual(pixel, size)))
		return;

	const ivec2 lowSize = textureSize(u_CloudColor, 0);
	const ivec2 depthSize = textureSize(u_CloudSceneDepth, 0);
	const int downscale = int(u_Composite.View.y);
	const float depth = ViewDepth(pixel);

	const vec2 lowPosition = (vec2(pixel) - float(downscale / 2)) / float(downscale);
	const ivec2 base = ivec2(floor(lowPosition));
	const vec2 f = lowPosition - vec2(base);

	vec4 sum = vec4(0.0);
	float total = 0.0;
	for (int i = 0; i < 4; i++)
	{
		const ivec2 offset = ivec2(i & 1, i >> 1);
		const ivec2 texel = clamp(base + offset, ivec2(0), lowSize - 1);
		const float sampleDepth = ViewDepth(min(texel * downscale + downscale / 2, depthSize - 1));
		const vec2 bilinear = mix(1.0 - f, f, vec2(offset));
		const float relative = abs(sampleDepth - depth) / max(depth, 0.001);
		const float weight = max(bilinear.x * bilinear.y, 1.0e-3) * exp(-relative * 20.0) + 1.0e-8;
		sum += texelFetch(u_CloudColor, texel, 0) * weight;
		total += weight;
	}
	const vec4 cloud = sum / total;
	vec4 scene = texelFetch(u_CloudSceneColor, pixel, 0);
	if (u_Composite.View.z != 0u && depth < 1.0e8)
	{
		// Aerial perspective: distant surfaces fade into the sky behind them, as the sky clouds do.
		const vec2 uv = (vec2(pixel) + 0.5) / vec2(size);
		const vec4 nearPoint = u_Camera.InverseProjectionMatrix * vec4(2.0 * uv.x - 1.0, 1.0 - 2.0 * uv.y, 1.0, 1.0);
		const vec3 view = nearPoint.xyz / nearPoint.w;
		const float distance = depth * length(view) / max(-view.z, 1.0e-4);
		const vec3 direction = normalize(mat3(u_Camera.InverseViewMatrix) * view);
		const vec3 lookup = RotateVectorAboutY(u_Scene.EnvironmentMapRotation, vec3(direction.x, max(direction.y, 0.02), direction.z));
		const vec3 sky = textureLod(samplerCube(u_EnvRadianceTex, r_LinearSampler), lookup, 0.0).rgb * u_Scene.EnvironmentMapIntensity;
		scene.rgb = mix(scene.rgb, sky, 1.0 - exp(-distance / CloudHazeDistance));
	}
	imageStore(o_CloudComposite, pixel, vec4(scene.rgb * cloud.a + cloud.rgb, scene.a));
}

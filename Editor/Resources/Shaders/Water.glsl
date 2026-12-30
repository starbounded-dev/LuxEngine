#version 460 core
#pragma stage : comp
#extension GL_EXT_samplerless_texture_functions : require

// Water over the opaque scene, before clouds and fog.

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#include <Buffers.glslh>
#include <Samplers.glslh>
#include <EnvironmentMapping.glslh>
#include <CloudSkyMap.glslh>
#include <VolumetricFog.glslh>
#include <FogReflection.glslh>
#include <Water.glslh>

layout(set = 1, binding = 0) uniform textureCube u_EnvRadianceTex;
layout(set = 1, binding = 2) uniform texture2DArray u_ShadowMapTexture;
layout(set = 3, binding = 8) uniform sampler r_ShadowSampler;
layout(set = 1, binding = 330) uniform texture2D u_WaterScene;
layout(set = 1, binding = 331) uniform texture2D u_WaterDepth;
layout(rgba16f, set = 1, binding = 332) uniform writeonly image2D o_WaterResult;

float SunVisibility(vec3 world, float depth)
{
	if (depth > u_RendererData.MaxShadowDistance)
		return 1.0;
	uint cascade = 0u;
	for (uint i = 0u; i < 3u; i++)
		if (-depth < u_RendererData.CascadeSplits[i])
			cascade = i + 1u;
	cascade = min(cascade, clamp(u_RendererData.ActiveShadowCascadeCount, 1u, 4u) - 1u);
	const vec4 clip = u_DirShadow.DirLightMatrices[cascade] * vec4(world, 1.0);
	const vec3 p = clip.xyz / clip.w;
	const vec2 uv = vec2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);
	if (p.z < 0.0 || p.z > 1.0 || any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))))
		return 1.0;
	const float bias = u_RendererData.ShadowCascadeTexelSize[cascade] / u_RendererData.ShadowCascadeDepthRange[cascade];
	return texture(sampler2DArrayShadow(u_ShadowMapTexture, r_ShadowSampler), vec4(uv, float(cascade), p.z - bias));
}

// Five sine waves; returns height and its slope along x and z. Waves shorter than a few pixels fade out.
vec3 Waves(vec2 xz, GPUWater water, float footprint)
{
	vec3 result = vec3(0.0);
	float amplitude = water.Extent.z * 0.5, wavelength = water.Extent.w;
	float angle = 0.3;
	for (int i = 0; i < 5; i++)
	{
		const float k = 6.2831853 / wavelength;
		const vec2 d = vec2(cos(angle), sin(angle));
		const float phase = dot(d, xz) * k + u_RendererData.Time * sqrt(9.81 * k) * water.Params.x;
		const float fade = 1.0 - smoothstep(0.1, 0.5, footprint / wavelength);
		result += fade * amplitude * vec3(sin(phase), cos(phase) * k * d);
		amplitude *= 0.55;
		wavelength *= 0.57;
		angle += 2.4; // golden angle: the directions never line up
	}
	return result;
}

vec2 ToScreen(vec3 world, out float depth)
{
	const vec4 clip = u_Camera.ViewProjectionMatrix * vec4(world, 1.0);
	depth = clip.w;
	return vec2(clip.x, -clip.y) / max(clip.w, 1e-4) * 0.5 + 0.5;
}

float SceneDistance(vec2 uv, float stretch)
{
	const float device = textureLod(sampler2D(u_WaterDepth, r_PointSampler), uv, 0.0).r;
	return device > 1e-6 ? LinearizeDeviceDepth(device) * stretch : 1.0e7;
}

void main()
{
	const ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	const ivec2 size = imageSize(o_WaterResult);
	if (any(greaterThanEqual(pixel, size)))
		return;

	vec4 scene = texelFetch(u_WaterScene, pixel, 0);
	const vec2 uv = (vec2(pixel) + 0.5) / vec2(size);
	const vec3 unit = FogViewPosition(uv, 1.0);
	const float stretch = length(unit);
	const vec3 origin = u_Camera.InverseViewMatrix[3].xyz;
	const vec3 direction = normalize(mat3(u_Camera.InverseViewMatrix) * unit);
	const float behind = SceneDistance(uv, stretch);

	int body;
	float t = WaterHit(origin, direction, behind, body);
	if (body < 0)
	{
		imageStore(o_WaterResult, pixel, scene);
		return;
	}
	const GPUWater water = u_Water.Bodies[body];
	const float pixelSize = 2.0 * t / (abs(u_Camera.ProjectionMatrix[1][1]) * float(size.y));
	const float footprint = pixelSize / max(-direction.y, 0.05);
	// Meet the wavy surface rather than the flat one.
	for (int i = 0; i < 3; i++)
		t += (water.Center.y + Waves((origin + direction * t).xz, water, footprint).x - (origin.y + direction.y * t)) / min(direction.y, -0.1);
	const vec3 surface = origin + direction * t;
	const vec3 wave = Waves(surface.xz, water, footprint);
	const vec3 normal = normalize(vec3(-wave.y, 1.0, -wave.z));
	const float vertical = max(behind - t, 0.0) * -direction.y; // water under this point of the surface, along the view

	const vec3 sunColour = u_Scene.DirectionalLights.Radiance * u_Scene.DirectionalLights.Multiplier;
	const vec3 sun = u_Scene.DirectionalLights.Direction;
	const float viewDepth = t / stretch;
	const float sunSeen = u_Scene.DirectionalLights.Multiplier > 0.0 ? SunVisibility(surface, viewDepth) : 0.0;
	const vec3 ambient = textureLod(samplerCube(u_EnvRadianceTex, r_LinearSampler), vec3(0.0, 1.0, 0.0), 16.0).rgb * u_Scene.EnvironmentMapIntensity;
	const vec3 irradiance = ambient + sunColour * max(sun.y, 0.0) * sunSeen / 3.14159265;

	// Refraction: what is behind, shifted by the waves, fading into the water's own colour with the distance through it.
	vec2 bent = uv + normal.xz * 0.04 * clamp(vertical, 0.0, 1.0);
	float through = SceneDistance(bent, stretch);
	if (through < t) // the shifted sample is in front of the water: keep the straight one
	{
		bent = uv;
		through = behind;
	}
	const vec3 bed = textureLod(sampler2D(u_WaterScene, r_LinearSampler), bent, 0.0).rgb;
	const vec3 absorb = (vec3(1.5) - water.Colour.rgb) / max(water.Colour.w, 0.01);
	const vec3 transmittance = exp(-absorb * max(through - t, 0.0));
	vec3 colour = bed * transmittance + water.Colour.rgb * irradiance * (1.0 - transmittance);

	// Reflection: march the depth buffer, the sky where nothing is hit.
	vec3 mirrored = reflect(direction, normal);
	mirrored.y = max(mirrored.y, 0.02);
	mirrored = normalize(mirrored);
	const float roughness = clamp(water.Params.y, 0.0, 1.0);
	vec3 sky = textureLod(samplerCube(u_EnvRadianceTex, r_LinearSampler), RotateVectorAboutY(u_Scene.EnvironmentMapRotation, mirrored), roughness * 6.0).rgb
		* u_Scene.EnvironmentMapIntensity;
	const vec4 cloud = CloudSkyLookup(r_LinearSampler, mirrored);
	sky = mix(sky, sky * cloud.a + cloud.rgb, CloudSkyRoughnessWeight(roughness));
	vec3 reflection = FogReflectedSky(sky, surface, mirrored, roughness, u_EnvRadianceTex, r_LinearSampler);
	float travelled = 0.0;
	float stepLength = 0.25;
	for (int i = 0; i < 40; i++, stepLength *= 1.13)
	{
		travelled += stepLength;
		float rayDepth;
		const vec2 at = ToScreen(surface + mirrored * travelled, rayDepth);
		if (rayDepth <= 0.0 || any(lessThan(at, vec2(0.0))) || any(greaterThan(at, vec2(1.0))))
			break;
		const float device = textureLod(sampler2D(u_WaterDepth, r_PointSampler), at, 0.0).r;
		if (device <= 1e-6)
			continue;
		const float sceneDepth = LinearizeDeviceDepth(device);
		if (rayDepth > sceneDepth && rayDepth - sceneDepth < stepLength * 2.0 + 0.5)
		{
			const vec2 edge = smoothstep(vec2(0.0), vec2(0.08), min(at, 1.0 - at));
			reflection = mix(reflection, textureLod(sampler2D(u_WaterScene, r_LinearSampler), at, 0.0).rgb, edge.x * edge.y);
			break;
		}
	}

	const float NdotV = clamp(dot(normal, -direction), 0.0, 1.0);
	const float fresnel = 0.02 + 0.98 * pow(1.0 - NdotV, 5.0);
	colour = mix(colour, reflection, fresnel);

	// The sun's glint.
	const vec3 halfway = normalize(sun - direction);
	const float alpha = max(roughness * roughness, 0.008);
	const float NdotH = max(dot(normal, halfway), 0.0);
	const float denom = NdotH * NdotH * (alpha * alpha - 1.0) + 1.0;
	const float distribution = alpha * alpha / (3.14159265 * denom * denom);
	colour += sunColour * sunSeen * min(distribution * fresnel * 0.25 / max(NdotV, 0.1), 40.0) * step(0.0, sun.y);

	// Foam along the shore, then a soft edge where the water runs out.
	if (water.Params.z > 0.0)
	{
		const vec2 p = surface.xz * 3.0 + u_RendererData.Time * 0.4 * water.Params.x;
		const float speckle = 0.5 + 0.25 * (sin(p.x + sin(p.y * 1.7)) + sin(p.y * 1.3 + sin(p.x * 2.1)));
		const float foam = (1.0 - smoothstep(0.0, water.Params.z, vertical)) * smoothstep(0.3, 0.8, speckle);
		colour = mix(colour, irradiance * 0.8, foam);
	}
	scene.rgb = mix(scene.rgb, colour, smoothstep(0.0, 0.08, vertical));
	imageStore(o_WaterResult, pixel, scene);
}

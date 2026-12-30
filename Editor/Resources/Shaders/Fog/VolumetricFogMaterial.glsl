#version 460 core
#pragma stage : comp
#extension GL_EXT_samplerless_texture_functions : require

// Volumetric fog, step 1: what is in each froxel (scattering, extinction, phase) and how much of the sun reaches it.
// Both are jittered in depth and blended with last frame's, reprojected.

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#include <Buffers.glslh>
#include <Samplers.glslh>
#include <VolumetricFog.glslh>
#include <VolumetricFogMedium.glslh>

layout(set = 1, binding = 2) uniform texture2DArray u_ShadowMapTexture;
layout(set = 3, binding = 8) uniform sampler r_ShadowSampler;

layout(rgba16f, set = 1, binding = 301) uniform writeonly image3D o_FogMaterialA; // rgb scattering, a extinction
layout(rgba16f, set = 1, binding = 302) uniform writeonly image3D o_FogMaterialB; // g, emissive, ambient, unused
layout(r16f, set = 1, binding = 303) uniform writeonly image3D o_FogShadow;
layout(set = 1, binding = 304) uniform texture3D u_FogMaterialHistory;
layout(set = 1, binding = 305) uniform texture3D u_FogShadowHistory;

struct GPUFogVolume // mirrors Lux::GPUFogVolume
{
	mat4 WorldToVolume;
	vec4 Scattering;
	vec4 Medium;
	vec4 Shape; // shape, blend, softness, noise strength
	vec4 Wind;  // xyz metres per second, w noise scale
};
layout(std430, set = 1, binding = 319) readonly buffer FogVolumeBuffer { GPUFogVolume Volumes[]; } s_FogVolumes;

float Hash(vec3 p)
{
	p = fract(p * 0.3183099 + 0.1);
	p *= 17.0;
	return fract(p.x * p.y * p.z * (p.x + p.y + p.z));
}

float ValueNoise(vec3 p)
{
	const vec3 i = floor(p);
	vec3 f = fract(p);
	f = f * f * (3.0 - 2.0 * f);
	return mix(mix(mix(Hash(i), Hash(i + vec3(1, 0, 0)), f.x), mix(Hash(i + vec3(0, 1, 0)), Hash(i + vec3(1, 1, 0)), f.x), f.y),
		mix(mix(Hash(i + vec3(0, 0, 1)), Hash(i + vec3(1, 0, 1)), f.x), mix(Hash(i + vec3(0, 1, 1)), Hash(i + vec3(1, 1, 1)), f.x), f.y), f.z);
}

// Two octaves drifting with the wind, as a density factor around 1.
float FogNoise(vec3 world, vec3 wind, float scale, float strength)
{
	if (strength <= 0.0)
		return 1.0;
	const vec3 p = (world - wind * u_RendererData.Time) / scale;
	const float n = (ValueNoise(p) * 2.0 + ValueNoise(p * 2.03 + 7.1)) / 3.0;
	return mix(1.0, smoothstep(0.25, 0.75, n) * 2.0, strength);
}

float SunVisibility(vec3 world, float depth)
{
	if (u_Fog.Grid.z == 0.0 || u_Scene.DirectionalLights.Multiplier <= 0.0 || depth > u_RendererData.MaxShadowDistance)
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

void main()
{
	const uvec3 cell = gl_GlobalInvocationID;
	if (any(greaterThanEqual(cell, FOG_GRID)))
		return;

	const float offset = u_Fog.Grid.y;
	const vec3 world = FroxelWorldPosition(cell, offset);
	const float depth = FogSliceDepth((float(cell.z) + offset) / float(FOG_GRID.z));

	float extinction = 0.0;
	if (length(world - u_Camera.InverseViewMatrix[3].xyz) >= u_Fog.FarRange.y)
		extinction = FogHeightDensity(world.y) * FogNoise(world, u_Fog.Noise.xyz, u_Fog.Noise.w, u_Fog.Counts.x) + FogMapDensity(world);
	vec4 materialA = vec4(u_Fog.Albedo.rgb * extinction, extinction);
	vec4 materialB = vec4(u_Fog.Albedo.w, 1.0, 1.0, 0.0);
	// How far the noise in this froxel moved since last frame, for the reprojection.
	vec3 motion = u_Fog.Counts.x > 0.0 ? u_Fog.Noise.xyz * u_Fog.Counts.z : vec3(0.0);

	for (uint i = 0u; i < uint(u_Fog.Counts.y); i++) // additive volumes first
	{
		const GPUFogVolume volume = s_FogVolumes.Volumes[i];
		const vec3 local = (volume.WorldToVolume * vec4(world, 1.0)).xyz;
		const vec3 a = abs(local);
		const float radius = 2.0 * (volume.Shape.x == 0.0 ? max(a.x, max(a.y, a.z)) : length(local));
		const float weight = clamp((1.0 - radius) / volume.Shape.z, 0.0, 1.0);
		if (weight <= 0.0)
			continue;
		const float density = FogNoise(world, volume.Wind.xyz, volume.Wind.w, volume.Shape.w);
		const vec4 volumeA = volume.Scattering * density;
		if (volume.Shape.y == 0.0)
		{
			const vec4 added = volumeA * weight;
			materialB = mix(materialB, volume.Medium, added.a / max(materialA.a + added.a, 1e-6));
			materialA += added;
			motion = mix(motion, volume.Wind.xyz * u_Fog.Counts.z, added.a / max(materialA.a, 1e-6));
		}
		else
		{
			materialA = mix(materialA, volumeA, weight);
			materialB = mix(materialB, volume.Medium, weight);
			// An interior must not drag in the history of the fog outside.
			motion = mix(motion, volume.Wind.xyz * u_Fog.Counts.z * volume.Shape.w, weight);
		}
	}

	float shadow = SunVisibility(world, depth) * FogSunMapVisibility(world);

	if (u_Fog.Emissive.w > 0.0)
	{
		// Where this froxel's centre was on screen and in depth last frame.
		const vec4 previous = u_Camera.PreviousViewProjectionMatrix * vec4(FroxelWorldPosition(cell, 0.5) - motion, 1.0);
		if (previous.w > 0.0)
		{
			const vec3 uvw = vec3(previous.x / previous.w * 0.5 + 0.5, 0.5 - previous.y / previous.w * 0.5, FogDepthSlice(previous.w));
			if (all(greaterThanEqual(uvw, vec3(0.0))) && all(lessThanEqual(uvw, vec3(1.0))))
			{
				materialA = mix(materialA, textureLod(sampler3D(u_FogMaterialHistory, r_LinearSampler), uvw, 0.0), u_Fog.Emissive.w);
				shadow = mix(shadow, textureLod(sampler3D(u_FogShadowHistory, r_LinearSampler), uvw, 0.0).r, u_Fog.Emissive.w);
			}
		}
	}

	imageStore(o_FogMaterialA, ivec3(cell), materialA);
	imageStore(o_FogMaterialB, ivec3(cell), materialB);
	imageStore(o_FogShadow, ivec3(cell), vec4(shadow));
}

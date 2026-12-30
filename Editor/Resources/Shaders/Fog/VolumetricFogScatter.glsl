#version 460 core
#pragma stage : comp
#extension GL_EXT_samplerless_texture_functions : require

// Volumetric fog, step 2: the light each froxel scatters towards the camera, from the sun, the sky and the
// clustered point and spot lights. No temporal blend here: it would trail behind moving lights.

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#include <Buffers.glslh>
#include <Samplers.glslh>
#include <Common.glslh>
#include <Cluster.glslh>
#include <PBR.glslh>
#include <VolumetricFog.glslh>
#include <FogSkyOcclusion.glslh>

layout(set = 1, binding = 1) uniform textureCube u_EnvIrradianceTex;
layout(set = 1, binding = 3) uniform texture2D u_SpotShadowTexture;
layout(set = 3, binding = 8) uniform sampler r_ShadowSampler;

layout(std430, set = 1, binding = 22) readonly buffer PointLightGridBuffer { uvec2 Grid[]; } s_PointLightGrid;
layout(std430, set = 1, binding = 23) readonly buffer SpotLightGridBuffer { uvec2 Grid[]; } s_SpotLightGrid;
layout(std430, set = 1, binding = 24) readonly buffer PointLightIndexListBuffer { uint Indices[]; } s_PointLightIndexList;
layout(std430, set = 1, binding = 25) readonly buffer SpotLightIndexListBuffer { uint Indices[]; } s_SpotLightIndexList;

layout(set = 1, binding = 306) uniform texture3D u_FogMaterialA;
layout(set = 1, binding = 307) uniform texture3D u_FogMaterialB;
layout(set = 1, binding = 308) uniform texture3D u_FogShadow;
layout(rgba16f, set = 1, binding = 309) uniform writeonly image3D o_FogScatter; // rgb radiance per metre, a extinction

// One hardware 2x2 comparison in the shared local-light atlas.
float AtlasVisibility(uint tile, vec3 world, vec2 atlasOffset, float atlasScale)
{
	const vec4 clip = u_SpotLightMatrices.Mats[tile] * vec4(world, 1.0);
	if (clip.w <= 0.0)
		return 1.0;
	const vec3 p = clip.xyz / clip.w;
	const vec2 uv = vec2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);
	if (p.z < 0.0 || p.z > 1.0 || any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))))
		return 1.0;
	return textureLod(sampler2DShadow(u_SpotShadowTexture, r_ShadowSampler), vec3(uv * atlasScale + atlasOffset, p.z - 0.0005), 0.0);
}

vec3 LocalLights(vec3 world, vec2 uv, float depth, vec3 view, float g, float extinction)
{
	const uvec2 xy = uvec2(min(uv * vec2(CLUSTER_GRID_X, CLUSTER_GRID_Y), vec2(CLUSTER_GRID_X - 1, CLUSTER_GRID_Y - 1)));
	const uint cluster = ClusterFlatten(uvec3(xy, ClusterZSlice(depth, u_RendererData.ClusterZParams.x, u_RendererData.ClusterZParams.y)));
	vec3 sum = vec3(0.0);

	const uvec2 points = s_PointLightGrid.Grid[cluster];
	for (uint i = 0u; i < points.y; i++)
	{
		const PointLight light = u_PointLights.Lights[s_PointLightIndexList.Indices[points.x + i]];
		const vec3 toLight = light.Position - world;
		const float distanceSq = dot(toLight, toLight);
		float attenuation = LuxPunctualLightAttenuation(distanceSq, light.Radius);
		if (attenuation <= 0.0)
			continue;
		if ((light.ShadowFlags & POINT_LIGHT_SHADOW_CASTS) != 0u)
		{
			const vec3 fromLight = -toLight;
			const vec3 a = abs(fromLight);
			const uint face = (a.x >= a.y && a.x >= a.z) ? (fromLight.x >= 0.0 ? 0u : 1u)
				: a.y >= a.z ? (fromLight.y >= 0.0 ? 2u : 3u) : (fromLight.z >= 0.0 ? 4u : 5u);
			const uint tile = light.ShadowIndex + face;
			if (tile < SHADOW_ATLAS_MAX_TILES && tile < u_SpotLightMatrices.Count)
			{
				const uint gridSize = uint(round(1.0 / max(light.AtlasScale, 1e-4)));
				attenuation *= AtlasVisibility(tile, world, vec2(tile % gridSize, tile / gridSize) * light.AtlasScale, light.AtlasScale);
			}
		}
		const float cosTheta = dot(view, toLight * inversesqrt(max(distanceSq, 1e-12)));
		sum += light.Radiance * light.Multiplier * attenuation * FogPhase(cosTheta, g, extinction);
	}

	const uvec2 spots = s_SpotLightGrid.Grid[cluster];
	for (uint i = 0u; i < spots.y; i++)
	{
		const SpotLight light = u_SpotLights.Lights[s_SpotLightIndexList.Indices[spots.x + i]];
		const vec3 toLight = light.Position - world;
		const float distanceSq = dot(toLight, toLight);
		const vec3 L = toLight * inversesqrt(max(distanceSq, 1e-12));
		const float cutoff = cos(radians(light.Angle * 0.5));
		const float rim = (1.0 - max(dot(-L, normalize(light.Direction)), cutoff)) / (1.0 - cutoff);
		float attenuation = LuxPunctualLightAttenuation(distanceSq, light.Range) * (1.0 - pow(max(rim, 0.001), light.AngleAttenuation));
		if (attenuation <= 0.0)
			continue;
		if (light.CastsShadows && light.ShadowIndex < SHADOW_ATLAS_MAX_TILES && light.ShadowIndex < u_SpotLightMatrices.Count)
			attenuation *= AtlasVisibility(light.ShadowIndex, world, vec2(light.AtlasOffsetX, light.AtlasOffsetY), light.AtlasScale);
		sum += light.Radiance * light.Multiplier * attenuation * FogPhase(dot(view, L), g, extinction);
	}
	return sum;
}

void main()
{
	const uvec3 cell = gl_GlobalInvocationID;
	if (any(greaterThanEqual(cell, FOG_GRID)))
		return;

	const vec4 materialA = texelFetch(u_FogMaterialA, ivec3(cell), 0);
	const vec4 materialB = texelFetch(u_FogMaterialB, ivec3(cell), 0);
	if (materialA.a <= 0.0)
	{
		imageStore(o_FogScatter, ivec3(cell), vec4(0.0));
		return;
	}

	const vec3 world = FroxelWorldPosition(cell, 0.5);
	const vec3 view = normalize(world - u_Camera.InverseViewMatrix[3].xyz);
	const float g = materialB.x;

	vec3 light = vec3(0.0);
	if (u_Scene.DirectionalLights.Multiplier > 0.0)
		light += u_Scene.DirectionalLights.Radiance * u_Scene.DirectionalLights.Multiplier * u_Fog.Phase.w * texelFetch(u_FogShadow, ivec3(cell), 0).r
			* FogPhase(dot(view, u_Scene.DirectionalLights.Direction), g, materialA.a);

	// The irradiance cube holds the sky's light over PI; above and below average to an isotropic ambient.
	const vec3 sky = 0.5 * (textureLod(samplerCube(u_EnvIrradianceTex, r_LinearSampler), vec3(0.0, 1.0, 0.0), 0.0).rgb
		+ textureLod(samplerCube(u_EnvIrradianceTex, r_LinearSampler), vec3(0.0, -1.0, 0.0), 0.0).rgb);
	light += sky * u_Scene.EnvironmentMapIntensity * u_Fog.Phase.z * materialB.z * FogSkyVisibility(FroxelWorldPosition(cell, 0.5), r_LinearSampler);

	if (u_Fog.Grid.w != 0.0)
	{
		const float depth = FogSliceDepth((float(cell.z) + 0.5) / float(FOG_GRID.z));
		light += LocalLights(world, (vec2(cell.xy) + 0.5) / vec2(FOG_GRID.xy), depth, view, g, materialA.a);
	}

	const vec3 radiance = materialA.rgb * light + u_Fog.Emissive.rgb * materialB.y * materialA.a;
	imageStore(o_FogScatter, ivec3(cell), vec4(radiance, materialA.a));
}

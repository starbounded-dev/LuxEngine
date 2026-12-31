#version 450 core
#pragma stage : vert

layout(location = 0) in vec3 a_Position;
layout(location = 1) in vec2 a_TexCoord;

layout(location = 0) out vec2 v_TexCoord;
layout(location = 1) out vec2 v_ClipPosition;

void main()
{
	v_TexCoord = a_TexCoord;
	v_ClipPosition = a_Position.xy;
	gl_Position = vec4(a_Position.xy, 0.0, 1.0);
}

#version 450 core

#extension GL_EXT_nonuniform_qualifier : enable

#pragma stage : frag

#include <Buffers.glslh>
#include <MaterialScene.glslh>
#include <PBR.glslh>
#include <Lighting.glslh>
#include <ShadowMapping.glslh>
#include <LuxGBuffer.glslh>
#include <MaterialLobes.glslh>
#include <ReflectionProbeLighting.glslh>
#include <CloudSkyMap.glslh>
#include <VolumetricFog.glslh>
#include <FogSkyOcclusion.glslh>
#include <FogReflection.glslh>

layout(location = 0) in vec2 v_TexCoord;
layout(location = 1) in vec2 v_ClipPosition;
layout(location = 0) out vec4 o_Color;

layout(set = 1, binding = 0) uniform textureCube u_EnvRadianceTex;
layout(set = 1, binding = 1) uniform textureCube u_EnvIrradianceTex;
layout(set = 1, binding = 2) uniform texture2DArray u_ShadowMapTexture;
layout(set = 1, binding = 3) uniform texture2D u_SpotShadowTexture;
layout(set = 1, binding = 12) uniform texture2D u_GBufferBaseColor;
layout(set = 1, binding = 13) uniform texture2D u_GBufferNormal;
layout(set = 1, binding = 14) uniform texture2D u_GBufferMetalRoughAO;
layout(set = 1, binding = 15) uniform utexture2D u_GBufferMaterialObjectID;
// Resolved GTAO (the AO Composite pass), or white when GTAO is off.
layout(set = 1, binding = 16) uniform texture2D u_AmbientOcclusion;
layout(set = 1, binding = 17) uniform texture2D u_DepthTexture;
// The ray-traced directional shadow mask (r: visibility), white while RTShadows is off.
layout(set = 1, binding = 18) uniform texture2D u_RTShadowMask;
layout(set = 1, binding = 253) uniform texture2D u_CloudShadowMask; // CloudShadow.glsl; white with no cloud

layout(set = 3, binding = 5) uniform texture2D u_BRDFLUTTexture;

// Directional shadow normal-offset bias, in shadow-map texels along the surface normal.
const float DIR_SHADOW_NORMAL_BIAS_TEXELS = 1.5;
const float DIR_SHADOW_MIN_NORMAL_BIAS = 0.2;

bool ReconstructPositionFromDepth(float deviceDepth, out vec3 worldPosition, out vec3 viewPosition)
{
	vec4 world = u_Camera.InverseViewProjectionMatrix * vec4(v_ClipPosition, deviceDepth, 1.0);
	if (abs(world.w) <= 0.000001)
		return false;

	worldPosition = world.xyz / world.w;
	viewPosition = (u_Camera.ViewMatrix * vec4(worldPosition, 1.0)).xyz;
	return true;
}

// Set for pixels whose sky light comes from somewhere with visibility: ray-traced GI or a lightmap.
bool g_AmbientDiffuseReplaced = false;

vec3 IBL(vec3 F0, vec3 Lr, float ao)
{
	return LuxEvaluateImageBasedLighting(
		u_EnvRadianceTex,
		u_EnvIrradianceTex,
		u_BRDFLUTTexture,
		m_Params.Normal,
		Lr,
		// Ray-traced GI and lightmaps hold the sky light already, with visibility: the unoccluded ambient diffuse would add it again.
		g_AmbientDiffuseReplaced ? vec3(0.0) : m_Params.Albedo,
		m_Params.Roughness,
		m_Params.Metalness,
		m_Params.NdotV,
		F0,
		u_Scene.EnvironmentMapRotation,
		ao);
}

// `normal` is the side of the surface the receiver bias offsets toward: the shading normal for
// reflected light, the back face for transmitted light.
float CloudShadow()
{
	return texture(sampler2D(u_CloudShadowMask, r_PointSampler), v_TexCoord).r;
}

vec3 CalculateDirectionalShadow(vec3 worldPosition, vec3 viewPosition, vec3 normal)
{
	if (u_Scene.DirectionalLights.Multiplier <= 0.0)
		return vec3(0.0);

	// Ray-traced shadows: the mask was traced for the shading normal (the translucency path passes its flipped one and keeps the cascades).
	const bool frontFace = dot(normal, m_Params.Normal) > 0.999;
	if ((u_RendererData.RTShadows & 1u) != 0u && frontFace)
	{
		vec3 rayTraced = texture(sampler2D(u_RTShadowMask, r_PointSampler), v_TexCoord).rgb;
		return vec3(1.0) - clamp(vec3(u_Scene.DirectionalLights.ShadowAmount) - rayTraced, vec3(0.0), vec3(1.0));
	}

	uint cascadeIndex = 0;
	for (uint i = 0; i < 3; i++)
	{
		if (viewPosition.z < u_RendererData.CascadeSplits[i])
			cascadeIndex = i + 1;
	}

	float shadowDistance = u_RendererData.MaxShadowDistance;
	float transitionDistance = max(u_RendererData.ShadowFade, 0.001);
	float distanceToCamera = length(viewPosition);
	ShadowFade = distanceToCamera - (shadowDistance - transitionDistance);
	ShadowFade = clamp(1.0 - (ShadowFade / transitionDistance), 0.0, 1.0);

	// Normal-offset receiver bias [Valient 2007], sized to each cascade's world-space texel so it
	// hides the depth steps between caster facets without over-biasing the near cascades. It grows at
	// grazing angles but keeps a floor head-on, where faceted meshes still differ from their smooth normal.
	float shadowMapResolution = float(textureSize(sampler2DArray(u_ShadowMapTexture, r_LinearSampler), 0).x);
	float NdotL = max(dot(normal, u_Scene.DirectionalLights.Direction), 0.0);
	float normalBiasTexels = DIR_SHADOW_NORMAL_BIAS_TEXELS * max(1.0 - NdotL, DIR_SHADOW_MIN_NORMAL_BIAS);

	vec4 shadowCoordsClip[4];
	for (int i = 0; i < 4; i++)
	{
		mat4 lightMatrix = u_DirShadow.DirLightMatrices[i];
		float texelWorldSize = 2.0 / max(length(vec3(lightMatrix[0][0], lightMatrix[1][0], lightMatrix[2][0])) * shadowMapResolution, 1e-6);
		vec3 biasedPosition = worldPosition + normal * (texelWorldSize * normalBiasTexels);
		shadowCoordsClip[i] = lightMatrix * vec4(biasedPosition, 1.0);
	}

	vec3 shadowCoords[4];
	shadowCoords[0] = shadowCoordsClip[0].xyz / shadowCoordsClip[0].w;
	shadowCoords[1] = shadowCoordsClip[1].xyz / shadowCoordsClip[1].w;
	shadowCoords[2] = shadowCoordsClip[2].xyz / shadowCoordsClip[2].w;
	shadowCoords[3] = shadowCoordsClip[3].xyz / shadowCoordsClip[3].w;

	float shadowScale;
	if (u_RendererData.CascadeFading)
	{
		float cascadeTransitionFade = u_RendererData.CascadeTransitionFade;
		float c0 = smoothstep(u_RendererData.CascadeSplits[0] + cascadeTransitionFade * 0.5, u_RendererData.CascadeSplits[0] - cascadeTransitionFade * 0.5, viewPosition.z);
		float c1 = smoothstep(u_RendererData.CascadeSplits[1] + cascadeTransitionFade * 0.5, u_RendererData.CascadeSplits[1] - cascadeTransitionFade * 0.5, viewPosition.z);
		float c2 = smoothstep(u_RendererData.CascadeSplits[2] + cascadeTransitionFade * 0.5, u_RendererData.CascadeSplits[2] - cascadeTransitionFade * 0.5, viewPosition.z);

		if (c0 > 0.0 && c0 < 1.0)
		{
			float s0 = u_RendererData.SoftShadows ? PCSS_DirectionalLight(u_ShadowMapTexture, 0, shadowCoords[0], u_RendererData.LightSize) : HardShadows_DirectionalLight(u_ShadowMapTexture, 0, shadowCoords[0]);
			float s1 = u_RendererData.SoftShadows ? PCSS_DirectionalLight(u_ShadowMapTexture, 1, shadowCoords[1], u_RendererData.LightSize) : HardShadows_DirectionalLight(u_ShadowMapTexture, 1, shadowCoords[1]);
			shadowScale = mix(s0, s1, c0);
		}
		else if (c1 > 0.0 && c1 < 1.0)
		{
			float s1 = u_RendererData.SoftShadows ? PCSS_DirectionalLight(u_ShadowMapTexture, 1, shadowCoords[1], u_RendererData.LightSize) : HardShadows_DirectionalLight(u_ShadowMapTexture, 1, shadowCoords[1]);
			float s2 = u_RendererData.SoftShadows ? PCSS_DirectionalLight(u_ShadowMapTexture, 2, shadowCoords[2], u_RendererData.LightSize) : HardShadows_DirectionalLight(u_ShadowMapTexture, 2, shadowCoords[2]);
			shadowScale = mix(s1, s2, c1);
		}
		else if (c2 > 0.0 && c2 < 1.0)
		{
			float s2 = u_RendererData.SoftShadows ? PCSS_DirectionalLight(u_ShadowMapTexture, 2, shadowCoords[2], u_RendererData.LightSize) : HardShadows_DirectionalLight(u_ShadowMapTexture, 2, shadowCoords[2]);
			float s3 = u_RendererData.SoftShadows ? PCSS_DirectionalLight(u_ShadowMapTexture, 3, shadowCoords[3], u_RendererData.LightSize) : HardShadows_DirectionalLight(u_ShadowMapTexture, 3, shadowCoords[3]);
			shadowScale = mix(s2, s3, c2);
		}
		else
		{
			shadowScale = u_RendererData.SoftShadows ? PCSS_DirectionalLight(u_ShadowMapTexture, cascadeIndex, shadowCoords[cascadeIndex], u_RendererData.LightSize) : HardShadows_DirectionalLight(u_ShadowMapTexture, cascadeIndex, shadowCoords[cascadeIndex]);
		}
	}
	else
	{
		shadowScale = u_RendererData.SoftShadows ? PCSS_DirectionalLight(u_ShadowMapTexture, cascadeIndex, shadowCoords[cascadeIndex], u_RendererData.LightSize) : HardShadows_DirectionalLight(u_ShadowMapTexture, cascadeIndex, shadowCoords[cascadeIndex]);
	}

	if ((u_RendererData.RTShadows & 2u) != 0u && frontFace)
		shadowScale = min(shadowScale, texture(sampler2D(u_RTShadowMask, r_PointSampler), v_TexCoord).r);
	return vec3(1.0 - clamp(u_Scene.DirectionalLights.ShadowAmount - shadowScale, 0.0, 1.0));
}

// Grass is too fine and too many for the shadow map: blades and the ground under them also march a short way
// toward the sun through the depth buffer (screen-space shadows, as in Ghost of Tsushima).
float GrassContactShadow(vec3 viewPosition)
{
	const int steps = 12;
	const float reach = 0.5;     // metres
	const float thickness = 0.2; // how deep behind a surface still counts as inside it
	float fade = 1.0 - smoothstep(18.0, 25.0, length(viewPosition));
	if (fade <= 0.0)
		return 1.0;

	vec3 toSun = normalize(mat3(u_Camera.ViewMatrix) * u_Scene.DirectionalLights.Direction);
	// Texture coordinates for a normalized device position, whichever way up the targets are.
	vec2 perClip = vec2(dFdx(v_TexCoord.x) / dFdx(v_ClipPosition.x), dFdy(v_TexCoord.y) / dFdy(v_ClipPosition.y));
	for (int i = 1; i <= steps; i++)
	{
		float along = float(i) / float(steps);
		vec3 point = viewPosition + toSun * reach * along;
		vec4 clip = u_Camera.ProjectionMatrix * vec4(point, 1.0);
		if (clip.w <= 0.0)
			break;
		vec2 ndc = clip.xy / clip.w;
		if (any(greaterThan(abs(ndc), vec2(1.0))))
			break;
		float depth = textureLod(sampler2D(u_DepthTexture, r_PointSampler), v_TexCoord + (ndc - v_ClipPosition) * perClip, 0.0).r;
		if (depth <= 0.000001)
			continue;
		vec4 world = u_Camera.InverseViewProjectionMatrix * vec4(ndc, depth, 1.0);
		float behind = abs(point.z) - abs((u_Camera.ViewMatrix * vec4(world.xyz / world.w, 1.0)).z);
		if (behind > 0.012 && behind < thickness)
			return 1.0 - fade * (1.0 - 0.6 * along) * 0.85;
	}
	return 1.0;
}

// The directional light through a translucent surface. Its shadow is offset toward the light's side,
// the back face: the shading-normal offset points away from the light, so the surface would shadow
// itself.
vec3 CalculateDirLightTransmission(vec3 worldPosition, vec3 viewPosition)
{
	if (u_Scene.DirectionalLights.Multiplier == 0.0)
		return vec3(0.0);

	vec3 Li = u_Scene.DirectionalLights.Direction;
	if (dot(m_Params.Normal, Li) >= 0.0)
		return vec3(0.0);

	vec3 Lradiance = u_Scene.DirectionalLights.Radiance * u_Scene.DirectionalLights.Multiplier;
	return LuxDiffuseTransmissionLobe(m_Params.Normal, Li) * Lradiance *
		DirectionalFogTransmittance(worldPosition, Li) * CloudShadow() * CalculateDirectionalShadow(worldPosition, viewPosition, -m_Params.Normal);
}

vec3 DebugGradient(float value)
{
	float step0 = 0.0;
	float step1 = 1.0;
	float step2 = 3.0;
	float step3 = 6.0;
	float step4 = 10.0;
	vec3 zero = vec3(0.0);
	vec3 white = vec3(1.0);
	vec3 red = vec3(1.0, 0.0, 0.0);
	vec3 blue = vec3(0.0, 0.0, 1.0);
	vec3 green = vec3(0.0, 1.0, 0.0);
	vec3 color = mix(zero, white, smoothstep(step0, step1, value));
	color = mix(color, red, smoothstep(step1, step2, value));
	color = mix(color, blue, smoothstep(step2, step3, value));
	color = mix(color, green, smoothstep(step3, step4, value));
	return color;
}

void main()
{
	float depth = texture(sampler2D(u_DepthTexture, r_PointSampler), v_TexCoord).r;
	if (depth <= 0.000001)
	{
		discard;
	}

	vec3 worldPosition;
	vec3 viewPosition;
	if (!ReconstructPositionFromDepth(depth, worldPosition, viewPosition))
	{
		discard;
	}

	LuxGBufferData gbuffer = DecodeGBuffer(u_GBufferBaseColor, u_GBufferNormal, u_GBufferMetalRoughAO, u_GBufferMaterialObjectID, v_TexCoord);
	vec3 worldNormal = normalize(mat3(u_Camera.InverseViewMatrix) * gbuffer.ViewNormal);

	m_Params.Albedo = gbuffer.BaseColor;
	m_Params.Roughness = max(gbuffer.Roughness, 0.05);
	m_Params.Metalness = clamp(gbuffer.Metalness, 0.0, 1.0);
	m_Params.Normal = worldNormal;
	m_Params.View = GetViewDirection(worldPosition);
	m_Params.NdotV = max(dot(m_Params.Normal, m_Params.View), 0.0);
	g_AmbientDiffuseReplaced = (u_RendererData.RTShadows & 8u) != 0u || gbuffer.Baked;

	vec3 F0 = mix(LuxDielectricF0(gbuffer.Specular), m_Params.Albedo, m_Params.Metalness);

	// Clearcoat, sheen, subsurface and anisotropy, from this pixel's material row. The anisotropic
	// tangent comes back from the base colour's alpha (EncodeGBufferTangent).
	// Mesh particles have no material row (ParticleMesh.glsl writes all ones).
	const bool noMaterial = gbuffer.MaterialID == 0xffffffffu;
	GPUMaterial lobeMaterial = r_GPUMaterials.Materials[noMaterial ? 0u : gbuffer.MaterialID];
	if (noMaterial)
	{
		lobeMaterial.Metadata.x = 0u;
		lobeMaterial.Lobes = vec4(0.0);
		lobeMaterial.Sheen = vec4(0.0);
		lobeMaterial.Subsurface = vec4(0.0);
	}
	vec3 lobeTangent = vec3(0.0);
	if (HasGPUMaterialFlag(lobeMaterial.Metadata.x, GPU_MATERIAL_FLAG_HAS_ANISOTROPY))
		lobeTangent = mat3(u_Camera.InverseViewMatrix) * DecodeGBufferTangent(gbuffer.ViewNormal, gbuffer.Opacity);
	LuxSetupMaterialLobes(lobeMaterial, m_Params.Normal, lobeTangent);

	vec3 Lr = LuxLobeReflection(m_Params.Normal, m_Params.View, m_Params.Roughness);

	// Thin-surface diffuse transmission takes its share t of the diffuse light from reflection (glTF:
	// mix(diffuse_brdf, diffuse_btdf, t)); specular is unchanged. Diffuse reflection is linear in albedo,
	// so scaling the albedo after F0 scales exactly that, for direct light and IBL alike.
	const float diffuseTransmission = clamp(gbuffer.DiffuseTransmission, 0.0, 1.0);
	if (diffuseTransmission > 0.0)
	{
		// Grass and particles have no material row: light through them takes their own colour.
		const vec3 transmissionColor = noMaterial ? m_Params.Albedo : r_GPUMaterials.Materials[gbuffer.MaterialID].Transmission.rgb;
		g_DiffuseTransmission = transmissionColor * diffuseTransmission * (1.0 - m_Params.Metalness);
		m_Params.Albedo *= 1.0 - diffuseTransmission;
	}

	// The shadow taps cost far more than the light: skip them where the sun adds nothing anyway
	// (faces turned away from it, or no sun).
	vec3 directLighting = CalculateDirLights(F0, worldPosition);
	if (any(greaterThan(directLighting, vec3(0.0))))
		directLighting *= CloudShadow() * CalculateDirectionalShadow(worldPosition, viewPosition, m_Params.Normal);
	if (diffuseTransmission > 0.0)
		directLighting += CalculateDirLightTransmission(worldPosition, viewPosition);
	if ((u_RendererData.RTShadows & 16u) != 0u && (noMaterial || HasGPUMaterialFlag(r_GPUMaterials.Materials[gbuffer.MaterialID].Metadata.x, GPU_MATERIAL_FLAG_TERRAIN))
		&& any(greaterThan(directLighting, vec3(0.0))))
		directLighting *= GrassContactShadow(viewPosition);
	directLighting += CalculatePointLightsShadowed(F0, worldPosition, u_SpotShadowTexture);
	directLighting += CalculateSpotLightsShadowed(F0, worldPosition, u_SpotShadowTexture);

	// Material AO and screen-space GTAO occlude the ambient/IBL term only (specular through specular
	// occlusion inside the IBL evaluation). Direct light already has shadow-map visibility.
	float screenSpaceAO = (u_RendererData.RTShadows & 4u) != 0u
		? texture(sampler2D(u_RTShadowMask, r_PointSampler), v_TexCoord).a
		: texture(sampler2D(u_AmbientOcclusion, r_PointSampler), v_TexCoord).r;
	float ambientOcclusion = max(gbuffer.AmbientOcclusion, 0.0) * screenSpaceAO;
	ambientOcclusion *= FogSkyVisibility(worldPosition, r_LinearSampler); // hills hide part of the sky
	vec3 iblLighting = LuxApplyLobesIBL(IBL(F0, Lr, ambientOcclusion), u_EnvRadianceTex, u_EnvIrradianceTex,
		m_Params.Normal, m_Params.View, u_Scene.EnvironmentMapRotation, ambientOcclusion) * u_Scene.EnvironmentMapIntensity;
	// Clouds in the sky's reflection: swap the clear sky along Lr for the clouded one, before the probes.
	const float cloudWeight = CloudSkyRoughnessWeight(m_Params.Roughness);
	const vec4 cloud = CloudSkyLookup(r_LinearSampler, Lr);
	if (cloudWeight > 0.0 && cloud.a < 1.0)
	{
		const float roughness = max(m_Params.Roughness, 0.045);
		const vec3 clearSky = LuxSampleSpecularEnvironment(u_EnvRadianceTex, Lr, roughness, u_Scene.EnvironmentMapRotation) * u_Scene.EnvironmentMapIntensity;
		const vec2 brdf = SampleLinearLOD(u_BRDFLUTTexture, vec2(m_Params.NdotV, roughness), 0.0).rg;
		iblLighting += cloudWeight * LuxSpecularIBLReflectance(F0, roughness, m_Params.NdotV, brdf)
			* LuxSpecularOcclusion(m_Params.NdotV, ambientOcclusion, roughness) * (cloud.rgb - clearSky * (1.0 - cloud.a));
	}
	// Fog in the sky's reflection: swap the sky along Lr, clouds included, for the same sky seen through the fog.
	if (u_Fog.Medium.x > 0.0)
	{
		const float roughness = max(m_Params.Roughness, 0.045);
		vec3 sky = LuxSampleSpecularEnvironment(u_EnvRadianceTex, Lr, roughness, u_Scene.EnvironmentMapRotation) * u_Scene.EnvironmentMapIntensity;
		sky = mix(sky, sky * cloud.a + cloud.rgb, cloudWeight);
		const vec2 brdf = SampleLinearLOD(u_BRDFLUTTexture, vec2(m_Params.NdotV, roughness), 0.0).rg;
		iblLighting += LuxSpecularIBLReflectance(F0, roughness, m_Params.NdotV, brdf)
			* LuxSpecularOcclusion(m_Params.NdotV, ambientOcclusion, roughness)
			* (FogReflectedSky(sky, worldPosition, Lr, roughness, u_EnvRadianceTex, r_LinearSampler) - sky);
	}
	// Ambient light arriving at the back face, from the irradiance about -N.
	if (diffuseTransmission > 0.0 && !gbuffer.Baked)
	{
		vec3 backIrradiance = SampleLinear(u_EnvIrradianceTex, RotateVectorAboutY(u_Scene.EnvironmentMapRotation, -m_Params.Normal)).rgb;
		iblLighting += g_DiffuseTransmission * backIrradiance * ambientOcclusion * u_Scene.EnvironmentMapIntensity;
	}
	iblLighting = LuxApplyReflectionProbes(iblLighting, u_BRDFLUTTexture, worldPosition, m_Params.Normal, m_Params.View, Lr,
		g_AmbientDiffuseReplaced ? vec3(0.0) : m_Params.Albedo, m_Params.Roughness, m_Params.Metalness,
		m_Params.NdotV, F0, ambientOcclusion, diffuseTransmission > 0.0 ? g_DiffuseTransmission : vec3(0.0));
	// Emission is already in scene color (the G-buffer pass writes it); this pass blends additively
	// on top of it, so it outputs lighting only.
	vec3 color = directLighting + iblLighting;

	if (u_RendererData.ShowLightComplexity)
		color = (color * 0.2) + DebugGradient(float(GetPointLightCount() + GetSpotLightCount()));

	o_Color = vec4(color, 1.0);
}

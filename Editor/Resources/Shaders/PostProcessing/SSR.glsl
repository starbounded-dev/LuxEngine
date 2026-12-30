// ---------------------------------------
// -- Hazel Engine SSR shader --
// ---------------------------------------
// - References:
//      AMD's Stochastic screen-space reflections https://gpuopen.com/fidelityfx-sssr/
//      GPU Pro 5 book chapter 4 by Yasin Uludag
//      Will Pearce's blog http://roar11.com/2015/07/screen-space-glossy-reflections/
//      Unreal Engine 4 SSR implimentation 
//      Lukas Hermanns's thesis https://lukas-hermanns.info/download/bachelorthesis_ssct_lhermanns.pdf
#version 430 core
#pragma stage : comp
#include <Common.slh>

#include <Buffers.glslh>
#include <Samplers.glslh>
#include <PBR.glslh>
#include <ReflectionProbes.glslh>
#include <CloudSkyMap.glslh>
#include <VolumetricFog.glslh>
#include <FogReflection.glslh>

// Screen-space reflections replace part of the sky's (environment map's) specular light; they are not added on
// top of the lit image. Where the ray finds a hit, the output is the difference between the light that hit
// brings and the environment light the deferred pass had put there, weighted by how much the hit is trusted.
// The composite adds it, so a miss leaves the pixel exactly as it was.

layout(set = 1, binding = 1, rgba16f) restrict writeonly uniform image2D outColor;
layout(set = 1, binding = 2) uniform texture2D u_InputColor;
layout(set = 1, binding = 3) uniform texture2D u_Normal;
layout(set = 1, binding = 10) uniform texture2D u_HiZBuffer;
layout(set = 1, binding = 11) uniform texture2D u_MetalnessRoughness;
layout(set = 1, binding = 12) uniform texture2D u_VisibilityBuffer;
layout(set = 1, binding = 13) uniform texture2D u_BaseColor;
layout(set = 1, binding = 14) uniform texture2D u_AmbientOcclusion;
layout(set = 1, binding = 15) uniform textureCube u_EnvRadianceTex;
layout(set = 1, binding = 16) uniform texture2D u_BRDFLUTTexture;

layout(push_constant) uniform SSRInfo
{
	vec2 HZBUVFactor;
	vec2 FadeIn;
	float Brightness; // scales the light a hit brings; 1 is physical
	float DepthTolerance;
	float FacingReflectionsFading;
	int MaxSteps;
	uint NumDepthMips;
	float RoughnessDepthTolerance; // The higher the roughness the more we have depth tolerance
	bool HalfRes;
	bool EnableConeTracing;
	uint ResolutionScale;
} u_SSRInfo;

// Surfaces rougher than this keep the environment light alone: their lobe is far wider than a screen-space
// ray can stand for, and a sharp hit there makes rough ground look like a mirror.
const float ROUGHNESS_FADE_START = 0.3;
const float ROUGHNESS_FADE_END = 0.6;

#define INVERTED_DEPTH_RANGE
const float M_PI = 3.14159265359f;
const float FLOAT_MAX = 3.402823466e+38f;
const int BASE_LOD = 0;

///////////////////////////////////////////////////////////////////////////////////////
// Hi-Z cone tracing
///////////////////////////////////////////////////////////////////////////////////////

float IsoscelesTriangleOpposite(float adjacentLength, float coneTheta)
{
	return 2.0 * tan(coneTheta) * adjacentLength;
}

float IsoscelesTriangleInRadius(float a, float h)
{
	float a2 = a * a;
	float fh2 = 4.0f * h * h;
	return (a * (sqrt(a2 + fh2) - a)) / (4.0f * h);
}

vec4 ConeSampleWeightedColor(vec2 samplePos, float mipLevel)
{
	/* Sample color buffer with pre-integrated visibility */
	vec3 color = SampleLinearLOD(u_InputColor, samplePos, mipLevel).rgb;
	float visibility = SampleLinearLOD(u_VisibilityBuffer, samplePos, mipLevel).r;
	return vec4(color * visibility, visibility);
}

float IsoscelesTriangleNextAdjacent(float adjacentLength, float incircleRadius)
{
	// subtract the diameter of the incircle to get the adjacent side of the next level on the cone
	return adjacentLength - (incircleRadius * 2.0);
}

vec4 ConeTracing(float roughness, vec2 rayOriginSS, vec2 rayPosSS)
{
	float coneTheta = 0.5 * roughness * roughness;

    vec2 res = vec2(imageSize(outColor));

	/* Cone tracing using an isosceles triangle to approximate a cone in screen space */
	vec2 deltaPos = rayPosSS - rayOriginSS;


	float adjacentLength = length(deltaPos);
	vec2 adjacentUnit = normalize(deltaPos);

	vec4 reflectionColor = vec4(0.0);
	vec2 samplePos;
	float remainingAlpha = 1.0f;
	for (int i = 0; i < 7; ++i)
	{
		// intersection length is the adjacent side, get the opposite side using trig
		float oppositeLength = IsoscelesTriangleOpposite(adjacentLength, coneTheta);

		// calculate in-radius of the isosceles triangle
		float incircleSize = IsoscelesTriangleInRadius(oppositeLength, adjacentLength);

		// get the sample position in screen space
		samplePos = rayOriginSS + adjacentUnit * (adjacentLength - incircleSize);

		// convert the in-radius into screen size then check what power N to raise 2 to reach it - that power N becomes mip level to sample from
		float mipChannel = clamp(log2(incircleSize * max(res.x, res.y)), 0.0f, u_SSRInfo.NumDepthMips);

		/*
		 * Read color and accumulate it using trilinear filtering and weight it.
		 * Uses pre-convolved image (color buffer) and glossiness to weigh color contributions.
		 * Visibility is accumulated in the alpha channel. Break if visibility is 100% or greater (>= 1.0f).
		 */
		vec4 newColor = ConeSampleWeightedColor(samplePos.xy, mipChannel);
		remainingAlpha -= newColor.a;
		if (remainingAlpha < 0.0f)
		{
			// Keep only the share of this sample that fits, colour and weight together.
			newColor *= max(newColor.a + remainingAlpha, 0.0f) / max(newColor.a, 1e-4f);
		}
		reflectionColor += newColor;

		if (reflectionColor.a >= 1.0f)
		{
			break;
		}

		adjacentLength = IsoscelesTriangleNextAdjacent(adjacentLength, incircleSize);
	}

	// Visibility that never reached one must not darken the reflection.
	return vec4(reflectionColor.rgb / max(reflectionColor.a, 1e-4f), reflectionColor.a);
}

///////////////////////////////////////////////////////////////////////////////////////
// Hi-Z ray tracing methods
///////////////////////////////////////////////////////////////////////////////////////

float FetchDepth(ivec2 coords, int lod)
{
	return texelFetch(sampler2D(u_HiZBuffer, r_LinearSampler), coords, lod).x;
}

ivec2 GetDepthMipResolution(int mipLevel)
{
	return ivec2(GetTextureSize(u_HiZBuffer, mipLevel) * u_SSRInfo.HZBUVFactor);
}

// Inputs are screen XY and viewspace depth, output is viewspace position
// From XeGTAO
vec3 ComputeViewspacePosition(const vec2 screenPos, const float viewspaceDepth)
{
	vec3 ret;
	ret.xy = u_Camera.NDCToViewMul * screenPos.xy + u_Camera.NDCToViewAdd;
	if (u_Camera.IsOrthographic == 0)
		ret.xy *= viewspaceDepth;
	ret.z = -viewspaceDepth;
	return ret;
}

//// From XeGTAO
float ScreenSpaceToViewSpaceDepth(const float screenDepth)
{
	return LinearizeDeviceDepth(screenDepth);
}

void InitialAdvanceRay(vec3 origin, vec3 direction, vec3 invDirection, vec2 currentMipResolution, vec2 currentMipResolutionInv, vec2 floorOffset, vec2 uvOffset, out vec3 position, out float currentT)
{
	vec2 currentMipPosition = currentMipResolution * origin.xy;

	// Intersect ray with the half box that is pointing away from the ray origin.
	vec2 xyPlane = floor(currentMipPosition) + floorOffset;
	xyPlane = xyPlane * currentMipResolutionInv + uvOffset;

	// o + d * t = p' => t = (p' - o) / d
	vec2 t = xyPlane * invDirection.xy - origin.xy * invDirection.xy;
	currentT = min(t.x, t.y);
	position = origin + currentT * direction;
}

void SecondAdvanceRay(vec3 origin, vec3 direction, vec3 invDirection, vec2 currentMipPosition, vec2 currentMipResolutionInv, vec2 floorOffset, vec2 uvOffset, inout vec3 position, inout float currentT)
{
	// Create boundary planes
	vec2 xyPlane = floor(currentMipPosition) + floorOffset;
	xyPlane = xyPlane * currentMipResolutionInv + uvOffset;

	// o + d * t = p' => t = (p' - o) / d
	vec2 t = xyPlane * invDirection.xy - origin.xy * invDirection.xy;
	currentT = min(t.x, t.y);
	position = origin + currentT * direction;
}

bool AdvanceRay(vec3 origin, vec3 direction, vec3 invDirection, vec2 currentMipPosition, vec2 currentMipResolutionInv, vec2 floorOffset, vec2 uvOffset, float surfaceZ, inout vec3 position, inout float currentT)
{
	// Create boundary planes
	vec2 xyPlane = floor(currentMipPosition) + floorOffset;
	xyPlane = xyPlane * currentMipResolutionInv + uvOffset;
	vec3 boundaryPlanes = vec3(xyPlane, surfaceZ);

	// Intersect ray with the half box that is pointing away from the ray origin.
	// o + d * t = p' => t = (p' - o) / d
	vec3 t = boundaryPlanes * invDirection - origin * invDirection;

	// Prevent using z plane when shooting out of the depth buffer.
	#ifdef INVERTED_DEPTH_RANGE
	t.z = direction.z < 0 ? t.z : FLOAT_MAX;
	#else
	t.z = direction.z > 0 ? t.z : FLOAT_MAX;
	#endif

		// Choose nearest intersection with a boundary.
	float tMin = min(min(t.x, t.y), t.z);

	#ifdef INVERTED_DEPTH_RANGE
		// Larger z means closer to the camera.
	bool aboveSurface = surfaceZ < position.z;
	#else
		// Smaller z means closer to the camera.
	bool aboveSurface = surfaceZ > position.z;
	#endif

	// Decide whether we are able to advance the ray until we hit the xy boundaries or if we had to clamp it at the surface.
	// We use the asuint comparison to avoid NaN / Inf logic, also we actually care about bitwise equality here to see if t_min is the t.z we fed into the min3 above.
	bool skippedTile = floatBitsToUint(tMin) != floatBitsToUint(t.z) && aboveSurface;

	// Make sure to only advance the ray if we're still above the surface.
	currentT = aboveSurface ? tMin : currentT;

	// Advance ray
	position = origin + currentT * direction;

	return skippedTile;
}

// Requires origin and direction of the ray to be in screen space [0, 1] x [0, 1]
vec3 HierarchicalRaymarch(vec3 origin, vec3 direction, vec2 screenSize, int mostDetailedMip, uint minTraversalOccupancy, uint maxTraversalIntersections, out uint iterations, out bool validHit)
{
	const vec3 invDirection = direction != vec3(0) ? 1.0 / direction : vec3(FLOAT_MAX);

	// Start on mip with highest detail.
	int currentMip = mostDetailedMip;

	// Could recompute these every iteration, but it's faster to hoist them out and update them.
	vec2 currentMipResolution = GetDepthMipResolution(currentMip);
	vec2 currentMipResolutionInv = 1 / currentMipResolution;

	// Offset to the bounding boxes uv space to intersect the ray with the center of the next pixel.
	// This means we ever so slightly over shoot into the next region. 
	vec2 uvOffset = 0.005 * exp2(mostDetailedMip) / screenSize;
	uvOffset.x = (direction.x < 0.0 ? -uvOffset.x : uvOffset.x);
	uvOffset.y = (direction.y < 0.0 ? -uvOffset.y : uvOffset.y);

	// Offset applied depending on current mip resolution to move the boundary to the left/right upper/lower border depending on ray direction.
	vec2 floorOffset;
	floorOffset.x = (direction.x < 0.0 ? 0.0 : 1.0);
	floorOffset.y = (direction.y < 0.0 ? 0.0 : 1.0);

	float currentT;
	vec3 position;
	// Initially advance ray to avoid immediate self intersections.
	InitialAdvanceRay(origin, direction, invDirection, currentMipResolution, currentMipResolutionInv, floorOffset, uvOffset, position, currentT);
	vec2 currentMipPosition = currentMipResolution * position.xy;

	// This is a way to prevent artifacts on bumpy surfaces (rough normals).
	SecondAdvanceRay(origin, direction, invDirection, currentMipPosition, currentMipResolutionInv, floorOffset, uvOffset, position, currentT);

	iterations = 0;
	while (iterations < maxTraversalIntersections && currentMip >= mostDetailedMip)
	{
		currentMipPosition = currentMipResolution * position.xy;
		float surfaceZ = FetchDepth(ivec2(currentMipPosition), currentMip);
		bool skippedTile = AdvanceRay(origin, direction, invDirection, currentMipPosition, currentMipResolutionInv, floorOffset, uvOffset, surfaceZ, position, currentT);
		currentMip += skippedTile ? 1 : -1;
		currentMipResolution *= skippedTile ? 0.5 : 2;
		currentMipResolutionInv *= skippedTile ? 2 : 0.5;
		++iterations;
	}

	validHit = (iterations < maxTraversalIntersections);

	return position;
}

float ValidateHit(vec3 origin, vec3 ray, vec3 originPosVS, vec3 rayDirVS, float roughness)
{
	// Reject hits outside the view frustum
	if (any(lessThan(ray.xy, vec2(0.0))) || any(greaterThan(ray.xy, vec2(1.0))))
		return 0;
	
	// Reject the ray if we didnt advance the ray significantly to avoid immediate self reflection
	vec2 manhattanDist = abs(ray.xy - origin.xy);
	vec2 minRayAdvance = u_ScreenData.InvFullResolution * float(max(u_SSRInfo.ResolutionScale, 1u));
	if (all(lessThan(manhattanDist, minRayAdvance)))
		return 0;

	// Don't lookup radiance from the background.
	float surfaceZ = FetchDepth(ivec2(GetDepthMipResolution(0) * ray.xy), 0).x;
#ifdef INVERTED_DEPTH_RANGE
	if (surfaceZ == 0.0)
#else
	if (surfaceZ == 1.0)
#endif
		return 0;

	float surfaceDepthVS = ScreenSpaceToViewSpaceDepth(surfaceZ);
	vec3 surfacePosVS = ComputeViewspacePosition(ray.xy, surfaceDepthVS);

	float hitDepthVS = ScreenSpaceToViewSpaceDepth(ray.z);
	vec3 hitPositionVS = ComputeViewspacePosition(ray.xy, hitDepthVS);

	float distanceTravelled = length(surfacePosVS - hitPositionVS);

	// We accept all hits that are within a reasonable minimum distance below the surface.
	// Add constant in linear space to avoid growing of the reflections toward the reflected objects.
	// Roughness depth tolerance allows rough surfaces to be more depth tolerant, meaning with less failing rays.
	float confidence = 1.0f - smoothstep(0.0f, u_SSRInfo.DepthTolerance + mix(0.0f, u_SSRInfo.RoughnessDepthTolerance, roughness), distanceTravelled);

	// Fade out hits near the screen borders
	vec2 viewportSize = u_ScreenData.FullResolution;
	vec2 fov = u_SSRInfo.FadeIn * vec2(viewportSize.y / viewportSize.x, 1.0f);
	vec2 border = smoothstep(vec2(0.0f), fov, ray.xy) * (1.0f - smoothstep(1.0f - fov, vec2(1.0f), ray.xy));
	float vignette = border.x * border.y;

	// Fade rays pointing towards camera
	float fadeOnMirror = clamp(max(dot(originPosVS, rayDirVS), 0.0f) + u_SSRInfo.FacingReflectionsFading, 0.0f, 1.0f);
	return confidence * fadeOnMirror * vignette;
}

layout(local_size_x = 8, local_size_y = 8) in;
void main()
{
	const ivec2 base = ivec2(gl_GlobalInvocationID);
	const ivec2 outputSize = imageSize(outColor);
	if (base.x >= outputSize.x || base.y >= outputSize.y)
		return;

	float resolutionScale = float(max(u_SSRInfo.ResolutionScale, 1u));
	vec2 uv = (vec2(base) + 0.5) * resolutionScale * u_ScreenData.InvFullResolution;
	const ivec2 baseDepthResolution = GetDepthMipResolution(BASE_LOD);
	const float depth = FetchDepth(ivec2(baseDepthResolution * uv), 0).r;

	const vec4 metalRoughAO = textureLod(sampler2D(u_MetalnessRoughness, r_PointSampler), uv, 0.0);
	const float roughness = clamp(metalRoughAO.y, 0.05, 1.0);
	const float roughnessFade = 1.0 - smoothstep(ROUGHNESS_FADE_START, ROUGHNESS_FADE_END, roughness);

	// Nothing to do on the sky or on a rough surface.
	if (depth == 0.0 || roughnessFade <= 0.0)
	{
		imageStore(outColor, base, vec4(0.0));
		return;
	}

	// View space here is the renderer's (x right, y up, z toward the viewer), as is the G-buffer normal.
	const vec3 normalVS = normalize(textureLod(sampler2D(u_Normal, r_PointSampler), uv, 0.0).xyz);

	const float depthVS = ScreenSpaceToViewSpaceDepth(depth);
	const vec3 positionVS = ComputeViewspacePosition(uv, depthVS);
	const vec3 toPositionVS = (u_Camera.IsOrthographic != 0) ? vec3(0.0, 0.0, -1.0) : normalize(positionVS.xyz);
	const vec3 reflectVS = reflect(toPositionVS, normalVS);
	const vec4 positionPrimeSS4 = u_Camera.ProjectionMatrix * vec4(positionVS.xyz + reflectVS, 1.0f);
	vec3 positionPrimeSS = (positionPrimeSS4.xyz / positionPrimeSS4.w);

	// NDC y = +1 is the top row (negative-height viewport), so v runs opposite to NDC y.
	positionPrimeSS.xy = vec2(positionPrimeSS.x * 0.5f + 0.5f, 0.5f - positionPrimeSS.y * 0.5f);

	const vec3 positionSS = vec3(uv, depth);
	const vec3 reflectSS = vec3(positionPrimeSS - positionSS);

	uint iterations;
	bool validHit = false;
	vec3 ray = HierarchicalRaymarch(positionSS, reflectSS, baseDepthResolution, BASE_LOD, 4, u_SSRInfo.MaxSteps, iterations, validHit);

	float confidence = validHit ? ValidateHit(positionSS, ray, toPositionVS, reflectVS, roughness) : 0.0;
	confidence = clamp(confidence, 0.0, 1.0) * roughnessFade;
	if (confidence <= 0.0)
	{
		imageStore(outColor, base, vec4(0.0));
		return;
	}

	vec3 hit;
	if (u_SSRInfo.EnableConeTracing)
		hit = ConeTracing(roughness, positionSS.xy, ray.xy).rgb;
	else
		hit = texelFetch(sampler2D(u_InputColor, r_LinearSampler), ivec2(ray.xy * GetTextureSize(u_InputColor, 0)), 0).rgb;
	hit *= u_SSRInfo.Brightness;

	// The same split-sum terms the deferred pass used for the environment (LuxEvaluateImageBasedLighting),
	// so what is taken out here is what was put in.
	const vec4 baseColor = textureLod(sampler2D(u_BaseColor, r_PointSampler), uv, 0.0);
	const vec3 F0 = mix(LuxDielectricF0(metalRoughAO.w), baseColor.rgb, clamp(metalRoughAO.x, 0.0, 1.0));
	const float NdotV = clamp(dot(normalVS, -toPositionVS), 0.0, 1.0);
	const vec2 brdf = textureLod(sampler2D(u_BRDFLUTTexture, r_LinearSampler), vec2(NdotV, roughness), 0.0).rg;
	const vec3 reflectance = LuxSpecularIBLReflectance(F0, roughness, NdotV, brdf);

	const float ao = clamp(max(metalRoughAO.z, 0.0) * textureLod(sampler2D(u_AmbientOcclusion, r_PointSampler), uv, 0.0).r, 0.0, 1.0);
	const vec3 reflectionWorld = mat3(u_Camera.InverseViewMatrix) * reflectVS;
	vec3 environment = LuxSampleSpecularEnvironment(u_EnvRadianceTex, reflectionWorld, roughness, u_Scene.EnvironmentMapRotation)
		* u_Scene.EnvironmentMapIntensity;
	// Deferred lighting put the clouded sky there, so that is what a hit replaces.
	const vec4 cloud = CloudSkyLookup(r_LinearSampler, reflectionWorld);
	environment = mix(environment, environment * cloud.a + cloud.rgb, CloudSkyRoughnessWeight(roughness));
	environment = FogReflectedSky(environment, (u_Camera.InverseViewMatrix * vec4(positionVS.xyz, 1.0)).xyz, reflectionWorld, roughness, u_EnvRadianceTex, r_LinearSampler);
	// Deferred lighting's probe blend (ReflectionProbeLighting.glslh), specular only.
	if (u_ProbeHeader.x > 0u)
	{
		const vec4 world = u_Camera.InverseViewMatrix * vec4(positionVS.xyz, 1.0);
		vec3 probeRadiance = vec3(0.0);
		float remaining = 1.0;
		for (uint i = 0u; i < u_ProbeHeader.x && remaining > 0.0; i++)
		{
			const float weight = LuxProbeWeight(i, world.xyz) * remaining;
			if (weight <= 0.0)
				continue;
			probeRadiance += LuxSampleSpecularEnvironment(u_ProbeRadiance[i], LuxProbeDirection(i, world.xyz, reflectionWorld), roughness, 0.0)
				* weight * u_Probes[i].CenterIntensity.w;
			remaining -= weight;
		}
		environment = environment * remaining + probeRadiance;
	}
	environment *= LuxSpecularOcclusion(NdotV, ao, roughness);

	imageStore(outColor, base, vec4(reflectance * (hit - environment) * confidence, 0.0));
}

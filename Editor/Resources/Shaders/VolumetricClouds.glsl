#version 460 core
#pragma stage : comp
#extension GL_EXT_samplerless_texture_functions : require

// Quarter-resolution cloud march: in-scattered radiance and transmittance, plus the mean hit distance.

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#include <Buffers.glslh>
#include <Common.glslh>
#include <CloudSunlight.glslh>

layout(set = 1, binding = 1) uniform textureCube u_EnvIrradianceTex;
layout(set = 1, binding = 245) uniform texture2D u_CloudSceneDepth;
layout(rgba16f, set = 1, binding = 246) uniform writeonly image2D o_CloudColor; // rgb radiance, a transmittance
layout(r32f, set = 1, binding = 247) uniform writeonly image2D o_CloudDistance;

layout(push_constant) uniform CloudMarchSettings
{
	vec4 Steps;    // minimum step, maximum step (metres), extra step per metre of distance, maximum steps
	uvec4 View;    // debug view (Lux::CloudDebugView), depth downscale
	vec4 Debug;    // x: slice 0..1
	vec4 Octaves;  // count, contribution, extinction, anisotropy factors
} u_March;

// shortcut: the nearest 96 ellipsoid hits along the ray; raise it if dense cloud groups lose their far side.
const uint MaxHits = 96u;
const uint MaxCloudCount = 16u;

float hitEntry[MaxHits];
float hitExit[MaxHits];
uint hitId[MaxHits]; // cloud << 16 | ellipsoid
uint hitCount = 0u;

void InsertHit(float entry, float exit, uint id)
{
	if (hitCount == MaxHits && entry >= hitEntry[MaxHits - 1u])
		return;
	uint i = hitCount == MaxHits ? MaxHits - 1u : hitCount++;
	for (; i > 0u && hitEntry[i - 1u] > entry; i--)
	{
		hitEntry[i] = hitEntry[i - 1u];
		hitExit[i] = hitExit[i - 1u];
		hitId[i] = hitId[i - 1u];
	}
	hitEntry[i] = entry;
	hitExit[i] = exit;
	hitId[i] = id;
}

void GatherHits(vec3 origin, vec3 direction, float tMax)
{
	for (uint cloudIndex = 0u; cloudIndex < min(u_CloudData.Count.x, MaxCloudCount); cloudIndex++)
	{
		float boxEntry, boxExit;
		if (!CloudBoxInterval(cloudIndex, origin, direction, tMax, boxEntry, boxExit))
			continue;
		const mat4 worldToLocal = u_CloudData.Clouds[cloudIndex].WorldToLocal;
		const vec3 o = (worldToLocal * vec4(origin, 1.0)).xyz;
		const vec3 d = mat3(worldToLocal) * direction;
		const uvec2 range = u_CloudData.Clouds[cloudIndex].Range.xy;
		for (uint i = range.x; i < range.x + range.y; i++)
		{
			const GPUCloudEllipsoid ellipsoid = u_CloudEllipsoidData.Ellipsoids[i];
			// The ellipsoid is the unit sphere once positions are scaled by its inverse radii.
			const vec3 so = (o - ellipsoid.Center.xyz) * ellipsoid.InvRadii.xyz;
			const vec3 sd = d * ellipsoid.InvRadii.xyz;
			const float a = dot(sd, sd);
			const float b = dot(so, sd);
			const float discriminant = b * b - a * (dot(so, so) - 1.0);
			if (discriminant <= 0.0)
				continue;
			const float root = sqrt(discriminant);
			const float entry = max((-b - root) / a, boxEntry);
			const float exit = min((-b + root) / a, boxExit);
			if (exit > entry)
				InsertHit(entry, exit, (cloudIndex << 16u) | i);
		}
	}
}

float InterleavedGradientNoise(vec2 pixel)
{
	return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
}

void main()
{
	const ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	const ivec2 size = imageSize(o_CloudColor);
	if (any(greaterThanEqual(pixel, size)))
		return;

	// The full-resolution texel at the middle of this pixel's footprint; the composite assumes the same one.
	const ivec2 depthSize = textureSize(u_CloudSceneDepth, 0);
	const int downscale = int(u_March.View.y);
	const ivec2 depthPixel = min(pixel * downscale + downscale / 2, depthSize - 1);
	const vec2 uv = (vec2(depthPixel) + 0.5) / vec2(depthSize);
	const vec2 ndc = vec2(2.0 * uv.x - 1.0, 1.0 - 2.0 * uv.y);
	const vec4 nearPoint = u_Camera.InverseProjectionMatrix * vec4(ndc, 1.0, 1.0);
	const vec3 viewDirection = normalize(nearPoint.xyz / nearPoint.w);
	const vec3 origin = u_Camera.InverseViewMatrix[3].xyz;
	const vec3 direction = normalize(mat3(u_Camera.InverseViewMatrix) * viewDirection);

	const float deviceDepth = texelFetch(u_CloudSceneDepth, depthPixel, 0).r;
	float sceneDistance = 1.0e9;
	if (deviceDepth > 0.0) // reverse Z: the sky is 0
	{
		const vec4 viewPoint = u_Camera.InverseProjectionMatrix * vec4(ndc, deviceDepth, 1.0);
		sceneDistance = length(viewPoint.xyz / viewPoint.w);
	}

	GatherHits(origin, direction, sceneDistance);

	// The length of the union of the hits: gaps and overlaps are not marched twice.
	float covered = 0.0;
	float cursor = 0.0;
	for (uint i = 0u; i < hitCount; i++)
	{
		covered += max(hitExit[i] - max(hitEntry[i], cursor), 0.0);
		cursor = max(cursor, hitExit[i]);
	}

	const vec3 sunDirection = u_Scene.DirectionalLights.Direction;
	const vec3 sunIlluminance = u_Scene.DirectionalLights.Radiance * u_Scene.DirectionalLights.Multiplier;
	const float cosSun = dot(direction, sunDirection);
	// The sky's mean radiance around a point. The irradiance map holds irradiance / pi.
	const vec3 ambient = 0.5 * u_Scene.EnvironmentMapIntensity *
		(textureLod(samplerCube(u_EnvIrradianceTex, r_LinearSampler), vec3(0.0, 1.0, 0.0), 0.0).rgb +
		 textureLod(samplerCube(u_EnvIrradianceTex, r_LinearSampler), vec3(0.0, -1.0, 0.0), 0.0).rgb);

	const float maxSteps = max(u_March.Steps.w, 1.0);
	const float jitter = InterleavedGradientNoise(vec2(pixel));

	vec3 radiance = vec3(0.0);
	float transmittance = 1.0;
	float opticalDepth = 0.0;
	float weightedDistance = 0.0;
	float weight = 0.0;
	uint steps = 0u;

	uint first = 0u; // hits before this one have ended
	cursor = 0.0;
	for (uint segment = 0u; segment < hitCount && transmittance > 0.005; segment++)
	{
		if (hitExit[segment] <= cursor)
			continue;
		// Extend this run while later hits start inside it.
		float t = max(hitEntry[segment], cursor);
		float end = hitExit[segment];
		for (uint i = segment + 1u; i < hitCount && hitEntry[i] <= end; i++)
			end = max(end, hitExit[i]);
		cursor = end;

		// Longer steps far away, and never so short that the step budget would cut the cloud off.
		const float wanted = clamp(t * u_March.Steps.z, u_March.Steps.x, u_March.Steps.y);
		const float stepLength = max(wanted, covered / maxSteps);
		const float count = ceil((end - t) / stepLength);
		const float ds = (end - t) / count;
		for (float s = 0.0; s < count && transmittance > 0.005; s += 1.0)
		{
			const float sampleT = t + (s + jitter) * ds;
			steps++;
			while (first < hitCount && hitExit[first] <= sampleT && hitEntry[first] <= sampleT)
				first++;

			float shape[MaxCloudCount];
			uint present = 0u;
			for (uint i = first; i < hitCount && hitEntry[i] <= sampleT; i++)
			{
				if (hitExit[i] <= sampleT)
					continue;
				const uint cloudIndex = hitId[i] >> 16u;
				if ((present & (1u << cloudIndex)) == 0u)
				{
					present |= 1u << cloudIndex;
					shape[cloudIndex] = 0.0;
				}
				const vec3 local = (u_CloudData.Clouds[cloudIndex].WorldToLocal * vec4(origin + direction * sampleT, 1.0)).xyz;
				shape[cloudIndex] = max(shape[cloudIndex], CloudEllipsoidShape(hitId[i] & 0xffffu,
					u_CloudData.Clouds[cloudIndex].ExtentsSoftness.w, local));
			}

			vec3 scattering = vec3(0.0);
			vec3 absorption = vec3(0.0);
			vec3 source = vec3(0.0);
			float g = 0.0;
			float gWeight = 0.0;
			while (present != 0u)
			{
				const uint cloudIndex = uint(findLSB(present));
				present &= present - 1u;
				const vec3 local = (u_CloudData.Clouds[cloudIndex].WorldToLocal * vec4(origin + direction * sampleT, 1.0)).xyz;
				const float density = CloudErode(cloudIndex, shape[cloudIndex], local);
				const VolumeMaterial material = GetCloudMaterial(cloudIndex);
				scattering += material.Scattering * density;
				absorption += material.Absorption * density;
				source += material.Emission * density;
				// Multiple scattering as octaves of single scattering: each is weaker, reaches deeper and is more even.
				const float scatteringDensity = dot(material.Scattering, vec3(1.0 / 3.0)) * density;
				if (scatteringDensity > 0.0)
				{
					g += material.Anisotropy * scatteringDensity;
					gWeight += scatteringDensity;
				}
			}

			// One channel of extinction drives the transmittance: clouds are close to grey.
			// shortcut: coloured extinction is averaged in raster; use per-channel transmittance if it shows.
			const float extinction = dot(scattering + absorption, vec3(1.0 / 3.0));
			if (extinction <= 0.0)
				continue;
			const float stepTransmittance = exp(-extinction * ds);
			float sunScattering = 0.0;
			if (gWeight > 0.0)
			{
				const float tau = CloudSunOpticalDepth(origin + direction * sampleT, sunDirection);
				float a = 1.0, b = 1.0, c = 1.0;
				for (int octave = 0; octave < int(u_March.Octaves.x); octave++)
				{
					sunScattering += a * exp(-tau * b) * VolumePhaseHG(cosSun, g / gWeight * c);
					a *= u_March.Octaves.y;
					b *= u_March.Octaves.z;
					c *= u_March.Octaves.w;
				}
			}
			source += scattering * (sunIlluminance * sunScattering + ambient);
			radiance += transmittance * source * (1.0 - stepTransmittance) / extinction;
			const float absorbed = transmittance * (1.0 - stepTransmittance);
			weightedDistance += sampleT * absorbed;
			weight += absorbed;
			opticalDepth += extinction * ds;
			transmittance *= stepTransmittance;
		}
	}
	// Below the early-exit threshold the cloud is opaque.
	transmittance = transmittance <= 0.005 ? 0.0 : transmittance;

	const float meanDistance = weight > 0.0 ? weightedDistance / weight : 1.0e9;
	vec4 result = vec4(radiance, transmittance);
	const uint view = u_March.View.x;
	if (view == 1u) // density: optical depth
		result = vec4(vec3(1.0 - exp(-opticalDepth * 0.25)), 0.0);
	else if (view == 2u)
		result = vec4(vec3(transmittance), 0.0);
	else if (view == 3u) // step count, green to red
		result = vec4(mix(vec3(0.0, 0.2, 0.0), vec3(1.0, 0.0, 0.0), clamp(float(steps) / maxSteps, 0.0, 1.0)), 0.0);
	else if (view == 4u) // mean hit distance, white near
		result = vec4(vec3(weight > 0.0 ? exp(-meanDistance / 1000.0) : 0.0), 0.0);
	else if (view == 5u) // light volume slice of the first cloud: transmittance to the sun
	{
		const vec3 atlas = vec3(textureSize(sampler3D(u_CloudLightVolume, r_LinearSampler), 0));
		const vec2 st = vec2(pixel) / float(size.y);
		const float tau = textureLod(sampler3D(u_CloudLightVolume, r_LinearSampler),
			vec3(st.x, 1.0 - st.y, clamp(u_March.Debug.x * atlas.x, 0.5, atlas.x - 0.5) / atlas.z), 0.0).r;
		result = vec4(vec3(all(lessThan(st, vec2(1.0))) ? exp(-tau) : 0.0), 0.0);
	}
	else if (view == 6u) // noise slice, two tiles across to show the wrap
		result = vec4(vec3(textureLod(sampler3D(u_CloudNoise, r_RepeatSampler),
			vec3(vec2(pixel) / float(size.y) * 2.0, u_March.Debug.x), 0.0).r), 0.0);

	imageStore(o_CloudColor, pixel, result);
	imageStore(o_CloudDistance, pixel, vec4(meanDistance));
}

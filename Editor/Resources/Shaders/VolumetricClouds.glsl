#version 460 core
#pragma stage : comp
#extension GL_EXT_samplerless_texture_functions : require

// Quarter-resolution cloud march: in-scattered radiance and transmittance, plus the mean hit distance.

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#include <Buffers.glslh>
#include <Common.glslh>
#include <CloudSunlight.glslh>
#include <CloudLayer.glslh>
#include <CloudHaze.glslh>
#include <CloudLightCache.glslh>

layout(set = 1, binding = 264) uniform texture3D u_CloudLightCache;
layout(set = 1, binding = 1) uniform textureCube u_EnvIrradianceTex;
layout(set = 1, binding = 0) uniform textureCube u_EnvRadianceTex;
layout(set = 1, binding = 245) uniform texture2D u_CloudSceneDepth;
layout(rgba16f, set = 1, binding = 246) uniform writeonly image2D o_CloudColor; // rgb radiance, a transmittance
layout(r32f, set = 1, binding = 247) uniform writeonly image2D o_CloudDistance;

layout(push_constant) uniform CloudMarchSettings
{
	vec4 Steps;    // minimum step, maximum step (metres), extra step per metre of distance, maximum steps
	uvec4 View;    // debug view (Lux::CloudDebugView), depth downscale, aerial perspective, sky map (CloudSkyMap.glslh): 1 + first row
	vec4 Debug;    // x: slice 0..1, y: shade the sky light in the sky layers, z: the light cache is filled,
	               // w: rebuilding over 4 frames, 1 + the tile corner (x + 2y) traced this frame
	vec4 Octaves;  // count, contribution, extinction, anisotropy factors
} u_March;

const uint MaxCloudCount = 16u;
// The share of the sky light that gets inside a placed cloud, fitted to the path tracer (run_cloud_compare.py).
const float CloudAmbientOcclusion = 0.7;

// Cloud droplets also throw some light back, which keeps a cloud bright with the sun behind the viewer; one forward
// lobe cannot. Raster only: the path tracer keeps the single lobe.
float CloudPhase(float cosSun, float g, float c)
{
	return mix(VolumePhaseHG(cosSun, g * c), VolumePhaseHG(cosSun, -0.25 * c), 0.3);
}

// How much of the sun still reaches an altitude. After it sets the planet is in the way, later for a high cloud than
// a low one: from height h the horizon lies sqrt(2h / radius) below level. A moon is a directional light above the
// horizon and lights the clouds as any other.
float CloudSunAboveHorizon(float sunHeight, float altitude)
{
	return smoothstep(-0.06, 0.02, sunHeight + sqrt(2.0 * max(altitude, 0.0) / CloudPlanetRadius));
}

// Marches the environment layers, lowest first. Returns radiance and transmittance, already hazed into the sky.
vec4 MarchCloudLayers(vec3 origin, vec3 direction, float sceneDistance, float jitter, vec3 sunDirection,
	vec3 sunIlluminance, vec3 ambientBelow, vec3 ambientAbove, float cosSun, out float meanDistance, out uint steps)
{
	// Sky light in the layers, fitted to the path tracer: less of it at a low sun.
	const float ambientScale = mix(0.7, 1.2, smoothstep(0.05, 0.5, sunDirection.y));
	vec3 radiance = vec3(0.0);
	float transmittance = 1.0;
	float weightedDistance = 0.0;
	steps = 0u;
	// Nearest first, by where the ray enters each band. The order of the altitudes is not enough: from between two
	// layers, a ray just below level meets the lower one at once and the upper one again 150 km away.
	uint order[3];
	float entries[3];
	float exits[3];
	uint count = 0u;
	for (uint i = 0u; i < min(u_CloudLayers.Count.x, 3u); i++)
	{
		const vec4 shape = u_CloudLayers.Layers[i].Shape;
		float entry, exit;
		if (!CloudShellInterval(origin, direction, shape.x, shape.x + shape.y, min(sceneDistance, u_CloudLayers.View.z), entry, exit))
			continue;
		uint at = count++;
		for (; at > 0u && entries[at - 1u] > entry; at--)
		{
			order[at] = order[at - 1u];
			entries[at] = entries[at - 1u];
			exits[at] = exits[at - 1u];
		}
		order[at] = i;
		entries[at] = entry;
		exits[at] = exit;
	}
	for (uint n = 0u; n < count && transmittance > 0.02; n++)
	{
		const uint i = order[n];
		const GPUCloudLayer layer = u_CloudLayers.Layers[i];
		const vec3 layerSun = sunIlluminance * CloudSunAboveHorizon(sunDirection.y, layer.Shape.x + 0.5 * layer.Shape.y);
		const float entry = entries[n];
		float exit = exits[n];
		// Grazing rays cross far more band than they can resolve; the haze covers what is cut.
		exit = min(exit, entry + layer.Shape.y * 8.0);

		// Short steps for near layers, where long ones miss thin wisps at random and leave grain that the narrow
		// near-cloud denoise keeps. Longer strides for a layer first met beyond the detail distance.
		const float far = smoothstep(4000.0, 12000.0, entry);
		const float baseStep = max((exit - entry) / mix(60.0, 40.0, far), layer.Shape.y / mix(36.0, 24.0, far)) * (1.0 + clamp(entry / u_CloudLayers.View.w - 1.0, 0.0, 1.0))
			* (u_March.View.w != 0u ? 2.0 : 1.0); // the sky map is soft anyway
		const float scattering = dot(layer.ScatteringAnisotropy.rgb, vec3(1.0 / 3.0));
		const float extinction = scattering + dot(layer.AbsorptionShadow.rgb, vec3(1.0 / 3.0));
		if (extinction <= 0.0)
			continue;

		// Long strides through clear air; on a hit, step back and use short ones.
		float t = entry + jitter * baseStep;
		bool inside = false;
		uint misses = 0u;
		for (uint s = 0u; s < 192u && t < exit && transmittance > 0.02; s++)
		{
			steps++;
			const vec3 position = origin + direction * t;
			const float density = SampleCloudLayerDensity(i, position, inside);
			if (!inside)
			{
				if (density > 0.0)
				{
					inside = true;
					misses = 0u;
					t = max(t - baseStep, entry) + 0.5 * baseStep;
				}
				else
					t += baseStep * mix(1.0, 2.0, far); // through clear air
				continue;
			}
			const float ds = 0.5 * baseStep;
			const float height = clamp((CloudAltitude(position) - layer.Shape.x) / layer.Shape.y, 0.0, 1.0);
			t += ds;
			if (density <= 0.0)
			{
				inside = ++misses < 4u;
				continue;
			}
			misses = 0u;

			// Near the camera both depths come from the light cache; beyond it they are marched here.
			const bool useCache = u_March.Debug.z > 0.0 && distance(position.xz, u_CloudLayers.View.xy) < 0.45 * CloudCacheSpan;
			vec2 depths = vec2(0.0);
			if (useCache)
			{
				const float slice = float(i * CloudCacheHeights) + clamp(height * float(CloudCacheHeights), 0.5, float(CloudCacheHeights) - 0.5);
				depths = textureLod(sampler3D(u_CloudLightCache, r_RepeatSampler),
					vec3((position.xz + layer.WindOffsetStretch.xz) / CloudCacheSpan, slice / float(3u * CloudCacheHeights)), 0.0).rg;
			}
			else
			{
				depths.x = CloudLayerSunDepth(i, position, sunDirection);
				if (u_March.Debug.y > 0.0)
					depths.y = SampleCloudLayerDensity(i, position + vec3(0.0, 0.1 * layer.Shape.y, 0.0), false) * 0.35 * layer.Shape.y * extinction;
			}
			const float tau = depths.x;
			float sunScattering = 0.0;
			float a = 1.0, b = 1.0, c = 1.0;
			for (int octave = 0; octave < int(u_March.Octaves.x); octave++)
			{
				sunScattering += a * exp(-tau * b) * CloudPhase(cosSun, layer.ScatteringAnisotropy.w, c);
				a *= u_March.Octaves.y;
				b *= u_March.Octaves.z;
				c *= u_March.Octaves.w;
			}
			// What a thick cloud lets through after many bounces falls off as 1 / depth, far slower than the octaves.
			sunScattering += 0.03 / (1.0 + 0.1 * tau);
			// Less sky light reaches a sample with much cloud over it, which shows as shape on the undersides. A thick
			// cloud passes diffuse light roughly as 1 / (1 + depth), so this never goes black.
			float skyShade = 1.0;
			if (u_March.Debug.y > 0.0)
				skyShade = 0.55 + 0.9 / (1.0 + 0.15 * depths.y);
			const float stepTransmittance = exp(-extinction * density * ds);
			const vec3 source = layer.ScatteringAnisotropy.rgb * (layerSun * sunScattering + ambientScale * skyShade * mix(ambientBelow, ambientAbove, height)) / extinction;
			const float absorbed = transmittance * (1.0 - stepTransmittance);
			radiance += source * absorbed;
			weightedDistance += t * absorbed;
			transmittance *= stepTransmittance;
		}
	}
	meanDistance = transmittance < 1.0 ? weightedDistance / (1.0 - transmittance) : 1.0e9;
	if (transmittance < 1.0)
	{
		// Haze: distant clouds fade into the sky behind them.
		const float haze = CloudHaze(meanDistance, origin.y, origin.y + direction.y * meanDistance);
		const vec3 lookup = RotateVectorAboutY(u_Scene.EnvironmentMapRotation, CloudHazeDirection(direction));
		const vec3 sky = textureLod(samplerCube(u_EnvRadianceTex, r_LinearSampler), lookup, 0.0).rgb * u_Scene.EnvironmentMapIntensity;
		radiance = mix(radiance, sky * (1.0 - transmittance), haze);
	}
	return vec4(radiance, transmittance);
}

float InterleavedGradientNoise(vec2 pixel)
{
	return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
}

void main()
{
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	const ivec2 size = imageSize(o_CloudColor);
	// The sky map looks every way from the camera and ignores the scene. It is marched a band of rows at a time.
	const bool skyMap = u_March.View.w != 0u;
	if (skyMap)
		pixel.y += int(u_March.View.w) - 1;
	if (any(greaterThanEqual(pixel, size)))
		return;

	// The full-resolution texel at the middle of this pixel's footprint; the composite assumes the same one.
	const ivec2 depthSize = textureSize(u_CloudSceneDepth, 0);
	const int downscale = int(u_March.View.y);
	// Rebuilding over 4 frames (CloudReconstruct.glsl), this ray stands for one corner of a 2x2 tile of the
	// half-resolution image.
	ivec2 gridPixel = pixel;
	if (u_March.Debug.w > 0.0 && !skyMap)
	{
		const int corner = int(u_March.Debug.w) - 1;
		gridPixel = pixel * 2 + ivec2(corner & 1, corner >> 1);
	}
	const ivec2 depthPixel = min(gridPixel * downscale + downscale / 2, depthSize - 1);
	const vec2 uv = (vec2(depthPixel) + 0.5) / vec2(depthSize);
	const vec2 ndc = vec2(2.0 * uv.x - 1.0, 1.0 - 2.0 * uv.y);
	const vec4 nearPoint = u_Camera.InverseProjectionMatrix * vec4(ndc, 1.0, 1.0);
	const vec3 viewDirection = normalize(nearPoint.xyz / nearPoint.w);
	const vec3 origin = u_Camera.InverseViewMatrix[3].xyz;
	vec3 direction = normalize(mat3(u_Camera.InverseViewMatrix) * viewDirection);
	if (skyMap)
	{
		const vec2 angles = (vec2(pixel) + 0.5) / vec2(size) * vec2(6.2831853, 3.14159265) - vec2(3.14159265, 0.0);
		direction = vec3(sin(angles.y) * cos(angles.x), cos(angles.y), sin(angles.y) * sin(angles.x));
	}

	const float deviceDepth = texelFetch(u_CloudSceneDepth, depthPixel, 0).r;
	float sceneDistance = 1.0e9;
	if (deviceDepth > 0.0 && !skyMap) // reverse Z: the sky is 0
	{
		const vec4 viewPoint = u_Camera.InverseProjectionMatrix * vec4(ndc, deviceDepth, 1.0);
		sceneDistance = length(viewPoint.xyz / viewPoint.w);
	}

	// The boxes the ray crosses, nearest first, with the ray in each cloud's space.
	uint ids[MaxCloudCount];
	float entries[MaxCloudCount];
	float exits[MaxCloudCount];
	vec3 localOrigins[MaxCloudCount];
	vec3 localDirections[MaxCloudCount];
	uint boxCount = 0u;
	for (uint cloudIndex = 0u; cloudIndex < min(u_CloudData.Count.x, MaxCloudCount); cloudIndex++)
	{
		float entry, exit;
		if (!CloudBoxInterval(cloudIndex, origin, direction, min(sceneDistance, u_CloudLayers.View.z), entry, exit))
			continue;
		uint i = boxCount++;
		for (; i > 0u && entries[i - 1u] > entry; i--)
		{
			ids[i] = ids[i - 1u];
			entries[i] = entries[i - 1u];
			exits[i] = exits[i - 1u];
		}
		ids[i] = cloudIndex;
		entries[i] = entry;
		exits[i] = exit;
	}
	// The length of the union of the boxes: gaps and overlaps are not marched twice.
	float covered = 0.0;
	float cursor = 0.0;
	for (uint i = 0u; i < boxCount; i++)
	{
		covered += max(exits[i] - max(entries[i], cursor), 0.0);
		cursor = max(cursor, exits[i]);
		const mat4 worldToLocal = u_CloudData.Clouds[ids[i]].WorldToLocal;
		localOrigins[i] = (worldToLocal * vec4(origin, 1.0)).xyz;
		localDirections[i] = mat3(worldToLocal) * direction;
	}

	const vec3 sunDirection = u_Scene.DirectionalLights.Direction;
	// A low sun reaches the clouds through more air, which takes the blue first: they turn orange toward sunset.
	// Clamped so that a sun high up is unchanged.
	const float airMass = max(1.0 / (max(sunDirection.y, 0.0) + 0.08) - 1.3, 0.0);
	const vec3 sunIlluminance = u_Scene.DirectionalLights.Radiance * u_Scene.DirectionalLights.Multiplier
		* exp(-vec3(0.03, 0.08, 0.17) * airMass);
	const float cosSun = dot(direction, sunDirection);
	// The sky's mean radiance around a point. The irradiance map holds irradiance / pi.
	const vec3 ambientAbove = u_Scene.EnvironmentMapIntensity * textureLod(samplerCube(u_EnvIrradianceTex, r_LinearSampler), vec3(0.0, 1.0, 0.0), 0.0).rgb;
	// A cloud base sees the horizon as well as the ground, and the horizon is where the light is at dusk.
	const vec3 ambientBelow = u_Scene.EnvironmentMapIntensity * 0.5 * textureLod(samplerCube(u_EnvIrradianceTex, r_LinearSampler), vec3(0.0, -1.0, 0.0), 0.0).rgb
		+ u_Scene.EnvironmentMapIntensity * 0.25 * (textureLod(samplerCube(u_EnvIrradianceTex, r_LinearSampler), vec3(1.0, 0.0, 0.0), 0.0).rgb
		+ textureLod(samplerCube(u_EnvIrradianceTex, r_LinearSampler), vec3(-1.0, 0.0, 0.0), 0.0).rgb);
	const vec3 ambient = 0.5 * (ambientAbove + ambientBelow);

	const float maxSteps = max(u_March.Steps.w, 1.0);
	const float jitter = skyMap ? 0.5 : InterleavedGradientNoise(vec2(gridPixel));

	vec3 radiance = vec3(0.0);
	float transmittance = 1.0;
	float opticalDepth = 0.0;
	float weightedDistance = 0.0;
	float weight = 0.0;
	uint steps = 0u;

	cursor = 0.0;
	for (uint segment = 0u; segment < boxCount && transmittance > 0.01; segment++)
	{
		if (exits[segment] <= cursor)
			continue;
		// Extend this run while later boxes start inside it.
		float t = max(entries[segment], cursor);
		float end = exits[segment];
		for (uint i = segment + 1u; i < boxCount && entries[i] <= end; i++)
			end = max(end, exits[i]);
		cursor = end;

		// Longer steps far away, and never so short that the step budget would cut the cloud off.
		const float wanted = clamp(t * u_March.Steps.z, u_March.Steps.x, u_March.Steps.y);
		const float ds = max(wanted, covered / maxSteps);
		t += jitter * ds;
		bool empty = false;
		while (t < end && transmittance > 0.01)
		{
			steps++;
			const float sampleT = t;
			vec3 scattering = vec3(0.0);
			vec3 absorption = vec3(0.0);
			vec3 source = vec3(0.0);
			float g = 0.0;
			float gWeight = 0.0;
			for (uint i = segment; i < boxCount && entries[i] <= sampleT; i++)
			{
				if (exits[i] <= sampleT)
					continue;
				const uint cloudIndex = ids[i];
				const vec3 local = localOrigins[i] + localDirections[i] * sampleT;
				const float shape = CloudShapeAt(cloudIndex, local);
				if (shape <= 0.0)
					continue;
				// Placed clouds fade out at the draw distance and lose the erosion noise past the detail distance.
				const float fade = 1.0 - smoothstep(0.85 * u_CloudLayers.View.z, u_CloudLayers.View.z, sampleT);
				const float coarse = smoothstep(0.75 * u_CloudLayers.View.w, u_CloudLayers.View.w, sampleT);
				const float flatDensity = clamp(shape - u_CloudData.Clouds[cloudIndex].AbsorptionErosion.w * (1.0 - CloudNoiseMean), 0.0, 1.0);
				const float density = fade * (coarse < 1.0 ? mix(CloudErode(cloudIndex, shape, local), flatDensity, coarse) : flatDensity);
				if (density <= 0.0)
					continue;
				const vec4 scatteringG = u_CloudData.Clouds[cloudIndex].ScatteringAnisotropy;
				scattering += scatteringG.rgb * density;
				absorption += u_CloudData.Clouds[cloudIndex].AbsorptionErosion.rgb * density;
				source += u_CloudData.Clouds[cloudIndex].EmissionNoiseScale.rgb * density;
				// Multiple scattering as octaves of single scattering: each is weaker, reaches deeper and is more even.
				const float scatteringDensity = dot(scatteringG.rgb, vec3(1.0 / 3.0)) * density;
				g += scatteringG.w * scatteringDensity;
				gWeight += scatteringDensity;
			}
			// Empty air is crossed two steps at a time.
			const bool wasEmpty = empty;
			empty = gWeight <= 0.0 && dot(absorption, vec3(1.0)) <= 0.0;
			if (empty)
			{
				t += wasEmpty ? 2.0 * ds : ds;
				continue;
			}
			t += ds;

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
					sunScattering += a * exp(-tau * b) * CloudPhase(cosSun, g / gWeight, c);
					a *= u_March.Octaves.y;
					b *= u_March.Octaves.z;
					c *= u_March.Octaves.w;
				}
			}
			source += scattering * (sunIlluminance * CloudSunAboveHorizon(sunDirection.y, origin.y + direction.y * sampleT) * sunScattering + CloudAmbientOcclusion * ambient);
			radiance += transmittance * source * (1.0 - stepTransmittance) / extinction;
			const float absorbed = transmittance * (1.0 - stepTransmittance);
			weightedDistance += sampleT * absorbed;
			weight += absorbed;
			opticalDepth += extinction * ds;
			transmittance *= stepTransmittance;
		}
	}
	// Below the early-exit threshold the cloud is opaque.
	transmittance = transmittance <= 0.01 ? 0.0 : transmittance;

	float meanDistance = weight > 0.0 ? weightedDistance / weight : 1.0e9;
	if (u_CloudLayers.Count.x > 0u && transmittance > 0.0)
	{
		float layerDistance;
		uint layerSteps;
		const vec4 layers = MarchCloudLayers(origin, direction, sceneDistance, jitter, sunDirection, sunIlluminance, ambientBelow, ambientAbove, cosSun, layerDistance, layerSteps);
		steps += layerSteps;
		// Whichever is nearer goes in front.
		radiance = meanDistance <= layerDistance ? radiance + transmittance * layers.rgb : layers.rgb + layers.a * radiance;
		transmittance *= layers.a;
		meanDistance = min(meanDistance, layerDistance);
	}
	vec4 result = vec4(radiance, transmittance);
	const uint view = skyMap ? 0u : u_March.View.x;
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
	if (!skyMap)
		imageStore(o_CloudDistance, pixel, vec4(meanDistance));
}

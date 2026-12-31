#version 460 core
#pragma stage : comp
#extension GL_EXT_samplerless_texture_functions : require
#extension GL_EXT_nonuniform_qualifier : require

// Water over the opaque scene, before clouds and fog (docs/WATER_PLAN.md). Writes the new scene colour, the device
// depth of the surface for the passes that follow (WaterDepth.glsl), and its normal for ray-traced reflections.

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#include <Buffers.glslh>
#include <Samplers.glslh>
#include <EnvironmentMapping.glslh>
#include <CloudSkyMap.glslh>
#include <VolumetricFog.glslh>
#include <FogReflection.glslh>
#include <ReflectionProbes.glslh>
#include <Water.glslh>

layout(set = 1, binding = 0) uniform textureCube u_EnvRadianceTex;
layout(set = 1, binding = 2) uniform texture2DArray u_ShadowMapTexture;
layout(set = 3, binding = 8) uniform sampler r_ShadowSampler;
layout(set = 1, binding = 330) uniform texture2D u_WaterScene;
layout(set = 1, binding = 331) uniform texture2D u_WaterDepth;
layout(rgba16f, set = 1, binding = 332) uniform writeonly image2D o_WaterResult;
layout(r32f, set = 1, binding = 333) uniform writeonly image2D o_WaterSurfaceDepth;
layout(rgba16f, set = 1, binding = 334) uniform writeonly image2D o_WaterSurfaceNormal;

const float WATER_IOR = 1.333;

float SunShadow(vec3 world)
{
	const float depth = -(u_Camera.ViewMatrix * vec4(world, 1.0)).z;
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

vec2 ToScreen(vec3 world, out float viewDepth)
{
	const vec4 clip = u_Camera.ViewProjectionMatrix * vec4(world, 1.0);
	viewDepth = clip.w;
	return vec2(clip.x, -clip.y) / max(clip.w, 1e-4) * 0.5 + 0.5;
}

float SceneDistance(vec2 uv, float stretch)
{
	const float device = textureLod(sampler2D(u_WaterDepth, r_PointSampler), uv, 0.0).r;
	return device > 1e-6 ? LinearizeDeviceDepth(device) * stretch : 1.0e7;
}

float LatticeHash(ivec2 c)
{
	uint h = uint(c.x) * 0x8da6b343u + uint(c.y) * 0xd8163841u;
	h = (h ^ (h >> 13u)) * 0x5bd1e995u;
	return float((h ^ (h >> 15u)) >> 8u) / 16777216.0;
}

float Noise(vec2 p)
{
	const vec2 i = floor(p), f = fract(p);
	const vec2 u = f * f * (3.0 - 2.0 * f);
	// An integer hash: a float one can round a shared lattice corner differently on each side and show hard edges.
	const ivec2 c = ivec2(i);
	return mix(mix(LatticeHash(c), LatticeHash(c + ivec2(1, 0)), u.x), mix(LatticeHash(c + ivec2(0, 1)), LatticeHash(c + ivec2(1)), u.x), u.y);
}

vec3 SkyRadiance(vec3 origin, vec3 direction, float roughness)
{
	vec3 sky = textureLod(samplerCube(u_EnvRadianceTex, r_LinearSampler), RotateVectorAboutY(u_Scene.EnvironmentMapRotation, direction), roughness * 6.0).rgb
		* u_Scene.EnvironmentMapIntensity;
	const vec4 cloud = CloudSkyLookup(r_LinearSampler, direction);
	sky = mix(sky, sky * cloud.a + cloud.rgb, CloudSkyRoughnessWeight(roughness));
	return FogReflectedSky(sky, origin, direction, roughness, u_EnvRadianceTex, r_LinearSampler);
}

// The sky, or a reflection probe around the point.
vec3 FarReflection(vec3 origin, vec3 direction, float roughness)
{
	vec3 result = vec3(0.0);
	float remaining = 1.0;
	for (uint i = 0u; i < u_ProbeHeader.x && remaining > 0.0; i++)
	{
		const float weight = min(LuxProbeWeight(i, origin), remaining);
		if (weight <= 0.0)
			continue;
		result += weight * u_Probes[i].CenterIntensity.w
			* textureLod(samplerCube(u_ProbeRadiance[nonuniformEXT(i)], r_LinearSampler), LuxProbeDirection(i, origin, direction), roughness * 6.0).rgb;
		remaining -= weight;
	}
	return remaining > 0.0 ? result + remaining * SkyRadiance(origin, direction, roughness) : result;
}

// What a ray that leaves the screen or hits nothing sees.
vec3 Missed(vec3 origin, vec3 direction, float roughness, bool sky, vec3 otherwise)
{
	return sky ? FarReflection(origin, direction, roughness) : otherwise;
}

vec3 Reflection(vec3 origin, vec3 direction, float roughness, bool sky, vec3 otherwise)
{
	const int steps = int(u_Water.Settings.z);
	float travelled = 0.0, stepLength = 0.2;
	for (int i = 0; i < steps; i++, stepLength *= 1.14)
	{
		const float previous = travelled;
		travelled += stepLength;
		float rayDepth;
		const vec2 at = ToScreen(origin + direction * travelled, rayDepth);
		if (rayDepth <= 0.0 || any(lessThan(at, vec2(0.0))) || any(greaterThan(at, vec2(1.0))))
			break;
		const float device = textureLod(sampler2D(u_WaterDepth, r_PointSampler), at, 0.0).r;
		if (device <= 1e-6)
			continue;
		if (rayDepth <= LinearizeDeviceDepth(device))
			continue;
		float low = previous, high = travelled;
		for (int b = 0; b < 5; b++)
		{
			const float middle = 0.5 * (low + high);
			float middleDepth;
			const vec2 uv = ToScreen(origin + direction * middle, middleDepth);
			if (middleDepth > LinearizeDeviceDepth(textureLod(sampler2D(u_WaterDepth, r_PointSampler), uv, 0.0).r))
				high = middle;
			else
				low = middle;
		}
		float hitDepth;
		const vec2 uv = ToScreen(origin + direction * high, hitDepth);
		// A ray that passed far behind something did not hit it.
		if (hitDepth - LinearizeDeviceDepth(textureLod(sampler2D(u_WaterDepth, r_PointSampler), uv, 0.0).r) > 0.3 + 0.03 * hitDepth)
			continue;
		// Only what stands above the water can be seen mirrored in it; the depth buffer also holds what is under.
		if (sky && FogWorldPosition(uv, LinearizeDeviceDepth(textureLod(sampler2D(u_WaterDepth, r_PointSampler), uv, 0.0).r)).y < origin.y - 0.1)
			continue;
		vec3 hit = textureLod(sampler2D(u_WaterScene, r_LinearSampler), uv, 0.0).rgb;
		if (sky)
			hit = FogAlongRay(hit, origin, direction, high, roughness, u_EnvRadianceTex, r_LinearSampler);
		const vec2 edge = smoothstep(vec2(0.0), vec2(0.08), min(uv, 1.0 - uv));
		return edge.x * edge.y >= 1.0 ? hit : mix(Missed(origin, direction, roughness, sky, otherwise), hit, edge.x * edge.y);
	}
	return Missed(origin, direction, roughness, sky, otherwise);
}

// How waves above focus the sunlight on a point `depth` below the surface.
float Caustics(int body, vec2 waveSpace, float depth, float footprint, int waves)
{
	const vec4 shape = u_Water.Bodies[body].Waves;
	const float laplacian = WaterWaveSum(waveSpace, u_Water.Settings.x, shape.x, shape.y, shape.z, shape.w, max(footprint, max(0.22, 0.08 * depth)), waves).w;
	// Lit area shrinks where the refracted rays converge. Kept below the fold, where the light gathers in thin lines.
	const float focus = 1.0 / max(1.0 - clamp(min(depth, 3.0) * 0.22 * laplacian, -1.5, 0.78), 0.22);
	return mix(focus, 1.0, smoothstep(3.0, 12.0, depth));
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
	const vec3 viewRay = mat3(u_Camera.InverseViewMatrix) * unit;
	const vec3 direction = normalize(viewRay);
	// Start on the near plane, so a camera half in the water sees both sides.
	const float nearDepth = LinearizeDeviceDepth(1.0);
	const vec3 origin = u_Camera.InverseViewMatrix[3].xyz + viewRay * nearDepth;
	const float behind = max(SceneDistance(uv, stretch) - nearDepth * stretch, 0.0);
	const float pixelAngle = 2.0 / (abs(u_Camera.ProjectionMatrix[1][1]) * float(size.y));

	int below = -1;
	for (int i = 0; i < int(u_Water.Count.x) && below < 0; i++)
		if (WaterAt(i, origin.xz).Inside && origin.y < WaterSurface(i, origin.xz, 0.0, WATER_TRACE_WAVES).x && origin.y > WaterAt(i, origin.xz).Base - 200.0)
			below = i;

	const WaterHit hit = WaterTrace(origin, direction, behind, below >= 0, pixelAngle);
	float surfaceDepth = 0.0;
	vec4 surfaceNormal = vec4(0.0);

	const vec3 sunColour = u_Scene.DirectionalLights.Radiance * u_Scene.DirectionalLights.Multiplier;
	const vec3 sun = u_Scene.DirectionalLights.Direction;
	const bool sunUp = u_Scene.DirectionalLights.Multiplier > 0.0 && sun.y > 0.0;
	const vec3 ambient = textureLod(samplerCube(u_EnvRadianceTex, r_LinearSampler), vec3(0.0, 1.0, 0.0), 16.0).rgb * u_Scene.EnvironmentMapIntensity;
	const float cloudSun = sunUp ? CloudSkyLookup(r_LinearSampler, sun).a : 0.0;

	const int index = hit.Patch >= 0 ? hit.Patch : below;
	if (index >= 0)
	{
		const int body = int(u_Water.Patches[index].Center.w);
		const GPUWaterBody water = u_Water.Bodies[body];
		// Red fades first, then green: clear water turns blue-green with depth.
		const vec3 absorb = vec3(1.8, 0.55, 0.4) / max(water.Colour.w, 0.01);
		const vec3 irradiance = ambient + sunColour * max(sun.y, 0.0) * cloudSun / 3.14159265;

		const float t = hit.Patch >= 0 ? hit.Distance : behind;
		const vec3 surface = origin + direction * min(t, 1.0e6);
		const float footprint = t * pixelAngle / max(abs(direction.y), 0.05);
		vec4 wave = vec4(0.0);
		vec3 normal = vec3(0.0, 1.0, 0.0);
		float roughness = water.Surface.x;
		if (hit.Patch >= 0)
		{
			wave = WaterSurface(index, surface.xz, footprint, WATER_WAVES);
			normal = normalize(vec3(-wave.y, 1.0, -wave.z));
			// Waves too small to see still spread the reflection.
			roughness = clamp(roughness + 0.2 * smoothstep(0.02, 0.6, footprint / max(water.Waves.y, 0.1)), 0.0, 1.0);
			float ignored;
			ToScreen(surface, ignored);
			const vec4 clip = u_Camera.ViewProjectionMatrix * vec4(surface, 1.0);
			surfaceDepth = clamp(clip.z / clip.w, 1e-7, 1.0);
		}

		vec3 colour;
		if (below < 0)
		{
			const float vertical = max(behind - t, 0.0) * -direction.y; // water under this point, along the view

			// Refraction: what is behind, shifted by the waves.
			vec2 bent = uv + normal.xz * 0.05 * clamp(vertical, 0.0, 1.0);
			float through = SceneDistance(bent, stretch) - nearDepth * stretch;
			if (through < t || any(lessThan(bent, vec2(0.0))) || any(greaterThan(bent, vec2(1.0))))
			{
				bent = uv;
				through = behind;
			}
			vec3 bed = textureLod(sampler2D(u_WaterScene, r_LinearSampler), bent, 0.0).rgb;
			const float path = min(max(through - t, 0.0), 1.0e4);
			const vec3 bedPoint = origin + direction * through;
			const float depth = clamp(surface.y - bedPoint.y, 0.0, 1.0e4);
			const float sunSeen = sunUp ? SunShadow(surface) * cloudSun : 0.0;
			if (water.Surface.w > 0.0 && sunSeen > 0.0 && through < 1.0e6 && depth > 0.02)
			{
				const vec2 entry = bedPoint.xz + sun.xz * (depth / max(sun.y, 0.2));
				const float focus = Caustics(body, WaterAt(index, entry).Waves, depth, through * pixelAngle, WATER_WAVES);
				bed *= mix(1.0, focus, clamp(water.Surface.w, 0.0, 1.0) * sunSeen * 0.85 * smoothstep(0.02, 0.3, depth));
			}
			// Light goes down to the bed and comes back to the eye.
			const vec3 transmittance = exp(-absorb * (path + depth));
			const vec3 inScatter = water.Colour.rgb * irradiance;
			colour = bed * transmittance + inScatter * (1.0 - exp(-absorb * path));
			// Light through the crests, towards the sun.
			const float crest = clamp(wave.x - WaterAt(index, surface.xz).Base, 0.0, 1.0e3) / max(water.Waves.x, 0.01);
			colour += water.Colour.rgb * sunColour * sunSeen * crest * crest * pow(max(dot(direction.xz, normalize(sun.xz + 1e-5)), 0.0), 2.0) * 0.2;

			// One ray a pixel: far off, where many waves share a pixel, mirroring each would break reflections into dashes.
			const float calm = smoothstep(0.02, 0.3, footprint / max(water.Waves.y, 0.1));
			vec3 mirrored = reflect(direction, normalize(mix(normal, vec3(0.0, 1.0, 0.0), calm)));
			mirrored.y = max(mirrored.y, 0.02);
			mirrored = normalize(mirrored);
			const float NdotV = clamp(dot(normal, -direction), 0.0, 1.0);
			const float fresnel = 0.02 + 0.98 * pow(1.0 - NdotV, 5.0);

			// Foam: along the shore, on steep crests, and on fast water.
			float foam = 0.0;
			const vec2 flow = vec2(water.Waves.z * 0.15) * u_Water.Settings.x;
			const vec2 foamSpace = WaterAt(index, surface.xz).Waves;
			// Each octave turned, so that no lattice shows.
			const float speckle = 0.5 * Noise(mat2(0.8, 0.6, -0.6, 0.8) * foamSpace * 2.7 - flow)
				+ 0.3 * Noise(mat2(0.28, 0.96, -0.96, 0.28) * foamSpace * 7.0 + flow * 1.7) + 0.2 * Noise(foamSpace * 17.0 - flow * 2.3);
			if (water.Surface.y > 0.0 && vertical < water.Surface.y)
				foam = 0.8 * smoothstep(0.45, 0.95, speckle + 0.35 * (1.0 - 2.0 * vertical / water.Surface.y));
			if (water.Surface.z > 0.0)
			{
				const float steep = smoothstep(0.35, 0.9, crest) + 0.25 * abs(u_Water.Patches[index].Shape.y) * smoothstep(0.02, 0.15, abs(u_Water.Patches[index].Shape.x));
				foam = max(foam, clamp(steep * water.Surface.z, 0.0, 1.0) * smoothstep(0.45, 0.8, speckle));
			}
			foam *= 1.0 - smoothstep(0.3, 1.5, footprint); // farther than the speckles can be seen
			foam *= smoothstep(0.0, 0.03, vertical);

			const float edge = smoothstep(0.0, 0.08, vertical);
			const float reflectance = fresnel * edge * (1.0 - foam);
			colour *= 1.0 - fresnel;
			if (u_Water.Count.z != 0u && roughness < 0.6)
				surfaceNormal = vec4(normal, reflectance);
			else
				colour += fresnel * Reflection(surface, mirrored, roughness, true, vec3(0.0));

			// The sun's glint.
			const vec3 halfway = normalize(sun - direction);
			const float alpha = max(roughness * roughness, 0.018);
			const float NdotH = max(dot(normal, halfway), 0.0);
			const float denominator = NdotH * NdotH * (alpha * alpha - 1.0) + 1.0;
			const float distribution = alpha * alpha / (3.14159265 * denominator * denominator);
			colour += sunColour * sunSeen * min(distribution * fresnel * 0.25 / max(NdotV, 0.1), 12.0);

			colour = mix(colour, irradiance * 0.85 + sunColour * sunSeen * max(sun.y, 0.0) * 0.1, foam);
			scene.rgb = mix(scene.rgb, colour, edge);
		}
		else
		{
			vec3 seen = scene.rgb;
			float distance = min(behind, 1.0e4);
			if (hit.Patch >= 0)
			{
				distance = hit.Distance;
				const vec3 inward = -normal; // the surface faces down to the viewer
				const vec3 refracted = refract(direction, inward, WATER_IOR);
				const vec3 bounce = water.Colour.rgb * irradiance;
				if (dot(refracted, refracted) < 0.5)
					{
					// Total internal reflection: the bed again, as far as the screen holds it.
					const vec3 down = reflect(direction, inward);
					seen = Reflection(surface, down, roughness, false, bounce);
				}
				else
				{
					const float cosine = clamp(dot(refracted, normal), 0.0, 1.0);
					const float fresnel = 0.02 + 0.98 * pow(1.0 - cosine, 5.0);
					const vec3 above = behind < 1.0e6 ? scene.rgb : SkyRadiance(surface, refracted, roughness);
					seen = mix(above, bounce, fresnel);
				}
			}
			else
				surfaceDepth = 0.0;

			// Water between the eye and what it sees, with shafts of sunlight.
			const vec3 transmittance = exp(-absorb * distance);
			float lit = sunUp ? cloudSun : 0.0;
			if (u_Water.Count.w != 0u && sunUp)
			{
				float sum = 0.0;
				const float reach = min(distance, 25.0);
				const float jitter = Noise(vec2(pixel) * 0.73);
				for (int i = 0; i < 12; i++)
				{
					const vec3 p = origin + direction * (reach * (float(i) + jitter) / 12.0);
					const float depth = max(WaterAt(index, p.xz).Base - p.y, 0.0);
					const vec2 entry = p.xz + sun.xz * (depth / max(sun.y, 0.2));
					sum += SunShadow(p) * Caustics(body, WaterAt(index, entry).Waves, max(depth, 0.5), 0.0, 10) * exp(-absorb.g * depth);
				}
				lit *= sum / 12.0;
			}
			const vec3 glow = water.Colour.rgb * (ambient + sunColour * lit * max(sun.y, 0.0) / 3.14159265);
			scene.rgb = seen * transmittance + glow * (1.0 - transmittance);
		}
	}

	imageStore(o_WaterResult, pixel, scene);
	imageStore(o_WaterSurfaceDepth, pixel, vec4(surfaceDepth));
	imageStore(o_WaterSurfaceNormal, pixel, surfaceNormal);
}

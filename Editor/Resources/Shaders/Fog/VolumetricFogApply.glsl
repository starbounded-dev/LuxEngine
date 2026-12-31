#version 460 core
#pragma stage : comp
#extension GL_EXT_samplerless_texture_functions : require

// Volumetric fog, step 5: lay the froxels and the far march over the opaque scene, the sky and the clouds.

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#include <Buffers.glslh>
#include <Samplers.glslh>
#include <VolumetricFog.glslh>
#include <VolumetricFogMedium.glslh>
#include <Atmosphere.glslh>

layout(set = 1, binding = 312) uniform texture3D u_FogIntegrated;
layout(set = 1, binding = 313) uniform texture2D u_FogScene;
layout(set = 1, binding = 314) uniform texture2D u_FogDepth;
layout(rgba16f, set = 1, binding = 315) uniform writeonly image2D o_FogResult;
// Quarter-resolution clouds: their transmittance (a) and mean hit distance. White without clouds.
layout(set = 1, binding = 316) uniform texture2D u_FogClouds;
layout(set = 1, binding = 317) uniform texture2D u_FogCloudDistance;
layout(set = 1, binding = 325) uniform texture2D u_FogFar;
layout(set = 1, binding = 326) uniform textureCube u_FogSky;

// Aerial perspective: air between the camera and distant geometry takes on the colour of the sky behind it, blue
// first. Terrain and cloud shadows along the way darken that glow, which draws light shafts.
vec3 AerialPerspective(vec3 colour, vec3 direction, float metres)
{
	const vec3 origin = u_Camera.InverseViewMatrix[3].xyz;
	const float km = metres * 0.001 * u_Fog.Aerial.x;
	// Mean density over the ray of an atmosphere that thins exponentially with height.
	const float h0 = max(origin.y - u_Fog.Medium.y, 0.0) * 0.001, h1 = max(origin.y + direction.y * metres - u_Fog.Medium.y, 0.0) * 0.001;
	const float rayleigh = abs(h1 - h0) < 1e-3 ? exp(-h0 / 8.0) : 8.0 * (exp(-h0 / 8.0) - exp(-h1 / 8.0)) / (h1 - h0);
	const float mie = abs(h1 - h0) < 1e-3 ? exp(-h0 / 1.2) : 1.2 * (exp(-h0 / 1.2) - exp(-h1 / 1.2)) / (h1 - h0);
	const vec3 transmittance = exp(-(ATMOSPHERE_RAYLEIGH * rayleigh + ATMOSPHERE_MIE_EXTINCTION * mie) * km);

	float lit = 0.0;
	for (int i = 0; i < 8; i++)
		lit += FogSunMapVisibility(origin + direction * (metres * (float(i) + 0.5) / 8.0));
	const vec3 horizon = normalize(vec3(direction.x, max(direction.y, 0.02), direction.z));
	const vec3 sky = textureLod(samplerCube(u_FogSky, r_LinearSampler), RotateVectorAboutY(u_Scene.EnvironmentMapRotation, horizon), 2.0).rgb
		* u_Scene.EnvironmentMapIntensity;
	// Half of the glow is light scattered more than once, which shadows do not take away.
	return colour * transmittance + sky * (1.0 - transmittance) * mix(0.5, 1.0, lit / 8.0);
}

// A forked bolt drawn as glowing segments: the gap between the view ray and each segment, as an angle.
vec3 BoltPoint(vec3 top, float len, float t, float shape)
{
	const vec3 a = LuxHashCell(ivec3(int(t * 24.0 + 0.5), int(shape), 1)) - 0.5;
	const vec3 b = LuxHashCell(ivec3(int(t * 6.0), int(shape), 2)) - 0.5;
	const vec3 c = LuxHashCell(ivec3(int(t * 6.0) + 1, int(shape), 2)) - 0.5;
	const vec3 wander = mix(b, c, fract(t * 6.0)) * 0.22 + a * 0.05;
	return top + vec3(wander.x * len, -t * len, wander.z * len) * vec3(min(t * 6.0, 1.0), 1.0, min(t * 6.0, 1.0));
}

// x: angle between the ray and the segment a-b as seen from the ray's origin, y: distance to it along the ray.
vec2 BoltSegment(vec3 origin, vec3 direction, vec3 a, vec3 b)
{
	const vec3 u = b - a, w = a - origin;
	const float along = dot(direction, u), uu = dot(u, u);
	const float s = clamp((dot(direction, w) * along - dot(w, u)) / max(uu - along * along, 1e-4), 0.0, 1.0);
	const float t = max(dot(w + u * s, direction), 1.0);
	return vec2(length(w + u * s - direction * t) / t, t);
}

vec3 LightningBolt(vec3 origin, vec3 direction, float travel, float pixelAngle)
{
	float glow = 0.0;
	// The trunk, then two thinner forks leaving it a third and two thirds of the way down.
	for (int fork = 0; fork < 3; fork++)
	{
		const float shape = u_Fog.BoltColour.w + float(fork) * 37.0;
		const float start = float(fork) / 3.0;
		const float len = u_Fog.Bolt.w * (fork == 0 ? 1.0 : 0.3);
		const vec3 top = fork == 0 ? u_Fog.Bolt.xyz : BoltPoint(u_Fog.Bolt.xyz, u_Fog.Bolt.w, start, u_Fog.BoltColour.w);
		const vec3 side = vec3(fork == 1 ? 0.6 : -0.6, 0.0, 0.0) * len;
		vec3 previous = top;
		for (int i = 1; i <= 24; i++)
		{
			const float t = float(i) / 24.0;
			const vec3 next = fork == 0 ? BoltPoint(top, len, t, shape) : BoltPoint(top, len, t, shape) + side * t;
			const vec2 hit = BoltSegment(origin, direction, previous, next);
			previous = next;
			if (hit.y > travel)
				continue;
			const float core = 1.0 - smoothstep(0.5 * pixelAngle, 1.8 * pixelAngle, hit.x);
			const float halo = 0.06 * exp(-hit.x / (8.0 * pixelAngle));
			glow = max(glow, (core + halo) * (fork == 0 ? 1.0 : 0.35 * (1.0 - t)));
		}
	}
	return u_Fog.BoltColour.rgb * glow;
}

void main()
{
	const ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	const ivec2 size = imageSize(o_FogResult);
	if (any(greaterThanEqual(pixel, size)))
		return;

	const vec2 uv = (vec2(pixel) + 0.5) / vec2(size);
	const vec3 unit = FogViewPosition(uv, 1.0); // metres along the ray per metre of view depth
	const float stretch = length(unit);
	const float deviceDepth = texelFetch(u_FogDepth, pixel, 0).r;
	float travel = u_Fog.FarRange.x; // sky
	if (deviceDepth > 1e-6)
		travel = min(travel, LinearizeDeviceDepth(deviceDepth) * stretch);

	// Where clouds cover the pixel, the fog ends at the cloud rather than at what is behind it.
	const ivec2 cloudTexel = ivec2(uv * vec2(textureSize(u_FogClouds, 0)));
	const float cloudTransmittance = texelFetch(u_FogClouds, cloudTexel, 0).a;
	if (cloudTransmittance < 0.999)
		travel = mix(min(texelFetch(u_FogCloudDistance, cloudTexel, 0).r, travel), travel, cloudTransmittance);

	const float depth = travel / stretch;
	const float w = clamp(FogDepthSlice(depth), 0.0, 1.0) * float(FOG_GRID.z);
	// Texel z holds the light up to the far face of slice z; in front of the first face it fades to nothing.
	vec4 fog = textureLod(sampler3D(u_FogIntegrated, r_LinearSampler), vec3(uv, (w - 0.5) / float(FOG_GRID.z)), 0.0);
	fog = mix(vec4(0.0, 0.0, 0.0, 1.0), fog, clamp(w, 0.0, 1.0));

	// The half-resolution march behind the froxels: of the four nearest texels, weigh those at this pixel's depth.
	if (travel > u_Fog.Medium.w * stretch)
	{
		const ivec2 farSize = textureSize(u_FogFar, 0);
		const vec2 position = (vec2(pixel) - 1.0) * 0.5;
		const ivec2 base = ivec2(floor(position));
		const vec2 f = position - vec2(base);
		const float linear = deviceDepth > 1e-6 ? LinearizeDeviceDepth(deviceDepth) : 1.0e6;
		vec4 sum = vec4(0.0);
		float total = 0.0;
		for (int i = 0; i < 4; i++)
		{
			const ivec2 offset = ivec2(i & 1, i >> 1);
			const ivec2 texel = clamp(base + offset, ivec2(0), farSize - 1);
			const float sampleDevice = texelFetch(u_FogDepth, min(texel * 2 + 1, textureSize(u_FogDepth, 0) - 1), 0).r;
			const float sampleDepth = sampleDevice > 1e-6 ? LinearizeDeviceDepth(sampleDevice) : 1.0e6;
			const vec2 bilinear = mix(1.0 - f, f, vec2(offset));
			const float weight = max(bilinear.x * bilinear.y, 1e-3) * exp(-abs(sampleDepth - linear) / linear * 20.0) + 1e-8;
			sum += texelFetch(u_FogFar, texel, 0) * weight;
			total += weight;
		}
		const vec4 far = sum / total;
		fog.rgb += fog.a * far.rgb;
		fog.a *= far.a;
	}

	// The rainbow is as strong as the fog in front of the pixel is thick.
	if (u_Fog.Counts.w > 0.0 && u_Scene.DirectionalLights.Multiplier > 0.0)
		fog.rgb += u_Fog.Counts.w * (1.0 - fog.a) * u_Scene.DirectionalLights.Radiance * u_Scene.DirectionalLights.Multiplier
			* FogRainbow(normalize(mat3(u_Camera.InverseViewMatrix) * unit), u_Scene.DirectionalLights.Direction);

	vec4 scene = texelFetch(u_FogScene, pixel, 0);
	if (u_Fog.Aerial.x > 0.0 && deviceDepth > 1e-6)
		scene.rgb = mix(scene.rgb, AerialPerspective(scene.rgb, normalize(mat3(u_Camera.InverseViewMatrix) * unit),
			LinearizeDeviceDepth(deviceDepth) * stretch), cloudTransmittance);
	scene.rgb = scene.rgb * fog.a + fog.rgb;
	if (any(greaterThan(u_Fog.BoltColour.rgb, vec3(0.0))))
	{
		const float pixelAngle = 2.0 / (float(size.y) * abs(u_Camera.ProjectionMatrix[1][1]));
		// The fog dims the bolt only partly: much of its glow comes through.
		scene.rgb += mix(fog.a, 1.0, 0.5) * LightningBolt(u_Camera.InverseViewMatrix[3].xyz,
			normalize(mat3(u_Camera.InverseViewMatrix) * unit), travel, pixelAngle);
	}
	imageStore(o_FogResult, pixel, scene);
}

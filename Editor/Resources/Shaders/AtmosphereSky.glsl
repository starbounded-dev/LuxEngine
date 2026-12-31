#version 450 core
#pragma stage : comp
#include <Atmosphere.glslh>
#include <EnvironmentMapping.glslh>
#include <Samplers.glslh>

// The clear sky seen from just above the ground, without the sun's disc. The disc is smaller than a
// texel here and its light is the scene's directional light; Skybox.glsl draws it at screen resolution.
// Written twice: the box-mipped source of the filtering passes, and mip 0 of the filtered map.

layout(binding = 0, rgba16f) restrict writeonly uniform image2DArray o_Source;
layout(binding = 1, rgba16f) restrict writeonly uniform image2DArray o_Filtered;
layout(binding = 2) uniform texture2D u_MultiScattering;

layout(push_constant) uniform Uniforms
{
	vec3 SunDirection; // towards the sun
	float Turbidity;
	float Airglow; // artistic night floor must never be scaled by the sun in lux
} u_Uniforms;

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
void main()
{
	vec3 direction = GetCubeMapTexCoord(vec2(imageSize(o_Source).xy));
	vec3 sunDirection = u_Uniforms.SunDirection;
	float haze = AtmosphereHaze(u_Uniforms.Turbidity);

	const float height = ATMOSPHERE_VIEW_HEIGHT;
	const float radius = ATMOSPHERE_GROUND_RADIUS + height;
	float mu = direction.y;
	float cosTheta = dot(direction, sunDirection);
	float rayleighPhase = RayleighPhase(cosTheta);
	float miePhase = CornetteShanksPhase(cosTheta);

	float groundDistance = AtmosphereDistanceToGround(height, mu);
	float distance = groundDistance > 0.0 ? groundDistance : AtmosphereDistanceToTop(height, mu);

	vec3 radiance = vec3(0.0);
	vec3 throughput = vec3(1.0);
	float previous = 0.0;
	for (int i = 0; i < ATMOSPHERE_VIEW_STEPS; i++)
	{
		float next = float(i + 1) / float(ATMOSPHERE_VIEW_STEPS);
		next *= next;
		float t = 0.5 * (previous + next) * distance;
		float stepLength = (next - previous) * distance;
		previous = next;

		float h = AtmosphereHeightAlong(height, mu, t);
		float sunMu = clamp((radius * sunDirection.y + t * cosTheta) / (ATMOSPHERE_GROUND_RADIUS + h), -1.0, 1.0);
		AtmosphereSample medium = SampleAtmosphere(h, haze);
		vec3 stepTransmittance = exp(-medium.Extinction * stepLength);

		vec3 scattered = AtmosphereSunTransmittance(h, sunMu, haze) * (medium.Rayleigh * rayleighPhase + medium.Mie * miePhase);
		scattered += SampleLinearLOD(u_MultiScattering, AtmosphereMultiScatteringUV(h, sunMu), 0.0).rgb * (medium.Rayleigh + medium.Mie);

		radiance += throughput * scattered * (1.0 - stepTransmittance) / max(medium.Extinction, vec3(1e-9));
		throughput *= stepTransmittance;
	}

	if (groundDistance > 0.0)
	{
		float sunMu = clamp((radius * sunDirection.y + groundDistance * cosTheta) / ATMOSPHERE_GROUND_RADIUS, -1.0, 1.0);
		vec3 lit = AtmosphereSunTransmittance(0.0, sunMu, haze) * max(sunMu, 0.0) / PI;
		lit += SampleLinearLOD(u_MultiScattering, AtmosphereMultiScatteringUV(0.0, sunMu), 0.0).rgb;
		radiance += throughput * lit * ATMOSPHERE_GROUND_ALBEDO;
	}

	radiance *= ATMOSPHERE_SUN_ILLUMINANCE;

	// Starlight and airglow: without them the sky is pure black once the sun is well down.
	float night = 1.0 - smoothstep(-0.2, 0.05, sunDirection.y);
	radiance += u_Uniforms.Airglow * night * mix(vec3(0.012, 0.020, 0.040), vec3(0.004, 0.006, 0.011), abs(mu));

	ivec3 texel = ivec3(gl_GlobalInvocationID);
	imageStore(o_Source, texel, vec4(radiance, 1.0));
	imageStore(o_Filtered, texel, vec4(radiance, 1.0));
}

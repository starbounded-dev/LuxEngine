#version 450 core
#pragma stage : comp
#include <Atmosphere.glslh>

// Light that has scattered twice or more, per unit of scattering, for a sun of illuminance 1.
// Axes: cosine of the sun angle, square root of the height (AtmosphereMultiScatteringUV).

layout(binding = 0, rgba16f) restrict writeonly uniform image2D o_MultiScattering;

layout(push_constant) uniform Uniforms
{
	float Turbidity;
} u_Uniforms;

const int DIRECTIONS = 64;
const int STEPS = 20;

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
void main()
{
	vec2 uv = (vec2(gl_GlobalInvocationID.xy) + 0.5) / vec2(imageSize(o_MultiScattering));
	float sunMu = uv.x * 2.0 - 1.0;
	float height = max(uv.y * uv.y * ATMOSPHERE_THICKNESS, 1e-3);
	float haze = AtmosphereHaze(u_Uniforms.Turbidity);
	vec3 sunDirection = vec3(sqrt(max(1.0 - sunMu * sunMu, 0.0)), sunMu, 0.0);
	float radius = ATMOSPHERE_GROUND_RADIUS + height;

	vec3 secondOrder = vec3(0.0); // light arriving after one more bounce
	vec3 transfer = vec3(0.0);    // share of isotropic light that one bounce sends back here

	for (int d = 0; d < DIRECTIONS; d++)
	{
		// Fibonacci sphere.
		float mu = 1.0 - 2.0 * (float(d) + 0.5) / float(DIRECTIONS);
		float ring = sqrt(max(1.0 - mu * mu, 0.0));
		float phi = PI * (1.0 + sqrt(5.0)) * (float(d) + 0.5);
		vec3 direction = vec3(cos(phi) * ring, mu, sin(phi) * ring);
		float cosTheta = dot(direction, sunDirection);

		float groundDistance = AtmosphereDistanceToGround(height, mu);
		float distance = groundDistance > 0.0 ? groundDistance : AtmosphereDistanceToTop(height, mu);

		vec3 throughput = vec3(1.0);
		float previous = 0.0;
		for (int i = 0; i < STEPS; i++)
		{
			float next = float(i + 1) / float(STEPS);
			next *= next;
			float t = 0.5 * (previous + next) * distance;
			float stepLength = (next - previous) * distance;
			previous = next;

			float h = AtmosphereHeightAlong(height, mu, t);
			float sunMuHere = clamp((radius * sunMu + t * cosTheta) / (ATMOSPHERE_GROUND_RADIUS + h), -1.0, 1.0);
			AtmosphereSample medium = SampleAtmosphere(h, haze);
			vec3 scattering = medium.Rayleigh + medium.Mie;
			vec3 stepTransmittance = exp(-medium.Extinction * stepLength);
			vec3 gathered = throughput * scattering * (1.0 - stepTransmittance) / max(medium.Extinction, vec3(1e-9));

			secondOrder += gathered * AtmosphereSunTransmittance(h, sunMuHere, haze) / (4.0 * PI);
			transfer += gathered;
			throughput *= stepTransmittance;
		}

		if (groundDistance > 0.0)
		{
			float sunMuGround = (radius * sunMu + groundDistance * cosTheta) / ATMOSPHERE_GROUND_RADIUS;
			secondOrder += throughput * AtmosphereSunTransmittance(0.0, sunMuGround, haze) * max(sunMuGround, 0.0) * ATMOSPHERE_GROUND_ALBEDO / PI;
		}
	}

	secondOrder /= float(DIRECTIONS);
	transfer /= float(DIRECTIONS);
	// The remaining bounces are a geometric series.
	imageStore(o_MultiScattering, ivec2(gl_GlobalInvocationID.xy), vec4(secondOrder / max(1.0 - transfer, vec3(0.05)), 1.0));
}

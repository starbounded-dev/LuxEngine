// Skybox shader

#version 450 core
#pragma stage : vert
#include <Buffers.glslh>

layout(location = 0) in vec3 a_Position;
layout(location = 1) in vec2 a_TexCoord;

layout(location = 0) out vec3 v_Position;

void main()
{
	vec4 position = vec4(a_Position.xy, 0.0, 1.0);
	gl_Position = position;

	// Perspective: the unprojected far-plane point is a direction. Orthographic views look along
	// one axis, so the whole sky is the camera's forward direction.
	if (u_Camera.IsOrthographic != 0)
		v_Position = -u_Camera.InverseViewMatrix[2].xyz;
	else
	{
		// Relative to the camera: the far point itself is a direction only from the world origin, and
		// used as one it makes the sky slide as the camera travels.
		vec4 farPoint = u_Camera.InverseViewProjectionMatrix * position;
		v_Position = farPoint.xyz - u_Camera.InverseViewMatrix[3].xyz * farPoint.w;
	}
}

#version 450 core
#pragma stage : frag

#include <Atmosphere.glslh>
#include <LuxNoise.glslh>
#include <Samplers.glslh>

layout(location = 0) out vec4 finalColor;

layout (set = 0, binding = 1) uniform textureCube u_Texture;

layout (push_constant) uniform Uniforms
{
	float TextureLod;
	float Intensity;
	float Rotation; // degrees about +Y, matching the IBL rotation in the lighting passes
	float SunDiscRadiance; // 0: this sky has no sun of its own
	vec3 SunDirection; // towards the sun, in the sky's own space
	float Turbidity;
	vec3 MoonDirection; // towards the moon, world space
	float MoonSize; // radians across; 0: no moon
	float Stars;
	float SunRadius; // radians
} u_Uniforms;

layout (location = 0) in vec3 v_Position;

// One star in about 1 of 300 cells of a grid on the sphere, a pixel or two wide whatever the resolution.
float StarField(vec3 direction)
{
	const float grid = 250.0;
	const float pixel = length(fwidth(direction));
	const vec3 cell = floor(direction * grid);
	const vec3 hash = LuxHashCell(ivec3(cell));
	if (hash.x < 0.99)
		return 0.0;
	const vec3 star = normalize((cell + 0.25 + 0.5 * LuxHashCell(ivec3(cell) + 7919)) / grid);
	return (0.15 + 3.0 * hash.y * hash.y * hash.y) * (1.0 - smoothstep(0.5 * pixel, 1.4 * pixel, distance(direction, star)));
}

void main()
{
	vec3 direction = normalize(RotateVectorAboutY(u_Uniforms.Rotation, v_Position));
	vec3 radiance = SampleLinearLOD(u_Texture, direction, u_Uniforms.TextureLod).rgb;

	float edge = fwidth(distance(direction, u_Uniforms.SunDirection)) / max(u_Uniforms.SunRadius, 1e-6);
	radiance += AtmosphereSunDisc(direction, u_Uniforms.SunDirection, u_Uniforms.Turbidity, u_Uniforms.SunDiscRadiance, edge, u_Uniforms.SunRadius);

	finalColor.rgb = radiance * u_Uniforms.Intensity;

	const vec3 view = normalize(v_Position);
	float moonCover = 0.0;
	if (u_Uniforms.MoonSize > 0.0)
	{
		// Position on the disc, -1..1 both ways.
		const vec3 moon = normalize(u_Uniforms.MoonDirection);
		const vec3 right = normalize(cross(moon, abs(moon.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0)));
		const vec2 disc = vec2(dot(view, right), dot(view, cross(right, moon))) / (0.5 * u_Uniforms.MoonSize);
		const float r = length(disc);
		moonCover = dot(view, moon) > 0.0 ? 1.0 - smoothstep(1.0 - fwidth(r), 1.0 + fwidth(r), r) : 0.0;
		// Darker seas, and a little limb darkening.
		const float seas = smoothstep(-0.1, 0.35, LuxGradientNoise(vec3(disc * 2.2, 3.7)) + 0.5 * LuxGradientNoise(vec3(disc * 5.0, 9.1)));
		const float shade = mix(1.0, 0.55, seas) * mix(0.75, 1.0, sqrt(max(1.0 - r * r, 0.0)));
		finalColor.rgb = mix(finalColor.rgb, vec3(0.85, 0.88, 0.95) * shade, moonCover);
	}
	if (u_Uniforms.Stars > 0.0)
		finalColor.rgb += u_Uniforms.Stars * StarField(view) * (1.0 - moonCover) * smoothstep(0.0, 0.2, view.y);
	// Preserve chromaticity if a physical illuminance would overflow the half-float target.
	float peak = max(finalColor.r, max(finalColor.g, finalColor.b));
	finalColor.rgb *= 65504.0 / max(peak, 65504.0);
	finalColor.a = 1.0f;
}

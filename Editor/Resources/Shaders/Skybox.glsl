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
} u_Uniforms;

layout (location = 0) in vec3 v_Position;

void main()
{
	vec3 direction = normalize(RotateVectorAboutY(u_Uniforms.Rotation, v_Position));
	vec3 radiance = SampleLinearLOD(u_Texture, direction, u_Uniforms.TextureLod).rgb;

	float edge = fwidth(distance(direction, u_Uniforms.SunDirection) / radians(0.35));
	radiance += AtmosphereSunDisc(direction, u_Uniforms.SunDirection, u_Uniforms.Turbidity, u_Uniforms.SunDiscRadiance, edge);

	finalColor.rgb = radiance * u_Uniforms.Intensity;
	finalColor.a = 1.0f;
}

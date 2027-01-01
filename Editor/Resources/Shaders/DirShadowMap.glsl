// Shadow Map shader

#version 450 core
#pragma stage : vert

#include <Buffers.glslh>
#include <Sway.glslh>

layout(location = 0) in vec3 a_Position;
layout(location = 1) in vec4 a_QTangent; // tangent frame, QTangent.glslh
layout(location = 2) in vec2 a_TexCoord;

layout (push_constant) uniform PushConstants
{
	uint ObjectIndexBase;
	uint Cascade;
	uint _pad0;
	uint _pad1;
} u_PushConstants;

void main()
{
	uint objectIndex = u_PushConstants.ObjectIndexBase + gl_InstanceIndex;
	mat4 transform = GetInstanceTransform(objectIndex);
	vec4 worldPosition = LuxSway(objectIndex, transform[3].xyz, transform * vec4(a_Position, 1.0));
	gl_Position = u_DirShadow.DirLightMatrices[u_PushConstants.Cascade] * worldPosition;
}

#version 450 core
#pragma stage : frag

void main()
{
	// TODO: Check for alpha in texture
}

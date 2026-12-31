// Pre-depth shader: depth only. Cutout draws take PreDepth_Masked instead, which alpha-tests; this one
// reads no material and discards only while a mesh fades between levels of detail.

#version 450 core
#pragma stage : vert

#include <Buffers.glslh>
#include <Sway.glslh>

// Vertex buffer
layout(location = 0) in vec3 a_Position;
layout(location = 1) in vec4 a_QTangent; // tangent frame, QTangent.glslh
layout(location = 2) in vec2 a_TexCoord;

layout(push_constant) uniform PushConstants
{
	uint ObjectIndexBase;
	uint _pad0;
	uint _pad1;
	uint _pad2;
} u_PushConstants;

// Make sure both shaders compute the exact same answer(PBR shader).
// We need to have the same exact calculations to produce the gl_Position value (eg. matrix multiplications).
precise invariant gl_Position;

layout(location = 0) flat out uint OutputObjectIndex;

void main()
{
	uint objectIndex = u_PushConstants.ObjectIndexBase + gl_InstanceIndex;
	mat4 transform = GetInstanceTransform(objectIndex);
	OutputObjectIndex = objectIndex;
	vec4 worldPosition = LuxSway(objectIndex, transform[3].xyz, transform * vec4(a_Position, 1.0));

	gl_Position = u_Camera.ViewProjectionMatrix * worldPosition;
}

#version 450 core
#pragma stage : frag

#include <Buffers.glslh>
#include <LODFade.glslh>

layout(location = 0) flat in uint InputObjectIndex;

void main()
{
	LuxDiscardLODFade(GetInstanceLODFade(InputObjectIndex));
}

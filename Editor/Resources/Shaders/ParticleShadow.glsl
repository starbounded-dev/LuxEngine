// Mesh particles into one cascade of the sun's shadow map, or one tile of the spot and point light atlas, after ParticleSimulate.glsl has moved them.

#version 450 core
#pragma stage : vert
#include <Buffers.glslh>
#include <ParticleRecords.glslh>
#include <ParticleGraph.glslh>

// PackedVertex.
layout(location = 0) in vec3 a_Position;
layout(location = 1) in vec4 a_QTangent;
layout(location = 2) in vec2 a_TexCoord;

layout(push_constant) uniform Batch
{
	vec4 Ring;          // x region base, y first ring slot, z ring size, w cascade, or -1 - atlas tile
	vec4 Transform[3];  // the submesh's transform, by rows
} u_Batch;

layout(std430, set = 1, binding = 231) readonly buffer ParticleState
{
	vec4 Data[];
} b_State;

#include <ParticleMeshVertex.glslh>

void main()
{
	ParticleMeshVertex v;
	// A particle faded below half is not drawn, so it casts nothing either.
	if (!PlaceParticleMesh(uint(u_Batch.Ring.x), uint(u_Batch.Ring.y), uint(u_Batch.Ring.z), u_Batch.Transform, a_Position, v) || v.Color.a < 0.5)
	{
		gl_Position = vec4(0.0);
		return;
	}
	int target = int(u_Batch.Ring.w);
	mat4 light = target >= 0 ? u_DirShadow.DirLightMatrices[target] : u_SpotLightMatrices.Mats[-1 - target];
	gl_Position = light * vec4(v.World, 1.0);
}

#version 450 core
#pragma stage : frag

void main()
{
}

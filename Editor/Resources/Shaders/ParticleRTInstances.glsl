// Mesh particles for the path tracer: one ray tracing instance per ring slot alive, after ParticleSimulate.glsl has moved
// them. Writes what RayTracingScene writes on the CPU for everything else: the shader's instance row and the TLAS row.

#version 450 core
#pragma stage : comp
#include <Buffers.glslh>
#include <ParticleRecords.glslh>
#include <ParticleGraph.glslh>

layout(local_size_x = 64) in;

layout(std430, set = 1, binding = 231) readonly buffer ParticleState
{
	vec4 Data[];
} b_State;

// RayInstanceData.glslh's RTInstances, written.
struct RTInstanceRow
{
	vec4 NormalRow0;
	vec4 NormalRow1;
	vec4 NormalRow2;
	vec4 WorldRow0;
	vec4 WorldRow1;
	vec4 WorldRow2;
	uvec4 Info;
	vec4 AlbedoMetal;
	vec4 EmissionRough;
};
layout(std430, set = 1, binding = 63) writeonly buffer RTInstances { RTInstanceRow Data[]; } b_Instances;

// nri::TopLevelInstance, 16 words each.
layout(std430, set = 1, binding = 226) writeonly buffer ParticleTLASRows { uint Data[]; } b_Rows;

layout(push_constant) uniform Batch
{
	uvec4 Ring;        // region base, first ring slot, slots alive, ring size
	vec4 Transform[3]; // the submesh's transform, by rows
	uvec4 Out;         // first TLAS row, first instance id, TopLevelInstance words 12 and 13
	uvec4 Geometry;    // BLAS address (low, high), first vertex, first index
	vec4 Surface;      // roughness, metalness, bindless texture (negative: none)
} u_Batch;

#define PARTICLE_MESH_INSTANCE gl_GlobalInvocationID.x
#include <ParticleMeshVertex.glslh>

void main()
{
	uint i = gl_GlobalInvocationID.x;
	if (i >= u_Batch.Ring.z)
		return;
	uint row = (u_Batch.Out.x + i) * 16u;
	uint id = u_Batch.Out.y + i;
	int textureIndex = int(u_Batch.Surface.z);

	ParticleMeshVertex v;
	bool alive = PlaceParticleMesh(u_Batch.Ring.x, u_Batch.Ring.y, u_Batch.Ring.w, u_Batch.Transform, vec3(0.0), v);
	// As the raster pass: a particle faded below half is not drawn (a textured one is tested at each hit).
	alive = alive && v.Size > 1e-5 && (textureIndex >= 0 || v.Color.a >= 0.5);
	mat3 linear = mat3(1.0);
	vec3 translation = vec3(0.0);
	if (alive)
	{
		mat3 mesh = mat3(v.Mesh);
		for (int c = 0; c < 3; c++)
			linear[c] = v.Frame * Turn(mesh[c] * v.Size, v.Axis, v.Sine, v.Cosine);
		translation = v.Position + v.Frame * Turn(v.Mesh[3].xyz * v.Size, v.Axis, v.Sine, v.Cosine);
		alive = abs(determinant(linear)) > 1e-18;
	}

	// An instance with no acceleration structure is inactive: rays never see it.
	for (uint w = 0u; w < 16u; w++)
		b_Rows.Data[row + w] = 0u;
	if (!alive)
		return;

	mat3 normals = inverse(linear); // its columns are the rows of the inverse transpose
	vec4 world0 = vec4(linear[0].x, linear[1].x, linear[2].x, translation.x);
	vec4 world1 = vec4(linear[0].y, linear[1].y, linear[2].y, translation.y);
	vec4 world2 = vec4(linear[0].z, linear[1].z, linear[2].z, translation.z);
	for (uint c = 0u; c < 4u; c++)
	{
		b_Rows.Data[row + c] = floatBitsToUint(world0[c]);
		b_Rows.Data[row + 4u + c] = floatBitsToUint(world1[c]);
		b_Rows.Data[row + 8u + c] = floatBitsToUint(world2[c]);
	}
	b_Rows.Data[row + 12u] = u_Batch.Out.z | (id & 0xffffffu);
	b_Rows.Data[row + 13u] = u_Batch.Out.w;
	b_Rows.Data[row + 14u] = u_Batch.Geometry.x;
	b_Rows.Data[row + 15u] = u_Batch.Geometry.y;

	// Info.w marks a particle (PT_PARTICLE) and holds its texture. AlbedoMetal keeps the color unclamped, above 1 glows,
	// and EmissionRough.x its alpha: PathTraceCommon.glslh applies the texture first.
	uint textureBits = textureIndex >= 0 ? uint(textureIndex) : 0x7ffffffeu;
	b_Instances.Data[id] = RTInstanceRow(vec4(normals[0], 0.0), vec4(normals[1], 0.0), vec4(normals[2], 0.0), world0, world1, world2,
		uvec4(u_Batch.Geometry.z, u_Batch.Geometry.w, 0xffffffffu, 0x80000000u | textureBits),
		vec4(v.Color.rgb, u_Batch.Surface.y), vec4(v.Color.a, 0.0, 0.0, u_Batch.Surface.x));
}

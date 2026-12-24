// Merged draws: copies the culls' indirect commands into runs that share one multi-draw, moved into
// the shared geometry pool. One entry writes the command at its own index.
#version 450 core
#pragma stage : comp

// x source command, y added to firstIndex, z added to vertexOffset, w added to firstInstance.
// Mirrors SceneRenderer::MergedDrawEntry.
layout(std430, set = 1, binding = 234) readonly buffer MergedDrawEntries
{
	uvec4 Entries[];
} r_Entries;

layout(std430, set = 1, binding = 4) readonly buffer IndirectDrawCommands
{
	uint Data[];
} r_Commands;

layout(std430, set = 1, binding = 235) writeonly buffer MergedDrawCommands
{
	uint Data[];
} o_Commands;

layout(push_constant) uniform PushConstants
{
	uint FirstEntry;
	uint EntryCount;
} u_PushConstants;

layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;
void main()
{
	if (gl_GlobalInvocationID.x >= u_PushConstants.EntryCount)
		return;

	const uint index = u_PushConstants.FirstEntry + gl_GlobalInvocationID.x;
	const uvec4 entry = r_Entries.Entries[index];
	const uint source = entry.x * 5u;
	const uint target = index * 5u;
	// DrawIndexedIndirectCommand: indexCount, instanceCount, firstIndex, vertexOffset, firstInstance.
	o_Commands.Data[target + 0u] = r_Commands.Data[source + 0u];
	o_Commands.Data[target + 1u] = r_Commands.Data[source + 1u];
	o_Commands.Data[target + 2u] = r_Commands.Data[source + 2u] + entry.y;
	o_Commands.Data[target + 3u] = r_Commands.Data[source + 3u] + entry.z;
	o_Commands.Data[target + 4u] = r_Commands.Data[source + 4u] + entry.w;
}

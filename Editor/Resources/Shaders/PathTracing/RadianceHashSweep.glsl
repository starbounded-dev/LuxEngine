// --------------------------------------------------------------
// -- Lux radiance cache: age one slice of the hash table        --
// --------------------------------------------------------------
//
// Cells keep a bounded number of samples, so new light replaces old light, and cells no path has reached for a while are freed.
// See RadianceHash.glslh.
//
#version 460 core
#pragma stage : comp

layout(local_size_x = 256, local_size_y = 1, local_size_z = 1) in;

#include <RadianceHash.glslh>

layout(push_constant) uniform RadianceHashSweepPush
{
	uvec4 FirstLimitClear; // x: first entry, y: largest sample count to keep, z: 1 = free every entry
} u_Push;

const uint IDLE_SWEEPS = 64u;

void main()
{
	const uint index = u_Push.FirstLimitClear.x + gl_GlobalInvocationID.x;
	if (index >= uint(b_RadianceHash.Entries.length()))
		return;
	RadianceHashEntry entry = b_RadianceHash.Entries[index];
	if (u_Push.FirstLimitClear.z != 0u)
	{
		b_RadianceHash.Entries[index] = RadianceHashEntry(0u, 0u, 0u, 0u, 0u, 0u);
		return;
	}
	if (entry.Key == 0u)
		return;

	const uint idle = entry.Samples == (entry.Seen & 0xffffffu) ? (entry.Seen >> 24u) + 1u : 0u;
	if (idle >= IDLE_SWEEPS)
	{
		b_RadianceHash.Entries[index] = RadianceHashEntry(0u, 0u, 0u, 0u, 0u, 0u);
		return;
	}
	if (entry.Samples > u_Push.FirstLimitClear.y)
	{
		const float keep = float(u_Push.FirstLimitClear.y) / float(entry.Samples);
		entry.R = uint(float(entry.R) * keep);
		entry.G = uint(float(entry.G) * keep);
		entry.B = uint(float(entry.B) * keep);
		entry.Samples = u_Push.FirstLimitClear.y;
	}
	entry.Seen = min(entry.Samples, 0xffffffu) | (idle << 24u);
	b_RadianceHash.Entries[index] = entry;
}

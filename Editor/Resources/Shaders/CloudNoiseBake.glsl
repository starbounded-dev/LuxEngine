#version 460 core
#pragma stage : comp

layout(local_size_x = 4, local_size_y = 4, local_size_z = 4) in;

#include <LuxNoise.glslh>

layout(r8, set = 1, binding = 244) uniform writeonly image3D o_CloudNoise;

void main()
{
	const ivec3 size = imageSize(o_CloudNoise);
	const ivec3 texel = ivec3(gl_GlobalInvocationID);
	// Base period 2 and 5 octaves top out at 32 cells, which 64 texels can still hold.
	const float noise = LuxPeriodicFbm((vec3(texel) + 0.5) / vec3(size), 2, 5);
	imageStore(o_CloudNoise, texel, vec4(noise));
}

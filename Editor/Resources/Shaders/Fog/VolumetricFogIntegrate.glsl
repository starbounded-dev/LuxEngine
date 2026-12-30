#version 460 core
#pragma stage : comp
#extension GL_EXT_samplerless_texture_functions : require

// Volumetric fog, step 3: march each column front to back. A texel holds the in-scattered light and the
// transmittance from the camera to the far face of its slice.

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#include <Buffers.glslh>
#include <VolumetricFog.glslh>

layout(set = 1, binding = 310) uniform texture3D u_FogScatter;
layout(rgba16f, set = 1, binding = 311) uniform writeonly image3D o_FogIntegrated;

void main()
{
	const uvec2 column = gl_GlobalInvocationID.xy;
	if (any(greaterThanEqual(column, FOG_GRID.xy)))
		return;

	// Metres travelled along this column's ray per metre of view depth.
	const vec3 unit = FogViewPosition((vec2(column) + 0.5) / vec2(FOG_GRID.xy), 1.0);
	const float stretch = length(unit);

	vec3 radiance = vec3(0.0);
	float transmittance = 1.0;
	float previous = 0.0; // the first slice also covers the space between the camera and the near depth
	for (uint z = 0u; z < FOG_GRID.z; z++)
	{
		const float depth = FogSliceDepth(float(z + 1u) / float(FOG_GRID.z));
		const float stepLength = (depth - previous) * stretch;
		previous = depth;
		const vec4 s = texelFetch(u_FogScatter, ivec3(column, z), 0);
		const float stepTransmittance = exp(-s.a * stepLength);
		radiance += transmittance * s.rgb * (s.a > 1e-6 ? (1.0 - stepTransmittance) / s.a : stepLength);
		transmittance *= stepTransmittance;
		imageStore(o_FogIntegrated, ivec3(column, z), vec4(radiance, transmittance));
	}
}

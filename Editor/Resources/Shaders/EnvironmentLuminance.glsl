// Box-filtered copy of an environment radiance cube. The path tracer walks its mip chain to importance sample the
// sky; the radiance map's own mips are prefiltered by roughness, which blurs a sun over half a face.
#version 450 core
#pragma stage : comp
#include <EnvironmentMapping.glslh>
#include <Samplers.glslh>

layout(binding = 0, rgba16f) restrict writeonly uniform image2DArray o_CubeMap;
layout(binding = 1) uniform textureCube u_Radiance;

const int TAPS = 16; // per axis: every texel of a 1024 face's mip 0

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
void main()
{
	const vec2 size = vec2(imageSize(o_CubeMap).xy);
	const uint face = gl_GlobalInvocationID.z;
	vec3 sum = vec3(0.0);
	for (int y = 0; y < TAPS; y++)
	{
		for (int x = 0; x < TAPS; x++)
		{
			// GetCubeMapTexCoord's faces, at a point inside the texel.
			const vec2 st = (vec2(gl_GlobalInvocationID.xy) + (vec2(x, y) + 0.5) / float(TAPS)) / size;
			const vec2 uv = 2.0 * vec2(st.x, 1.0 - st.y) - 1.0;
			vec3 d;
			if (face == 0u)      d = vec3(1.0, uv.y, -uv.x);
			else if (face == 1u) d = vec3(-1.0, uv.y, uv.x);
			else if (face == 2u) d = vec3(uv.x, 1.0, -uv.y);
			else if (face == 3u) d = vec3(uv.x, -1.0, uv.y);
			else if (face == 4u) d = vec3(uv.x, uv.y, 1.0);
			else                 d = vec3(-uv.x, uv.y, -1.0);
			sum += textureLod(samplerCube(u_Radiance, r_LinearSampler), d, 0.0).rgb;
		}
	}
	imageStore(o_CubeMap, ivec3(gl_GlobalInvocationID), vec4(sum / float(TAPS * TAPS), 1.0));
}

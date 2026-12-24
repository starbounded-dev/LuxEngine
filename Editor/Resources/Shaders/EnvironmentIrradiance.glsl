#version 450 core
#pragma stage : comp

#include <EnvironmentMapping.glslh>
#include <Samplers.glslh>

// Diffuse irradiance of an environment, divided by pi: the light a white Lambertian surface sends back.
//
// Every texel of a small box-filtered mip is summed with its solid angle, so the result has no
// sampling noise and a small bright sun in a photograph keeps exactly its energy. Random samples of
// the full-size map used to land on such a sun or miss it, which left blotches in the ambient light.

layout(binding = 0, rgba32f) restrict writeonly uniform image2DArray o_IrradianceMap;
layout(binding = 1) uniform textureCube u_RadianceMap; // box-filtered mips, not the roughness-filtered map

layout(push_constant) uniform Uniforms
{
	uint SourceMip;
} u_Uniforms;

layout(local_size_x=8, local_size_y=8, local_size_z=1) in;
void main()
{
	vec3 N = GetCubeMapTexCoord(vec2(imageSize(o_IrradianceMap).xy));
	int faceSize = textureSize(samplerCube(u_RadianceMap, r_PointSampler), int(u_Uniforms.SourceMip)).x;

	vec3 irradiance = vec3(0.0);
	float weight = 0.0;
	for (uint face = 0u; face < 6u; face++)
	{
		for (int y = 0; y < faceSize; y++)
		{
			for (int x = 0; x < faceSize; x++)
			{
				vec2 st = (vec2(x, y) + 0.5) / float(faceSize);
				vec3 toTexel = CubeFaceDirection(face, 2.0 * vec2(st.x, 1.0 - st.y) - 1.0);
				float inverseLength = inversesqrt(dot(toTexel, toTexel));
				float cosTheta = dot(toTexel, N) * inverseLength;
				if (cosTheta <= 0.0)
					continue;

				// Solid angle of a cube texel, up to a constant that the division below removes.
				float texelWeight = cosTheta * inverseLength * inverseLength * inverseLength;
				irradiance += textureLod(samplerCube(u_RadianceMap, r_PointSampler), toTexel, float(u_Uniforms.SourceMip)).rgb * texelWeight;
				weight += texelWeight;
			}
		}
	}

	imageStore(o_IrradianceMap, ivec3(gl_GlobalInvocationID), vec4(irradiance / weight, 1.0));
}

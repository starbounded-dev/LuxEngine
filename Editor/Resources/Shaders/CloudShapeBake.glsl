#version 460 core
#pragma stage : comp

// Bakes one cloud's ellipsoid union into its slab of the shape atlas, so the march and the path tracer read
// density with one fetch instead of looping over ellipsoids. Rebuilt only when the shape changes.

layout(local_size_x = 4, local_size_y = 4, local_size_z = 4) in;

#define CLOUD_SHAPE_BAKE
#include <CloudDensity.glslh>

layout(r8, set = 1, binding = 257) uniform writeonly image3D o_CloudShapeVolume;

layout(push_constant) uniform CloudShapeSettings
{
	uvec4 Target; // cloud index, voxels per side
} u_Bake;

void main()
{
	const uint cloudIndex = u_Bake.Target.x;
	const uint size = u_Bake.Target.y;
	const uvec3 voxel = gl_GlobalInvocationID;
	if (any(greaterThanEqual(voxel, uvec3(size))))
		return;

	const uvec2 range = u_CloudData.Clouds[cloudIndex].Range.xy;
	const float softness = u_CloudData.Clouds[cloudIndex].ExtentsSoftness.w;
	const vec3 position = ((vec3(voxel) + 0.5) / float(size) * 2.0 - 1.0) * u_CloudData.Clouds[cloudIndex].ExtentsSoftness.xyz;
	float shape = 0.0;
	for (uint i = range.x; i < range.x + range.y; i++)
		shape = max(shape, CloudEllipsoidShape(i, softness, position));
	imageStore(o_CloudShapeVolume, ivec3(voxel.xy, voxel.z + u_CloudData.Clouds[cloudIndex].Range.z * size), vec4(shape));
}

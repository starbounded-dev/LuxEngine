#version 460 core
#pragma stage : comp

// Optical depth toward the sun for one cloud, in its local space. The volumes of all clouds are stacked
// along z in one atlas. Rebuilt only when the cloud's shape, medium, scale, rotation or the sun changes.

layout(local_size_x = 4, local_size_y = 4, local_size_z = 4) in;

#include <CloudDensity.glslh>

layout(r16f, set = 1, binding = 251) uniform writeonly image3D o_CloudLightVolume;

layout(push_constant) uniform CloudLightSettings
{
	uvec4 Target;      // cloud index, voxels per side
	vec4 SunDirection; // world, toward the sun
} u_Light;

const int LightSteps = 32;

void main()
{
	const uint cloudIndex = u_Light.Target.x;
	const uint size = u_Light.Target.y;
	const uvec3 voxel = gl_GlobalInvocationID;
	if (any(greaterThanEqual(voxel, uvec3(size))))
		return;

	const mat4 worldToLocal = u_CloudData.Clouds[cloudIndex].WorldToLocal;
	const vec3 extents = u_CloudData.Clouds[cloudIndex].ExtentsSoftness.xyz;
	const vec3 position = ((vec3(voxel) + 0.5) / float(size) * 2.0 - 1.0) * extents;
	const vec3 direction = mat3(worldToLocal) * u_Light.SunDirection.xyz; // t stays in world metres

	// Distance to the box face the ray leaves through.
	const vec3 inverse = 1.0 / mix(direction, vec3(1e-8), lessThan(abs(direction), vec3(1e-8)));
	const vec3 far = max((-extents - position) * inverse, (extents - position) * inverse);
	const float ds = max(min(far.x, min(far.y, far.z)), 0.0) / float(LightSteps);

	float density = 0.0;
	for (int i = 0; i < LightSteps; i++)
		density += SampleCloudDensitySmoothLocal(cloudIndex, position + direction * ((float(i) + 0.5) * ds));

	const VolumeMaterial material = GetCloudMaterial(cloudIndex);
	const float extinction = dot(material.Scattering + material.Absorption, vec3(1.0 / 3.0));
	imageStore(o_CloudLightVolume, ivec3(voxel.xy, voxel.z + u_CloudData.Clouds[cloudIndex].Range.z * size), vec4(density * extinction * ds));
}

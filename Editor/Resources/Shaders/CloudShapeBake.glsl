#version 460 core
#pragma stage : comp

// Bakes one cloud's shape into its slab of the atlas, so the march and the path tracer read density with one fetch.
// The ellipsoids are only the skeleton: they are blended into one body, pushed out of round by noise and covered
// in billows, or the cloud looks like a heap of balls. Rebuilt only when the shape changes.

layout(local_size_x = 4, local_size_y = 4, local_size_z = 4) in;

#define CLOUD_SHAPE_BAKE
#include <CloudDensity.glslh>
#include <LuxNoise.glslh>

layout(r8, set = 1, binding = 257) uniform writeonly image3D o_CloudShapeVolume;

layout(push_constant) uniform CloudShapeSettings
{
	uvec4 Target; // cloud index, voxels per side
} u_Bake;

vec3 WarpNoise(vec3 p)
{
	return vec3(LuxGradientNoise(p), LuxGradientNoise(p + 19.1), LuxGradientNoise(p + 47.7));
}

float Billows(vec3 p)
{
	return max(1.0 - LuxVoronoi(p, 1.0, 0).Distance, 0.0);
}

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
	const vec3 extents = u_CloudData.Clouds[cloudIndex].ExtentsSoftness.xyz;
	float shape = 0.0;
	if (range.y > 0u)
	{
		// The size of the features: a share of the cloud's thinnest side, not too small for a wide flat one.
		const float size0 = max(min(extents.x, min(extents.y, extents.z)) * 0.45, max(extents.x, max(extents.y, extents.z)) * 0.12);
		// Where the noise is read depends on the skeleton, so two seeds do not share their billows.
		const vec3 offset = u_CloudEllipsoidData.Ellipsoids[range.x].Center.xyz / size0 * 7.13;
		const float aboveBase = smoothstep(-extents.y, -extents.y + size0, position.y); // the base stays flat

		const vec3 q = position / (size0 * 1.3) + offset;
		vec3 warp = WarpNoise(q) + 0.5 * WarpNoise(q * 2.1);
		warp.y *= aboveBase;
		const vec3 warped = position + warp * size0 * 0.55;

		// Signed distance to the blended ellipsoids, and the radius nearest the surface (softness is a share of it).
		const float blend = size0 * 0.35;
		float signedDistance = 1.0e9;
		float radius = size0;
		for (uint i = range.x; i < range.x + range.y; i++)
		{
			const GPUCloudEllipsoid ellipsoid = u_CloudEllipsoidData.Ellipsoids[i];
			const vec3 radii = 1.0 / ellipsoid.InvRadii.xyz;
			const float smallest = min(radii.x, min(radii.y, radii.z));
			const float d = (length((warped - ellipsoid.Center.xyz) * ellipsoid.InvRadii.xyz) - 1.0) * smallest;
			const float h = clamp(0.5 + 0.5 * (signedDistance - d) / blend, 0.0, 1.0);
			signedDistance = mix(signedDistance, d, h) - blend * h * (1.0 - h);
			radius = mix(radius, smallest, h);
		}
		const float billows = 0.65 * Billows(position / (size0 * 0.55) + offset) + 0.35 * Billows(position / (size0 * 0.27) + offset);
		signedDistance -= (billows - 0.45) * size0 * 0.7 * (0.3 + 0.7 * aboveBase);

		shape = 1.0 - smoothstep(-max(softness * radius, 0.001), 0.0, signedDistance);
		// Nothing reaches the sides or the top of the box, where it would be cut flat.
		const float side = 1.0 - max(abs(position.x / extents.x), abs(position.z / extents.z));
		shape *= smoothstep(0.0, 0.08, side) * smoothstep(0.0, 0.08, 1.0 - position.y / extents.y);
	}
	imageStore(o_CloudShapeVolume, ivec3(voxel.xy, voxel.z + u_CloudData.Clouds[cloudIndex].Range.z * size), vec4(shape));
}

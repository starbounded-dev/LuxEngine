#version 460 core
#pragma stage : comp

// Refreshes a band of CloudLightCache.glslh's volume.

layout(local_size_x = 8, local_size_y = 8, local_size_z = 4) in;

#include <CloudDensity.glslh>
#include <CloudLayer.glslh>
#include <CloudLightCache.glslh>

layout(rg16f, set = 1, binding = 265) uniform writeonly image3D o_CloudLightCache;

layout(push_constant) uniform CloudLightCacheSettings
{
	vec4 Sun;   // xyz: toward the sun
	uvec4 Band; // x: first row
} u_Cache;

void main()
{
	const uvec3 voxel = gl_GlobalInvocationID + uvec3(0u, u_Cache.Band.x, 0u);
	const uint layerIndex = voxel.z / CloudCacheHeights;
	if (voxel.x >= CloudCacheSize || voxel.y >= CloudCacheSize || layerIndex >= min(u_CloudLayers.Count.x, 3u))
		return;

	const GPUCloudLayer layer = u_CloudLayers.Layers[layerIndex];
	// The copy of this voxel that lies nearest the camera.
	const vec2 offset = layer.WindOffsetStretch.xz;
	vec2 q = (vec2(voxel.xy) + 0.5) / float(CloudCacheSize) * CloudCacheSpan;
	q += round((u_CloudLayers.View.xy + offset - q) / CloudCacheSpan) * CloudCacheSpan;
	const vec2 ground = q - offset;
	const float altitude = layer.Shape.x + (float(voxel.z % CloudCacheHeights) + 0.5) / float(CloudCacheHeights) * layer.Shape.y;
	const vec3 position = vec3(ground.x, altitude - dot(ground, ground) / (2.0 * CloudPlanetRadius), ground.y);

	imageStore(o_CloudLightCache, ivec3(voxel), vec4(CloudLayerSunDepth(layerIndex, position, u_Cache.Sun.xyz),
		CloudLayerSkyDepth(layerIndex, position), 0.0, 0.0));
}

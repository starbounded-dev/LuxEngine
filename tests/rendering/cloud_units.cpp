// Built and run by run_cloud_unit_tests.py: the CPU side of the clouds, with no window and no GPU.

#include "Lux/Renderer/Clouds/CloudGPUData.h"

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <cstdio>

using namespace Lux;

static int s_Failures = 0;

#define CHECK(condition) do { if (!(condition)) { std::printf("FAIL line %d: %s\n", __LINE__, #condition); s_Failures++; } } while (false)

int main()
{
	// The generator: the same seed gives the same cloud, and every ellipsoid stays inside the bounds.
	for (uint32_t seed = 1; seed <= 50; seed++)
	{
		CloudShapeParams params;
		params.Seed = seed;
		params.Extents = { 120.0f, 40.0f + static_cast<float>(seed), 80.0f };
		const std::vector<CloudEllipsoid> shape = GenerateCloudShape(params);
		const std::vector<CloudEllipsoid> again = GenerateCloudShape(params);
		CHECK(!shape.empty() && shape.size() <= params.EllipsoidCount);
		CHECK(shape.size() == again.size());
		for (size_t i = 0; i < shape.size(); i++)
		{
			CHECK(shape[i].Center == again[i].Center && shape[i].Radii == again[i].Radii);
			CHECK(glm::all(glm::lessThanEqual(glm::abs(shape[i].Center) + shape[i].Radii, params.Extents + 1e-3f)));
		}
		params.DropCoreEllipsoids = true;
		CHECK(GenerateCloudShape(params).size() <= shape.size());
	}

	CloudShapeParams params;
	params.EllipsoidCount = 1000;
	CHECK(GenerateCloudShape(params).size() <= MaxCloudEllipsoids);

	// Packing: ranges, per-metre coefficients, clamps, and wind in the cloud's own space.
	SceneRendererCloud cloud;
	cloud.Ellipsoids = std::make_shared<std::vector<CloudEllipsoid>>(3, CloudEllipsoid{ glm::vec3(1.0f), glm::vec3(2.0f, 4.0f, 0.0f) });
	cloud.Transform = glm::rotate(glm::mat4(1.0f), glm::radians(90.0f), glm::vec3(0.0f, 1.0f, 0.0f));
	cloud.Wind = { 10.0f, 0.0f, 0.0f };
	cloud.Softness = 0.0f;
	cloud.Material.DensityScale = 2.0f;
	cloud.Material.ScatteringStrength = 0.5f;
	cloud.Material.Anisotropy = 3.0f;

	std::vector<GPUCloudEllipsoid> ellipsoids(5);
	const GPUCloud packed = PackCloud(cloud, 2.0f, 7, ellipsoids);
	CHECK(packed.Range == glm::uvec4(5u, 3u, 7u, 0u));
	CHECK(ellipsoids.size() == 8);
	CHECK(ellipsoids[5].InvRadii.x == 0.5f && std::isfinite(ellipsoids[5].InvRadii.z));
	CHECK(packed.ScatteringAnisotropy.x == 1.0f && packed.ScatteringAnisotropy.w == 0.95f);
	CHECK(packed.ExtentsSoftness.w > 0.0f);
	// World +X is local +Z after a 90 degree turn about +Y, and the lookup moves against the wind.
	CHECK(glm::length(glm::vec3(packed.WindOffsetShadowScale) - glm::vec3(0.0f, 0.0f, -20.0f)) < 1e-3f);

	std::printf(s_Failures ? "%d check(s) failed\n" : "PASS: cloud generator and packing\n", s_Failures);
	return s_Failures ? 1 : 0;
}

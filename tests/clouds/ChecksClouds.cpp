// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

// Headless checks for volumetric clouds: the shape generator and the component's scene round trip, copy and
// duplicate. Built and run by tests/clouds/run_cloud_checks.py.
//
//   ChecksClouds <outdir>

#include "Lux/Core/Base.h"
#include "Lux/Core/Log.h"
#include "Lux/Project/Project.h"
#include "Lux/Project/ProjectSerializer.h"
#include "Lux/Renderer/FrameRenderPacket.h"
#include "Lux/Renderer/Renderer2D.h"
#include "Lux/Scene/Components.h"
#include "Lux/Scene/Entity.h"
#include "Lux/Scene/Prefab.h"
#include "Lux/Scene/Scene.h"
#include "Lux/Scene/SceneSerializer.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

bool g_ApplicationRunning = true;

namespace Lux {

	// Every Scene builds a Renderer2D, which needs a GPU device; this tool has none. Linked with
	// /FORCE:MULTIPLE so these replace the engine's definitions.
	Renderer2D::Renderer2D(const Renderer2DSpecification& specification)
		: m_Specification(specification), c_MaxVertices(0), c_MaxIndices(0), c_MaxLineVertices(0), c_MaxLineIndices(0)
	{
	}

	Renderer2D::~Renderer2D()
	{
	}

}

using namespace Lux;

namespace {

	int s_Failures = 0;

	void Check(bool condition, const std::string& what)
	{
		std::printf("%s %s\n", condition ? "[ OK ]" : "[FAIL]", what.c_str());
		if (!condition)
			s_Failures++;
	}

	bool Same(const std::vector<CloudEllipsoid>& a, const std::vector<CloudEllipsoid>& b)
	{
		if (a.size() != b.size())
			return false;
		for (size_t i = 0; i < a.size(); i++)
		{
			if (a[i].Center != b[i].Center || a[i].Radii != b[i].Radii)
				return false;
		}
		return true;
	}

	void CheckShape()
	{
		CloudShapeParams params;
		const auto first = GenerateCloudShape(params);
		Check(!first.empty() && first.size() <= params.EllipsoidCount, "a default cloud has ellipsoids, no more than asked");
		Check(Same(first, GenerateCloudShape(params)), "the same parameters give the same cloud");
		params.Seed = 2;
		Check(!Same(first, GenerateCloudShape(params)), "another seed gives another cloud");

		params.EllipsoidCount = 1000;
		params.Extents = { 250.0f, 35.0f, 90.0f };
		const auto flat = GenerateCloudShape(params);
		bool inside = true, nested = false, onBase = false, joined = true;
		for (size_t i = 0; i < flat.size(); i++)
		{
			const glm::vec3 reach = glm::abs(flat[i].Center) + flat[i].Radii;
			inside &= glm::all(glm::lessThanEqual(reach, params.Extents + 0.01f));
			onBase |= std::abs(flat[i].Center.y - flat[i].Radii.y + params.Extents.y) < 0.01f;
			for (size_t j = 0; j < flat.size(); j++)
				nested |= i != j && glm::distance(flat[i].Center, flat[j].Center) + flat[i].Radii.x < flat[j].Radii.x - 0.001f;
		}
		for (size_t i = 1; i < flat.size(); i++)
		{
			bool touches = false;
			for (size_t j = 0; j < i; j++)
				touches |= glm::distance(flat[i].Center, flat[j].Center) < flat[i].Radii.x + flat[j].Radii.x;
			joined &= touches;
		}
		Check(joined, "no ellipsoid floats apart from the cloud");
		Check(flat.size() <= MaxCloudEllipsoids, "the count is capped");
		Check(inside, "every ellipsoid stays inside the extents");
		Check(onBase, "the bottom is flat on the base of the bounds");
		Check(!nested, "no ellipsoid is buried inside another");

		params.DropCoreEllipsoids = true;
		const auto hollow = GenerateCloudShape(params);
		Check(hollow.size() >= 3 && hollow.size() <= flat.size(), "dropping the core never empties the cloud");
		params.EllipsoidCount = 0;
		Check(GenerateCloudShape(params).empty(), "no ellipsoids when none are asked for");
	}

	bool Matches(const VolumetricCloudComponent& a, const VolumetricCloudComponent& b)
	{
		const VolumeMaterial& m = a.Material;
		const VolumeMaterial& n = b.Material;
		return a.Enabled == b.Enabled && a.Fluid == b.Fluid && a.Shape == b.Shape && a.Softness == b.Softness && a.Erosion == b.Erosion
			&& a.NoiseScale == b.NoiseScale && a.Wind == b.Wind && a.ShadowDensityScale == b.ShadowDensityScale
			&& m.DensityScale == n.DensityScale && m.ScatteringColor == n.ScatteringColor && m.ScatteringStrength == n.ScatteringStrength
			&& m.AbsorptionColor == n.AbsorptionColor && m.AbsorptionStrength == n.AbsorptionStrength
			&& m.Anisotropy == n.Anisotropy && m.Emission == n.Emission;
	}

	void CheckScene(const std::filesystem::path& root)
	{
		Ref<Scene> scene = Ref<Scene>::Create();
		Entity entity = scene->CreateEntity("Cloud");
		auto& cloud = entity.AddComponent<VolumetricCloudComponent>();
		// Every value away from its default, so a key that is not written or read shows up.
		cloud.Enabled = false;
		cloud.Shape = { 42u, 17u, { 10.0f, 20.0f, 30.0f }, true };
		cloud.Softness = 0.5f;
		cloud.Fluid = { true, 0.75f, 0.25f };
		cloud.Erosion = 0.25f;
		cloud.NoiseScale = 75.0f;
		cloud.Wind = { 1.0f, 2.0f, 3.0f };
		cloud.ShadowDensityScale = 0.5f;
		cloud.Material = { 2.0f, { 0.25f, 0.5f, 0.75f }, 0.125f, { 0.5f, 0.25f, 0.125f }, 0.0625f, -0.5f, { 1.0f, 2.0f, 4.0f } };
		const VolumetricCloudComponent expected = cloud;

		const std::filesystem::path file = root / "Clouds.luxscene";
		Check(SceneSerializer(scene).Serialize(file), "a scene with a cloud serializes");
		Ref<Scene> loaded = Ref<Scene>::Create();
		Check(SceneSerializer(loaded).Deserialize(file), "and loads back");
		Entity found = loaded->FindEntityByName("Cloud");
		Check(found && found.HasComponent<VolumetricCloudComponent>()
			&& Matches(found.GetComponent<VolumetricCloudComponent>(), expected), "every cloud value survives the round trip");

		Ref<Scene> copy = Scene::Copy(loaded);
		Entity copied = copy->FindEntityByName("Cloud");
		Check(copied && copied.HasComponent<VolumetricCloudComponent>()
			&& Matches(copied.GetComponent<VolumetricCloudComponent>(), expected), "Scene::Copy keeps the cloud");
		const Entity duplicate = copy->DuplicateEntity(copied);
		Check(duplicate && Entity(duplicate).HasComponent<VolumetricCloudComponent>(), "duplicate keeps the cloud");

		Ref<Prefab> prefab = Ref<Prefab>::Create();
		prefab->Create(copied);
		Ref<Scene> spawned = Ref<Scene>::Create();
		Entity instance = spawned->Instantiate(prefab);
		Check(instance && instance.HasComponent<VolumetricCloudComponent>()
			&& Matches(instance.GetComponent<VolumetricCloudComponent>(), expected), "a prefab instance keeps the cloud");

		// A scene without clouds gains nothing on the way through.
		Ref<Scene> plain = Ref<Scene>::Create();
		plain->CreateEntity("Plain");
		const std::filesystem::path plainFile = root / "Plain.luxscene";
		SceneSerializer(plain).Serialize(plainFile);
		std::ifstream stream(plainFile);
		const std::string text{ std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>() };
		Check(!text.empty() && text.find("Cloud") == std::string::npos, "a scene without clouds writes nothing about them");
	}

	void CheckSkyLayer(const std::filesystem::path& root)
	{
		Ref<Scene> scene = Ref<Scene>::Create();
		scene->EnsureCloudLayer();
		scene->EnsureCloudLayer();
		size_t count = 0;
		for (auto entity : scene->GetAllEntitiesWith<CloudLayerComponent>())
			count++;
		Check(count == 1, "a scene gets exactly one environment clouds entity");

		Entity layer = scene->FindEntityByName("Environment Clouds");
		auto& settings = layer.GetComponent<CloudLayerComponent>();
		Check(!settings.Enabled, "its clouds start off");
		settings.Enabled = true;
		settings.Seed = 9;
		settings.WeatherScale = 1234.0f;
		settings.ShadowDensityScale = 0.5f;
		for (size_t i = 0; i < settings.Layers.size(); i++)
		{
			// Every value away from every layer's default.
			const float n = static_cast<float>(i);
			settings.Layers[i] = { i != 0, 900.0f + n, 77.0f + n, 0.125f, 0.75f, 0.25f, 333.0f + n, 44.0f + n, 0.5f, 3.0f + n,
				{ 1.0f + n, 2.0f, 3.0f }, { 2.0f, { 0.25f, 0.5f, 0.75f }, 0.125f, { 0.5f, 0.25f, 0.125f }, 0.0625f, -0.5f, { 1.0f, 2.0f, 4.0f } } };
		}
		const CloudLayerSettings expected = settings;

		scene->DestroyEntity(layer);
		Check(static_cast<bool>(scene->FindEntityByName("Environment Clouds")), "it cannot be deleted");
		Entity parent = scene->CreateEntity("Parent");
		scene->ParentEntity(layer, parent);
		scene->DestroyEntity(parent);
		Check(static_cast<bool>(scene->FindEntityByName("Environment Clouds")) && !scene->FindEntityByName("Environment Clouds").GetParent(),
			"deleting a parent leaves it in the scene");
		const Entity duplicate = scene->DuplicateEntity(layer);
		Check(!duplicate, "it cannot be duplicated");

		const std::filesystem::path file = root / "Sky.luxscene";
		SceneSerializer(scene).Serialize(file);
		Ref<Scene> loaded = Ref<Scene>::Create();
		Check(SceneSerializer(loaded).Deserialize(file), "a scene with sky clouds loads back");
		loaded->EnsureCloudLayer();
		Ref<Scene> copy = Scene::Copy(loaded);
		Entity copied = copy->FindEntityByName("Environment Clouds");
		Check(copied && static_cast<const CloudLayerSettings&>(copied.GetComponent<CloudLayerComponent>()) == expected,
			"every sky value survives save, load and Scene::Copy");
	}

	void CheckProjectSettings(const std::filesystem::path& root)
	{
		std::filesystem::create_directories(root / "Project" / "Assets");
		const std::filesystem::path file = root / "Project" / "Clouds.luxproj";
		std::ofstream(file) << "Project:\n  Name: Clouds\n  AssetDirectory: Assets\n";
		Ref<Project> project = Project::Load(file);
		Check(project != nullptr, "a project without cloud settings loads");
		if (!project)
			return;
		auto& settings = project->GetConfig().SceneRenderer;
		Check(settings.CloudMaxSteps == 64 && settings.CloudOctaves == 4, "it gets the default cloud quality");

		settings.CloudMaxSteps = 96;
		settings.CloudOctaves = 4;
		settings.CloudLightVolumeSize = 32;
		settings.CloudPathTraceMaxScatters = 128;
		settings.CloudDrawDistance = 80000.0f;
		settings.CloudDetailDistance = 15000.0f;
		settings.CloudSkyReflections = false;
		Check(ProjectSerializer(project).Serialize(file), "the project saves");
		Ref<Project> reloaded = Project::Load(file);
		const auto* saved = reloaded ? &reloaded->GetConfig().SceneRenderer : nullptr;
		Check(saved && saved->CloudMaxSteps == 96 && saved->CloudOctaves == 4 && saved->CloudLightVolumeSize == 32
			&& saved->CloudPathTraceMaxScatters == 128 && saved->CloudDrawDistance == 80000.0f
			&& saved->CloudDetailDistance == 15000.0f && !saved->CloudSkyReflections, "the cloud quality values survive a save");
	}

}

int main(int argc, char** argv)
{
	if (argc < 2)
	{
		std::printf("usage: ChecksClouds <outdir>\n");
		return 2;
	}

	std::setvbuf(stdout, nullptr, _IONBF, 0);
	const std::filesystem::path outDir = std::filesystem::absolute(argv[1]);
	std::filesystem::create_directories(outDir);
	InitializeCore(outDir / "logs");

	CheckShape();
	CheckScene(outDir);
	CheckSkyLayer(outDir);
	CheckProjectSettings(outDir);

	std::printf("RESULT: %s (%d failure%s)\n", s_Failures == 0 ? "PASS" : "FAIL", s_Failures, s_Failures == 1 ? "" : "s");
	std::fflush(stdout);
	std::_Exit(s_Failures == 0 ? 0 : 1); // no engine teardown is needed
}

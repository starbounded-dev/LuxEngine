// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

// Headless checks for water: the component's scene round trip, copy, duplicate and prefab, and buoyancy, current
// and ripples in a physics simulation. Built and run by tests/water/run_water_checks.py.
//
//   ChecksWater <outdir>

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

	bool Matches(const WaterComponent& a, const WaterComponent& b)
	{
		return a.Enabled == b.Enabled && a.Shape == b.Shape && a.Size == b.Size && a.RiverWidth == b.RiverWidth && a.FlowSpeed == b.FlowSpeed
			&& a.Colour == b.Colour && a.Clarity == b.Clarity && a.WaveHeight == b.WaveHeight && a.WaveLength == b.WaveLength
			&& a.WaveSpeed == b.WaveSpeed && a.WindDirection == b.WindDirection && a.Roughness == b.Roughness && a.ShoreFoam == b.ShoreFoam
			&& a.CrestFoam == b.CrestFoam && a.Caustics == b.Caustics && a.Buoyancy == b.Buoyancy && a.Density == b.Density && a.Drag == b.Drag;
	}

	void CheckScene(const std::filesystem::path& root)
	{
		Ref<Scene> scene = Ref<Scene>::Create();
		Entity entity = scene->CreateEntity("Water");
		auto& water = entity.AddComponent<WaterComponent>();
		water.Enabled = false;
		water.Shape = WaterShape::Ellipse;
		water.Size = { 30.0f, 40.0f };
		water.RiverWidth = 6.0f;
		water.FlowSpeed = -2.0f;
		water.Colour = { 0.1f, 0.2f, 0.3f };
		water.Clarity = 9.0f;
		water.WaveHeight = 0.75f;
		water.WaveLength = 12.0f;
		water.WaveSpeed = 1.5f;
		water.WindDirection = -35.0f;
		water.Roughness = 0.25f;
		water.ShoreFoam = 0.5f;
		water.CrestFoam = 0.75f;
		water.Caustics = 0.25f;
		water.Buoyancy = false;
		water.Density = 1025.0f;
		water.Drag = 2.0f;
		const WaterComponent expected = water;

		const std::filesystem::path file = root / "Water.luxscene";
		Check(SceneSerializer(scene).Serialize(file), "a scene with water serializes");
		Ref<Scene> loaded = Ref<Scene>::Create();
		Check(SceneSerializer(loaded).Deserialize(file), "and loads back");
		Entity found = loaded->FindEntityByName("Water");
		Check(found && found.HasComponent<WaterComponent>() && Matches(found.GetComponent<WaterComponent>(), expected), "every water value survives the round trip");

		Ref<Scene> copy = Scene::Copy(loaded);
		Entity copied = copy->FindEntityByName("Water");
		Check(copied && Matches(copied.GetComponent<WaterComponent>(), expected), "Scene::Copy keeps the water");
		Entity duplicate = copy->DuplicateEntity(copied);
		Check(duplicate && duplicate.HasComponent<WaterComponent>(), "duplicate keeps the water");

		Ref<Prefab> prefab = Ref<Prefab>::Create();
		prefab->Create(copied);
		Ref<Scene> spawned = Ref<Scene>::Create();
		Entity instance = spawned->Instantiate(prefab);
		Check(instance && instance.HasComponent<WaterComponent>() && Matches(instance.GetComponent<WaterComponent>(), expected), "a prefab instance keeps the water");
		Check(scene->GatherWater().Patches.empty(), "disabled water is not there");
	}

	Entity Box(Ref<Scene>& scene, const char* name, const glm::vec3& position, float mass)
	{
		Entity entity = scene->CreateEntity(name);
		entity.Transform().Translation = position;
		auto& body = entity.AddComponent<RigidBodyComponent>();
		body.BodyType = EBodyType::Dynamic;
		body.Mass = mass;
		entity.AddComponent<BoxColliderComponent>();
		return entity;
	}

	float Height(Entity entity) { return entity.Transform().Translation.y; }

	void CheckPhysics()
	{
		Ref<Scene> scene = Ref<Scene>::Create();
		// A river still being made (one point) is no body, and must not lend its settings to the next one.
		Entity unfinished = scene->CreateEntity("Unfinished");
		auto& pending = unfinished.AddComponent<WaterComponent>();
		pending.Shape = WaterShape::River;
		pending.Buoyancy = false;
		pending.Density = 10.0f;

		Entity lake = scene->CreateEntity("Lake");
		auto& water = lake.AddComponent<WaterComponent>();
		water.Size = { 40.0f, 40.0f };
		water.WaveHeight = 0.0f;

		// A river along +x beside the lake, level, flowing at 2 m/s.
		Entity river = scene->CreateEntity("River");
		auto& stream = river.AddComponent<WaterComponent>();
		stream.Shape = WaterShape::River;
		stream.RiverWidth = 8.0f;
		stream.FlowSpeed = 2.0f;
		stream.WaveHeight = 0.0f;
		for (const float x : { -20.0f, 20.0f })
		{
			Entity point = scene->CreateEntity("Point");
			point.Transform().Translation = { x, 0.0f, 60.0f };
			scene->ParentEntity(point, river);
		}

		Entity light = Box(scene, "Light", { 0.0f, 1.5f, 0.0f }, 300.0f);
		Entity heavy = Box(scene, "Heavy", { 5.0f, 1.5f, 0.0f }, 3000.0f);
		Entity drifting = Box(scene, "Drifting", { -10.0f, 0.3f, 60.0f }, 400.0f);
		Entity dry = Box(scene, "Dry", { 100.0f, 1.5f, 100.0f }, 300.0f);

		const auto surface = scene->SampleWaterAt({ 0.0f, 0.0f });
		Check(surface && surface->Height == 0.0f && !scene->SampleWaterAt({ 0.0f, 30.0f }), "the surface is where the lake is");
		Check(scene->SampleWaterAt({ 0.0f, 60.0f }) && scene->SampleWaterAt({ 0.0f, 60.0f })->Flow.x > 1.9f, "the river flows towards its last point");

		scene->OnSimulationStart();
		size_t mostRipples = 0;
		for (int i = 0; i < 600; i++)
		{
			scene->OnUpdateSimulation(Timestep(1.0f / 60.0f));
			mostRipples = std::max(mostRipples, scene->GatherWater().Ripples.size());
		}
		std::printf("after 10 s: light %.3f, heavy %.3f, drifting x %.2f y %.3f, dry %.2f, ripples %zu\n", Height(light), Height(heavy),
			drifting.Transform().Translation.x, Height(drifting), Height(dry), mostRipples);
		// 300 kg in one cubic metre of 1000 kg/m3 water sits 30% under: its centre 0.2 above the surface.
		Check(std::abs(Height(light) - 0.2f) < 0.12f, "a light box floats at the depth its mass gives");
		Check(Height(heavy) < -3.0f, "a heavy box sinks");
		Check(drifting.Transform().Translation.x > -2.0f && std::abs(Height(drifting)) < 0.4f, "the current carries a floating box");
		Check(Height(dry) < -20.0f, "nothing holds a box outside the water");
		Check(mostRipples > 0, "bodies leave ripples");
		scene->OnSimulationStop();
	}

}

int main(int argc, char** argv)
{
	if (argc < 2)
	{
		std::printf("usage: ChecksWater <outdir>\n");
		return 2;
	}

	std::setvbuf(stdout, nullptr, _IONBF, 0);
	const std::filesystem::path outDir = std::filesystem::absolute(argv[1]);
	std::filesystem::create_directories(outDir / "Project" / "Assets");
	InitializeCore(outDir / "logs");
	const std::filesystem::path projectFile = outDir / "Project" / "Water.luxproj";
	std::ofstream(projectFile) << "Project:\n  Name: Water\n  AssetDirectory: Assets\n";
	Ref<Project> project = Project::Load(projectFile);
	Check(project != nullptr, "a project loads");

	CheckScene(outDir);
	CheckPhysics();

	std::printf("RESULT: %s (%d failure%s)\n", s_Failures == 0 ? "PASS" : "FAIL", s_Failures, s_Failures == 1 ? "" : "s");
	std::fflush(stdout);
	std::_Exit(s_Failures == 0 ? 0 : 1); // no engine teardown is needed
}

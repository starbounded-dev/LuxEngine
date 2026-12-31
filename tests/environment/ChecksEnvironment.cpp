// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

// Headless checks for the one-call environment tools: no duplicates on a second use, weather presets survive
// saving, leaving a storm turns rain and lightning off, and grass is replaced rather than added to.
// Built and run by tests/environment/run_environment_checks.py.
//
//   ChecksEnvironment <outdir> [showcase.luxproj]

#include "Lux/Core/Base.h"
#include "Lux/Asset/AssetManager.h"
#include "Lux/Editor/EnvironmentTools.h"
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
namespace Env = Lux::EnvironmentTools;

namespace {

	int s_Failures = 0;

	void Check(bool condition, const std::string& what)
	{
		std::printf("%s %s\n", condition ? "[ OK ]" : "[FAIL]", what.c_str());
		if (!condition)
			s_Failures++;
	}

	template<typename T>
	size_t Count(Ref<Scene>& scene)
	{
		size_t count = 0;
		for ([[maybe_unused]] auto e : scene->GetAllEntitiesWith<T>())
			count++;
		return count;
	}

	bool Single(Ref<Scene>& scene)
	{
		return Count<CloudLayerComponent>(scene) == 1 && Count<DirectionalLightComponent>(scene) == 1 && Count<SkyLightComponent>(scene) == 1
			&& Count<WaterComponent>(scene) == 1 && Count<ParticleSystemComponent>(scene) == 1 && Count<LightningComponent>(scene) == 1
			&& Count<FogVolumeComponent>(scene) == 1;
	}

	void UseEveryTool(Scene& scene, const Env::View& view)
	{
		Env::Clouds(scene);
		Env::Fog(scene);
		Env::GroundMist(scene, true);
		Env::MistVolume(scene, view);
		Env::Water(scene, view);
		Env::Rain(scene);
		Env::Lightning(scene, view);
		Env::Stars(scene, 1.2f);
		Env::Moon(scene, 2.2f);
	}

	void CheckTools(const std::filesystem::path& root)
	{
		Ref<Scene> scene = Ref<Scene>::Create();
		const Env::View view{ { 1.0f, 2.0f, 3.0f }, 0.5f };
		UseEveryTool(*scene, view);
		Check(Single(scene), "every tool makes what it needs");
		UseEveryTool(*scene, view);
		Check(Single(scene), "a second use makes nothing new");

		const std::filesystem::path file = root / "Storm.luxscene";
		Env::ApplyWeather(*scene, Env::Weather::Storm, view);
		Check(Single(scene) && SceneSerializer(scene).Serialize(file), "a storm serializes");
		Ref<Scene> loaded = Ref<Scene>::Create();
		Check(SceneSerializer(loaded).Deserialize(file), "and loads back");
		const auto& fog = loaded->GetPostProcessSettings().VolumetricFog;
		Entity rain = loaded->FindEntityByName("Rain");
		Entity lightning = Env::Find<LightningComponent>(*loaded);
		Check(fog.Enabled && fog.RainDensity > 0.0f && rain && rain.GetComponent<ParticleSystemComponent>().FollowCamera
			&& lightning && lightning.GetComponent<LightningComponent>().BoltLength > 0.0f, "fog, camera rain and the bolt survive");

		Env::ApplyWeather(*loaded, Env::Weather::Clear, view);
		const auto& sky = Env::Find<SkyLightComponent>(*loaded).GetComponent<SkyLightComponent>();
		Check(!rain.GetComponent<ParticleSystemComponent>().Enabled && !lightning.GetComponent<LightningComponent>().Enabled
			&& sky.Stars == 0.0f && sky.MoonSize == 0.0f && loaded->GetPostProcessSettings().VolumetricFog.MapDensity == 0.0f,
			"clear weather turns the storm and night off");
		Env::ApplyWeather(*loaded, Env::Weather::Storm, view);
		Check(Single(loaded) && rain.GetComponent<ParticleSystemComponent>().Enabled, "and a second storm reuses the same entities");

		// What undo does: a scene snapshot taken before a preset brings the old fog back.
		std::string meta;
		const auto snapshots = SceneSerializer(loaded).SerializeEntitySnapshots(meta);
		const float density = loaded->GetPostProcessSettings().VolumetricFog.Density;
		std::vector<std::string> blocks;
		for (const auto& [id, block] : snapshots)
			blocks.push_back(block);
		Env::ApplyWeather(*loaded, Env::Weather::Rainbow, view);
		Ref<Scene> undone = Ref<Scene>::Create();
		Check(SceneSerializer(undone).DeserializeFromSnapshots(meta, blocks)
			&& undone->GetPostProcessSettings().VolumetricFog.Density == density
			&& undone->GetPostProcessSettings().VolumetricFog.WaterDroplets == 0.0f, "an undo snapshot holds the fog settings");

		Env::GrassSettings grass;
		grass.Count = 200;
		const int first = Env::ScatterGrass(*loaded, view, grass, AssetHandle(123));
		grass.Count = 50;
		const int second = Env::ScatterGrass(*loaded, view, grass, AssetHandle(123));
		Entity folder = loaded->FindEntityByName("Grass");
		Check(first == 200 && second == 50 && folder && folder.Children().size() == 50 && Count<StaticMeshComponent>(loaded) == 50,
			"scattering again replaces the grass");

		const glm::vec3 spot{ 100.0f, 0.0f, 100.0f };
		const int painted = Env::PaintMeshes(*loaded, spot, 3.0f, 2.0f, grass, AssetHandle(123), Env::PaintedGrassFolder);
		Check(painted == 57 && Env::PaintMeshes(*loaded, spot, 3.0f, 2.0f, grass, AssetHandle(123), Env::PaintedGrassFolder) == 0,
			"the brush fills to its density and no further");
		Check(Env::EraseMeshes(*loaded, spot, 3.01f) == 57 && folder.Children().size() == 50, "erasing takes only what is in the circle");

		Entity river = Env::AddRiverPoint(*loaded, {}, { 0.0f, 0.0f, 0.0f }, 6.0f);
		Env::AddRiverPoint(*loaded, river, { 10.0f, 0.0f, 5.0f }, 6.0f);
		const auto flow = loaded->SampleWaterAt({ 10.0f, 5.0f });
		Check(river.Children().size() == 2 && flow, "two clicks make a river with water at the second");
	}

	// The showcase valley's terrain and camera, everything else built by the tools: for pictures.
	void WritePictures(const std::filesystem::path& projectFile)
	{
		Ref<Project> project = Project::Load(projectFile);
		Check(project != nullptr, "the showcase project loads");
		const std::filesystem::path scenes = projectFile.parent_path() / "Assets/Scenes";
		const AssetHandle mesh = Project::GetEditorAssetManager()->GetOrImportAsset(std::filesystem::path("Meshes/Source/Default/GrassTuft.gltf"));
		Check(mesh != 0, "the grass tuft imports");
		const char* names[] = { "Clear", "Misty", "Rainbow", "Night", "Storm" };
		for (int i = 0; i < 5; i++)
		{
			Ref<Scene> scene = Ref<Scene>::Create();
			Check(SceneSerializer(scene).Deserialize(scenes / "Valley.luxscene"), "the valley loads");
			std::vector<Entity> drop;
			for (auto e : scene->GetAllEntitiesWith<IDComponent>())
			{
				Entity entity{ e, scene.Raw() };
				if (!entity.HasComponent<TerrainComponent>() && !entity.HasComponent<CameraComponent>())
					drop.push_back(entity);
			}
			for (Entity entity : drop)
				scene->DestroyEntity(entity, true);
			scene->SetPostProcessSettings({});
			const glm::vec3 camera = Env::Find<CameraComponent>(*scene).GetComponent<TransformComponent>().Translation;
			Env::View view{ { camera.x, 0.0f, camera.z - 14.0f }, 0.0f };
			view.Point.y = Env::GroundHeight(*scene, view.Point);
			Env::ApplyWeather(*scene, static_cast<Env::Weather>(i), view);
			Env::Water(*scene, { { -33.0f, -5.0f, -118.0f }, 0.0f });
			Env::GrassSettings grass;
			grass.Count = 4000;
			grass.ScaleMin = 1.5f;
			grass.ScaleMax = 3.0f;
			Check(Env::ScatterGrass(*scene, view, grass, mesh) > 1000, "grass lands on the terrain");
			Check(SceneSerializer(scene).Serialize(scenes / (std::string("Tools_") + names[i] + ".luxscene")), "the picture scene is written");
		}
	}

}

int main(int argc, char** argv)
{
	if (argc < 2)
	{
		std::printf("usage: ChecksEnvironment <outdir> [showcase.luxproj]\n");
		return 2;
	}

	std::setvbuf(stdout, nullptr, _IONBF, 0);
	const std::filesystem::path outDir = std::filesystem::absolute(argv[1]);
	std::filesystem::create_directories(outDir / "Project" / "Assets");
	InitializeCore(outDir / "logs");
	const std::filesystem::path projectFile = outDir / "Project" / "Environment.luxproj";
	std::ofstream(projectFile) << "Project:\n  Name: Environment\n  AssetDirectory: Assets\n";
	Ref<Project> project = Project::Load(projectFile);
	Check(project != nullptr, "a project loads");

	CheckTools(outDir);
	if (argc > 2)
		WritePictures(argv[2]);

	std::printf("RESULT: %s (%d failure%s)\n", s_Failures == 0 ? "PASS" : "FAIL", s_Failures, s_Failures == 1 ? "" : "s");
	std::fflush(stdout);
	std::_Exit(s_Failures == 0 ? 0 : 1); // no engine teardown is needed
}

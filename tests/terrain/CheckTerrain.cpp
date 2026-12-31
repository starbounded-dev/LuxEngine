// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

// Headless terrain checks: brushes, undo patches, raycast, the .lterrain file, the scene component and
// the Jolt height field. Real engine code with no window and no GPU device.
//
//   CheckTerrain <outdir>
//
// Built and run by tests/terrain/run_terrain_checks.py.

#include "Lux/Renderer/GrassOcclusion.h"
#include "Lux/Renderer/GrassTracks.h"
#include "Lux/Renderer/Wind.h"
#include "Lux/Asset/GrassTypeSerializer.h"
#include "Lux/Asset/AssetImporter.h"
#include "Lux/Asset/AssetManager.h"
#include "Lux/Core/Base.h"
#include "Lux/Core/Log.h"
#include "Lux/Physics/PhysicsScene.h"
#include "Lux/Physics/PhysicsSystem.h"
#include "Lux/Physics/SceneQueries.h"
#include "Lux/Project/Project.h"
#include "Lux/Renderer/Renderer2D.h"
#include "Lux/Scene/Components.h"
#include "Lux/Scene/Entity.h"
#include "Lux/Scene/Scene.h"
#include "Lux/Scene/SceneSerializer.h"
#include "Lux/Terrain/WorldMap.h"
#include "Lux/Serialization/FileStream.h"
#include "Lux/Terrain/Terrain.h"
#include "Lux/Terrain/TerrainRecipe.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

bool g_ApplicationRunning = true;

namespace Lux {

	// Every Scene builds a Renderer2D, which needs a GPU device; see tests/2d/Checks2D.cpp.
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

	void Check(bool condition, const char* what)
	{
		std::printf("%s %s\n", condition ? "[ OK ]" : "[FAIL]", what);
		if (!condition)
			s_Failures++;
	}

	// `CheckTerrain <dir> --sample <brick textures>`: a project with a sculpted, painted terrain, a sun, a sky
	// and a camera, for looking at in the editor (tests/rendering/golden_run.py --project).
	int WriteSample(const std::filesystem::path& out, const std::filesystem::path& bricks)
	{
		std::filesystem::create_directories(out / "Assets" / "Scenes");
		std::filesystem::copy_file(bricks / "Bricks097_1K-JPG_Color.jpg", out / "Assets" / "Color.jpg", std::filesystem::copy_options::overwrite_existing);
		std::filesystem::copy_file(bricks / "Bricks097_1K-JPG_NormalGL.jpg", out / "Assets" / "Normal.jpg", std::filesystem::copy_options::overwrite_existing);
		std::ofstream(out / "Terrain.luxproj", std::ios::binary) << "Project:\n  Name: Terrain\n  AssetDirectory: Assets\n  AssetRegistry: Assets/AssetRegistry.lzr\n  AutoSave: false\n  StartScene: Scenes/T.luxscene\n";
		Ref<Project> project = Project::Load(out / "Terrain.luxproj");
		if (!project)
			return 1;

		Ref<Terrain> terrain = Ref<Terrain>::Create(1025, 1024.0f, 120.0f);
		const auto dab = [&](TerrainBrushMode mode, float x, float z, float radius, uint32_t layer, float seconds)
		{
			TerrainBrush brush;
			brush.Mode = mode;
			brush.Radius = radius;
			brush.Strength = 1.0f;
			brush.Layer = layer;
			for (float t = 0.0f; t < seconds; t += 1.0f / 30.0f)
				terrain->ApplyBrush(brush, x, z, 1.0f / 30.0f);
		};
		dab(TerrainBrushMode::Raise, -60.0f, -90.0f, 80.0f, 0, 2.5f);
		dab(TerrainBrushMode::Raise, 70.0f, -110.0f, 60.0f, 0, 1.5f);
		dab(TerrainBrushMode::Lower, 30.0f, -20.0f, 35.0f, 0, 0.5f);
		dab(TerrainBrushMode::Paint, -60.0f, -90.0f, 40.0f, 1, 2.0f);  // rock on the big hill
		dab(TerrainBrushMode::Paint, -60.0f, -90.0f, 14.0f, 3, 2.0f);  // snow on its top
		dab(TerrainBrushMode::Paint, 12.0f, 5.0f, 25.0f, 2, 2.0f);     // the textured layer, near the camera

		const AssetHandle color = AssetManager::ImportAsset("Color.jpg");
		const AssetHandle normal = AssetManager::ImportAsset("Normal.jpg");
		TerrainLayer layer = terrain->GetLayers()[2];
		layer.Albedo = color;
		layer.Normal = normal;
		layer.Tint = glm::vec3(1.0f);
		terrain->SetLayer(2, layer);
		{
			FileStreamWriter writer(out / "Assets" / "Ground.lterrain");
			terrain->Serialize(writer);
		}
		const AssetHandle handle = AssetManager::ImportAsset("Ground.lterrain");

		Ref<Scene> scene = Ref<Scene>::Create();
		scene->CreateEntity("Ground").AddComponent<TerrainComponent>().Terrain = handle;
		Entity sun = scene->CreateEntity("Sun");
		sun.Transform().SetRotationEuler({ glm::radians(-35.0f), glm::radians(40.0f), 0.0f });
		auto& light = sun.AddComponent<DirectionalLightComponent>();
		light.Intensity = 2.0f;
		scene->CreateEntity("Sky").AddComponent<SkyLightComponent>();
		Entity camera = scene->CreateEntity("Camera");
		camera.Transform().Translation = { 20.0f, 35.0f, 90.0f };
		camera.Transform().SetRotationEuler({ glm::radians(-16.0f), 0.0f, 0.0f });
		camera.AddComponent<CameraComponent>().Primary = true;
		return SceneSerializer(scene).Serialize(out / "Assets" / "Scenes" / "T.luxscene") ? 0 : 1;
	}

	// Generated worlds: the same seed is the same world, and a recipe changes only what it says.
	void CheckWorlds()
	{
		const WorldMap world = GenerateWorldMap(7u, 257, 10000.0f, 4);
		Check(world.Heights == GenerateWorldMap(7u, 257, 10000.0f, 4).Heights, "a seed always makes the same world");
		bool inland = !world.Roads.empty();
		for (const WorldRoad& road : world.Roads)
			for (const glm::vec3& p : road.Points)
				inland &= std::min({ p.x, p.z, world.Size - p.x, world.Size - p.z }) > 250.0f;
		Check(inland, "roads keep off the world's edge");

		WorldTuning old;
		old.Age = 1.0f;
		Check(world.Heights != GenerateWorldMap(7u, 257, 10000.0f, 4, {}, old).Heights, "age changes the world");
		Check(!DescribeSpot(world, 0.0f, 0.0f).empty(), "a spot can be explained");
		old = {};
		old.HeightMap = "missing.png";
		Check(!CompileWorldShape(7u, nullptr, old, "."), "a height map that cannot be read changes nothing");

		TerrainRecipe recipe;
		recipe.MakeDefault();
		Check(world.Heights == GenerateWorldMap(7u, 257, 10000.0f, 4, recipe.Compile(7u)).Heights, "the default recipe changes nothing");

		const uint32_t add = recipe.AddNode("Add", { 0.0f, 0.0f })->ID;
		const uint32_t number = recipe.AddNode("Number", { 0.0f, 0.0f })->ID;
		const uint32_t height = recipe.Nodes[0].ID, output = recipe.Nodes[1].ID;
		recipe.Connect(height, add, 0);
		recipe.Connect(number, add, 1);
		recipe.Connect(add, output, 0);
		Check(!recipe.CanConnect(add, add, 0) && !recipe.CanConnect(output, add, 0), "a recipe refuses loops and pins that do not exist");
		Check(recipe.Compile(7u)(0.0f, 0.0f, 25.0f) == 125.0f, "a recipe adds a number to the height");

		TerrainRecipe loaded;
		Check(loaded.FromYAML(recipe.ToYAML()) && loaded.ToYAML() == recipe.ToYAML(), "a recipe saves and loads");
		Check(!loaded.FromYAML("not: a recipe"), "text that is not a recipe is refused");
	}

	// `CheckTerrain <dir> --world <seed>`: a project holding that seed's 10 km world, seen from a valley.
	int WriteWorld(const std::filesystem::path& out, uint32_t seed)
	{
		std::filesystem::create_directories(out / "Assets" / "Scenes");
		std::ofstream(out / "Terrain.luxproj", std::ios::binary) << "Project:\n  Name: Terrain\n  AssetDirectory: Assets\n  AssetRegistry: Assets/AssetRegistry.lzr\n  AutoSave: false\n  StartScene: Scenes/T.luxscene\n";
		Ref<Project> project = Project::Load(out / "Terrain.luxproj");
		if (!project)
			return 1;

		const WorldMap map = GenerateWorldMap(seed);
		Ref<Terrain> terrain = Ref<Terrain>::Create(2049, map.Size, 6000.0f);
		terrain->ImportWorldMap(map);
		{
			FileStreamWriter writer(out / "Assets" / "Ground.lterrain");
			terrain->Serialize(writer);
		}
		const AssetHandle handle = AssetManager::ImportAsset("Ground.lterrain");

		// Look at the highest summit from the lowest ground 4.5 km away from it.
		const size_t top = std::max_element(map.Heights.begin(), map.Heights.end()) - map.Heights.begin();
		const float spacing = map.Size / float(map.Resolution - 1), half = map.Size * 0.5f;
		const glm::vec2 summit((top % map.Resolution) * spacing - half, (top / map.Resolution) * spacing - half);
		glm::vec3 eye(0.0f, 1.0e9f, 0.0f);
		for (int degrees = 0; degrees < 360; degrees++)
		{
			const glm::vec2 at = summit + 4500.0f * glm::vec2(std::cos(glm::radians((float)degrees)), std::sin(glm::radians((float)degrees)));
			float height = 0.0f;
			if (terrain->GetHeight(at.x, at.y, height) && height < eye.y)
				eye = { at.x, height, at.y };
		}
		eye.y += 150.0f;

		Ref<Scene> scene = Ref<Scene>::Create();
		scene->CreateEntity("Ground").AddComponent<TerrainComponent>().Terrain = handle;
		Entity sun = scene->CreateEntity("Sun");
		// Low, from behind and to the side of the viewer, so the faces in view are lit and ridges throw shadows.
		const float yaw = std::atan2(eye.x - summit.x, eye.z - summit.y);
		sun.Transform().SetRotationEuler({ glm::radians(-28.0f), yaw + glm::radians(65.0f), 0.0f });
		sun.AddComponent<DirectionalLightComponent>().Intensity = 4.0f;
		scene->CreateEntity("Sky").AddComponent<SkyLightComponent>();
		Entity camera = scene->CreateEntity("Camera");
		camera.Transform().Translation = eye;
		camera.Transform().SetRotationEuler({ glm::radians(12.0f), yaw, 0.0f });
		auto& view = camera.AddComponent<CameraComponent>();
		view.Primary = true;
		view.Camera.SetPerspectiveFarClip(20000.0f);
		return SceneSerializer(scene).Serialize(out / "Assets" / "Scenes" / "T.luxscene") ? 0 : 1;
	}

	float Height(const Terrain& terrain, float x, float z);

	// A scene saves a generated world as its seed, and opening it builds the same ground again.
	void CheckSavedWorld(const std::filesystem::path& out)
	{
		std::ofstream(out / "Terrain.luxproj", std::ios::binary) << "Project:\n  Name: Terrain\n  AssetDirectory: Assets\n  AssetRegistry: Assets/AssetRegistry.lzr\n  AutoSave: false\n";
		if (!Project::Load(out / "Terrain.luxproj"))
		{
			Check(false, "the test project loads");
			return;
		}
		Ref<Scene> scene = Ref<Scene>::Create();
		scene->CreateEntity("Ground").AddComponent<TerrainComponent>().WorldSeed = 7;
		Ref<Scene> opened = Ref<Scene>::Create();
		Check(SceneSerializer(scene).Serialize(out / "Assets" / "W.luxscene") && SceneSerializer(opened).Deserialize(out / "Assets" / "W.luxscene"), "a scene with a generated world saves and opens");
		const Entity ground = opened->TryGetEntityWithTag("Ground");
		opened->FinishGeneratedWorlds(true);
		Ref<Terrain> world = ground ? AssetManager::GetAsset<Terrain>(ground.GetComponent<TerrainComponent>().Terrain) : nullptr;
		Check(world && world->GetResolution() == 2049, "opening it builds the world from its seed");
		if (!world)
			return;

		// Raise a spot, save, open: the spot is still raised. Then the same edit on another seed.
		const float before = Height(*world, 100.0f, 100.0f);
		TerrainBrush brush;
		brush.Radius = 20.0f;
		brush.Strength = 1.0f;
		for (int i = 0; i < 30; i++)
			world->ApplyBrush(brush, 100.0f, 100.0f, 1.0f / 60.0f);
		const float raised = Height(*world, 100.0f, 100.0f);
		scene->TryGetEntityWithTag("Ground").GetComponent<TerrainComponent>().Terrain = AssetManager::AddMemoryOnlyAsset(world);
		SceneSerializer(scene).Serialize(out / "Assets" / "E.luxscene");
		Ref<Scene> edited = Ref<Scene>::Create();
		SceneSerializer(edited).Deserialize(out / "Assets" / "E.luxscene");
		// The memory asset is still there, so make the next open build it afresh.
		AssetManager::RemoveAsset(edited->TryGetEntityWithTag("Ground").GetComponent<TerrainComponent>().Terrain);
		edited = Ref<Scene>::Create();
		SceneSerializer(edited).Deserialize(out / "Assets" / "E.luxscene");
		edited->FinishGeneratedWorlds(true);
		Ref<Terrain> again = AssetManager::GetAsset<Terrain>(edited->TryGetEntityWithTag("Ground").GetComponent<TerrainComponent>().Terrain);
		Check(raised > before + 1.0f && again && std::abs(Height(*again, 100.0f, 100.0f) - raised) < 0.5f, "sculpting on a generated world is kept");
		Check(!again->EncodeEdits().empty(), "and is still known as an edit");
		float above = 0.0f;
		for (const glm::vec3& corner : again->GetSolidTriangles())
			above = std::max(above, corner.y - Height(*again, corner.x, corner.z));
		Check(above > 8.0f, "a generated world's arches can be stood on");

		// A road under a hill: the floor is there to stand on, far below the ground.
		auto [deep, deepMap] = BuildGeneratedTerrain(7u, {}, {});
		bool tunnel = false;
		for (const WorldRoad& road : deepMap->Roads)
		{
			for (size_t i = 0; i < road.Points.size() && !tunnel; i += 8)
			{
				const glm::vec3 p = road.Points[i] - glm::vec3(deepMap->Size * 0.5f, 0.0f, deepMap->Size * 0.5f);
				float floor = 0.0f;
				tunnel = road.Width > 3.0f && Height(*deep, p.x, p.z) > p.y + 15.0f && deep->GetCaveFloor(p.x, p.z, floor) && std::abs(floor - p.y) < 2.0f;
			}
		}
		Check(tunnel, "roads go through hills in tunnels");
		auto [other, map] = BuildGeneratedTerrain(8u, {}, {});
		const float plain = Height(*other, 100.0f, 100.0f);
		other->ApplyEdits(again->EncodeEdits());
		Check(Height(*other, 100.0f, 100.0f) > plain + 1.0f, "the same edit raises the same place on another seed");
	}

	float Height(const Terrain& terrain, float x, float z)
	{
		float height = -1000.0f;
		terrain.GetHeight(x, z, height);
		return height;
	}
}

int main(int argc, char** argv)
{
	if (argc < 2)
		return 2;
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	const std::filesystem::path out = std::filesystem::absolute(argv[1]);
	std::filesystem::create_directories(out / "Assets");
	InitializeCore(out / "logs");
	if (argc > 3 && std::string(argv[2]) == "--world")
		std::_Exit(WriteWorld(out, (uint32_t)std::strtoul(argv[3], nullptr, 10)));
	if (argc > 3 && std::string(argv[2]) == "--sample")
		std::_Exit(WriteSample(out, std::filesystem::absolute(argv[3])));

	Ref<Terrain> terrain = Ref<Terrain>::Create(129, 128.0f, 100.0f);
	CheckWorlds();
	CheckSavedWorld(out);

	Check(terrain->GetResolution() == 129 && terrain->GetChunksPerSide() == 2, "resolution is 64 n + 1");
	Check(std::abs(Height(*terrain, 0.0f, 0.0f)) < 0.01f, "a new terrain is flat at y = 0");

	const TerrainPatch before = terrain->CopyPatch(terrain->GetFullRect());
	TerrainBrush brush;
	brush.Radius = 10.0f;
	brush.Strength = 1.0f;
	// Off centre, so a swapped x/z anywhere shows up.
	TerrainRect stroke;
	for (int i = 0; i < 30; i++)
		stroke.Include(terrain->ApplyBrush(brush, 20.0f, -12.0f, 1.0f / 60.0f));
	const float peak = Height(*terrain, 20.0f, -12.0f);
	Check(peak > 5.0f && std::abs(Height(*terrain, -12.0f, 20.0f)) < 0.01f, "raise lifts the ground under the brush only");

	float distance = 0.0f;
	Check(terrain->Raycast({ 20.0f, 80.0f, -12.0f }, { 0.0f, -2.0f, 0.0f }, distance) && std::abs(80.0f - 2.0f * distance - peak) < 0.05f, "a ray hits the raised ground");
	Check(!terrain->Raycast({ 200.0f, 80.0f, 0.0f }, { 0.0f, -1.0f, 0.0f }, distance), "a ray beside the terrain misses");

	brush.Mode = TerrainBrushMode::Paint;
	brush.Layer = 2;
	for (int i = 0; i < 60; i++)
		stroke.Include(terrain->ApplyBrush(brush, 20.0f, -12.0f, 1.0f / 60.0f));
	const uint32_t weights = terrain->GetSampleWeights(84, 52); // the sample at (20, -12)
	Check(weights == 0x00FF0000u, "painting reaches a full layer");
	const uint32_t edge = terrain->GetSampleWeights(92, 52);
	Check((edge & 255) + ((edge >> 8) & 255) + ((edge >> 16) & 255) + (edge >> 24) >= 254, "weights stay normalized");

	const TerrainPatch undo = terrain->CropPatch(before, stroke);
	const TerrainPatch redo = terrain->CopyPatch(stroke);
	terrain->ApplyPatch(undo);
	Check(std::abs(Height(*terrain, 20.0f, -12.0f)) < 0.01f && terrain->GetSampleWeights(84, 52) == 0x000000FFu, "undo restores heights and weights");
	terrain->ApplyPatch(redo);
	Check(Height(*terrain, 20.0f, -12.0f) == peak && terrain->GetSampleWeights(84, 52) == weights, "redo restores the stroke");

	const std::filesystem::path file = out / "Assets" / "Test.lterrain";
	{
		FileStreamWriter writer(file);
		terrain->Serialize(writer);
	}
	const uint64_t size = std::filesystem::file_size(file);
	Ref<Terrain> loaded = Ref<Terrain>::Create(65, 64.0f, 1.0f);
	{
		FileStreamReader reader(file);
		Check(loaded->Deserialize(reader, size), "the .lterrain file loads");
	}
	Check(loaded->GetResolution() == 129 && Height(*loaded, 20.0f, -12.0f) == peak && loaded->GetSampleWeights(84, 52) == weights, "the loaded terrain is the saved one");
	{
		FileStreamReader reader(file);
		Check(!loaded->Deserialize(reader, size - 4) && loaded->GetResolution() == 129, "a truncated file is refused and changes nothing");
	}

	std::ofstream(out / "Terrain.luxproj", std::ios::binary) << "Project:\n  Name: Terrain\n  AssetDirectory: Assets\n  AssetRegistry: Assets/AssetRegistry.lzr\n";
	Ref<Project> project = Project::Load(out / "Terrain.luxproj");
	Check(project != nullptr, "the test project loads");
	if (project)
	{
		const AssetHandle handle = AssetManager::ImportAsset("Test.lterrain");
		Check(handle && AssetManager::GetAssetType(handle) == AssetType::Terrain && AssetManager::GetAsset<Terrain>(handle), "the asset manager imports and loads it");

		std::ofstream(out / "Assets" / "Layer.png", std::ios::binary) << "x";
		const AssetHandle texture = AssetManager::ImportAsset("Layer.png");
		Ref<Terrain> textured = AssetManager::GetAsset<Terrain>(handle);
		TerrainLayer layer = textured->GetLayers()[1];
		layer.Albedo = texture;
		textured->SetLayer(1, layer);
		AssetImporter::Serialize(textured.As<Asset>());
		std::ifstream saved(file, std::ios::binary);
		const std::string bytes((std::istreambuf_iterator<char>(saved)), std::istreambuf_iterator<char>());
		Check(bytes.find("Layer.png") != std::string::npos, "the file stores a layer texture as its path");
		Ref<Terrain> again = Ref<Terrain>::Create(65, 64.0f, 1.0f);
		{
			FileStreamReader reader(file);
			Check(again->Deserialize(reader, bytes.size()) && again->GetLayers()[1].Albedo == texture, "the path loads back as the texture");
		}

		Ref<Scene> scene = Ref<Scene>::Create();
		scene->CreateEntity("Ground").AddComponent<TerrainComponent>().Terrain = handle;
		const std::filesystem::path scenePath = out / "Assets" / "Test.luxscene";
		Check(SceneSerializer(scene).Serialize(scenePath), "a scene with a terrain saves");
		Ref<Scene> reloaded = Ref<Scene>::Create();
		bool kept = SceneSerializer(reloaded).Deserialize(scenePath);
		auto view = reloaded->GetAllEntitiesWith<TerrainComponent>();
		kept &= view.begin() != view.end() && view.get<TerrainComponent>(*view.begin()).Terrain == handle;
		Check(kept, "the terrain component loads back");

		// Grass types: the file keeps what was set and clamps what is out of range, and a scene that uses one ships it.
		const AssetHandle grass = GrassTypeSerializer::CreateFile(out / "Assets" / "Grass");
		Ref<GrassType> type = AssetManager::GetAsset<GrassType>(grass);
		Check(type && type->Data.Size.x == GrassTypeData{}.Size.x, "a new grass type loads as the meadow");
		GrassTypeData edited;
		edited.Size.x = 1.25f;
		edited.TipColor = { 0.5f, 0.4f, 0.1f, 0.2f };
		GrassTypeData read;
		Check(GrassTypeSerializer::FromText(GrassTypeSerializer::ToText(edited), read) && read.Size.x == 1.25f && read.TipColor == edited.TipColor, "a grass type round trips");
		Check(GrassTypeSerializer::FromText("GrassType:\n  Height: 1000\n  Width: .nan\n", read) && read.Size.x == 3.0f && read.Size.z == GrassTypeData{}.Size.z,
			"bad grass values are clamped or ignored");
		Check(!GrassTypeSerializer::FromText("Height: [", read), "text that is not a grass type is refused");

		scene->GetAllEntitiesWith<TerrainComponent>().each([&](TerrainComponent& component) { component.BladeGrass = true; component.GrassTypes[1] = grass; });
		Check(SceneSerializer(scene).Serialize(scenePath), "a scene with grass saves");
		Ref<Scene> grassy = Ref<Scene>::Create();
		bool grown = SceneSerializer(grassy).Deserialize(scenePath);
		auto grassView = grassy->GetAllEntitiesWith<TerrainComponent>();
		grown &= grassView.begin() != grassView.end() && grassView.get<TerrainComponent>(*grassView.begin()).GrassTypes[1] == grass;
		Check(grown, "the terrain's grass types load back");
		Check(grown && grassy->GetAssetList().contains(grass), "a scene ships its grass types");

		// Grass behind a hill is not drawn.
		{
			Ref<Terrain> hill = Ref<Terrain>::Create(65, 64.0f, 20.0f);
			TerrainBrush brush;
			brush.Radius = 8.0f;
			brush.Strength = 10.0f;
			Check(!TerrainHides(*hill, { -20.0f, 2.0f, 0.0f }, { 20.0f, 1.0f, 0.0f }), "flat ground hides nothing");
			for (int i = 0; i < 120; i++)
				hill->ApplyBrush(brush, 0.0f, 0.0f, 1.0f / 30.0f);
			Check(TerrainHides(*hill, { -20.0f, 2.0f, 0.0f }, { 20.0f, 1.0f, 0.0f }), "a hill hides the grass behind it");
			Check(!TerrainHides(*hill, { -20.0f, 100.0f, 0.0f }, { 20.0f, 1.0f, 0.0f }), "not from high above");
		}

		// Grass tracks: a swept capsule, what stays apart from what springs back, on both sides of a tile's edge.
		{
			GrassTracks trails;
			auto texel = [&](int32_t x, int32_t z)
			{
				const GrassTracks::Entry* entry = trails.Find(glm::ivec2(x, z) >> 6);
				return entry ? entry->Cells[(z & 63) * 64 + (x & 63)] : GrassTracks::Texel{};
			};
			trails.Stamp({ -1.0f, 0.0f }, { 1.0f, 0.0f }, 0.3f, 1.0f, true, 1.0f);
			Check(((texel(-4, 0).Bits >> 8) & 255u) == 255u && ((texel(4, 0).Bits >> 8) & 255u) == 255u, "a swept track is whole across tiles");
			Check(texel(0, 8).Bits == 0, "beside a track the grass stands");
			const uint64_t tracks = trails.TrackRevision();
			trails.Stamp({ 0.0f, 0.0f }, { 0.0f, 0.0f }, 0.3f, 1.0f, false, 2.0f);
			Check((texel(0, 0).Bits >> 24) > 0 && ((texel(0, 0).Bits >> 8) & 255u) == 255u && texel(0, 0).Time == 2.0f && trails.TrackRevision() == tracks,
				"a passing body leaves the track as it was");
			const uint64_t revision = trails.Find({ 0, 0 })->Revision;
			trails.Stamp({ 0.0f, 0.0f }, { 0.0f, 0.0f }, 0.3f, 1.0f, false, 2.05f);
			Check(trails.Find({ 0, 0 })->Revision == revision, "a body at rest is not uploaded every frame");
		}

		// The wind: still without speed, within 0..twice the speed, and the same after the gusts have gone round.
		WindState wind;
		Check(SampleWind(wind, { 3.0f, 4.0f }) == glm::vec2(0.0f), "no speed, no wind");
		wind.Speed = 5.0f;
		wind.Gustiness = 1.0f;
		bool inRange = true;
		float low = 100.0f, high = 0.0f;
		for (int i = 0; i < 4000; i++)
		{
			const float speed = glm::length(SampleWind(wind, { i * 1.7f - 3000.0f, i * 0.9f }));
			inRange &= speed >= 0.0f && speed <= 10.0001f;
			low = std::min(low, speed);
			high = std::max(high, speed);
		}
		Check(inRange && low < 3.0f && high > 7.0f, "gusts range around the speed");
		const float before = SampleWind(wind, { 10.0f, 20.0f }).x;
		AdvanceWind(wind, WindPeriod * wind.GustSize / wind.Speed);
		Check(std::abs(SampleWind(wind, { 10.0f, 20.0f }).x - before) < 0.05f, "the gusts repeat without a jump");
		AdvanceWind(wind, 3.0f);
		const float moved = glm::length(SampleWind(wind, { 10.0f, 20.0f }));
		wind.Direction = { 0.0f, 1.0f };
		Check(std::abs(glm::length(SampleWind(wind, { 10.0f, 20.0f })) - moved) < 1e-4f, "turning the wind does not move the gusts");

		PhysicsSystem::Init();
		Ref<PhysicsScene> physics = Ref<PhysicsScene>::Create(reloaded.Raw());
		physics->Start();
		const auto matches = [&](float x, float z)
		{
			RayCastInfo ray;
			ray.Origin = { x, 80.0f, z };
			SceneQueryHit hit;
			// Jolt stores heights quantized to 8 bits per block.
			return physics->CastRay(&ray, hit) && std::abs(hit.Position.y - Height(*terrain, x, z)) < 0.1f;
		};
		Check(matches(20.0f, -12.0f) && matches(23.3f, -9.6f) && matches(-30.0f, 40.0f), "the Jolt height field matches the ground");
		Check(matches(63.5f, 63.5f), "collision reaches the far edge");
		physics->Stop();
	}

	std::printf("RESULT: %s (%d failure%s)\n", s_Failures == 0 ? "PASS" : "FAIL", s_Failures, s_Failures == 1 ? "" : "s");
	std::fflush(stdout);
	std::_Exit(s_Failures == 0 ? 0 : 1);
}

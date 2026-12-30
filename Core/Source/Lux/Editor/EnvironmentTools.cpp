#include "lpch.h"
#include "EnvironmentTools.h"

#include "CloudPresets.h"
#include "Lux/Asset/AssetManager.h"
#include "Lux/Terrain/Terrain.h"

#include <glm/gtc/constants.hpp>

#include <random>

namespace Lux::EnvironmentTools {

	namespace {

		glm::vec3 Ahead(float yaw) { return { -std::sin(yaw), 0.0f, -std::cos(yaw) }; }

		void Place(Entity entity, const glm::vec3& position)
		{
			entity.GetComponent<TransformComponent>().Translation = position;
		}

		template<typename T>
		Entity FindNamed(Scene& scene, const char* name)
		{
			for (auto e : scene.GetAllEntitiesWith<T>())
			{
				Entity entity{ e, &scene };
				if (entity.GetName() == name)
					return entity;
			}
			return {};
		}

		template<typename T>
		void DisableAll(Scene& scene)
		{
			for (auto e : scene.GetAllEntitiesWith<T>())
				Entity{ e, &scene }.template GetComponent<T>().Enabled = false;
		}

	}

	int MeshCopies(Scene& scene)
	{
		size_t count = 0;
		for (const char* name : { "Grass", PaintedGrassFolder, PaintedMeshFolder })
			if (Entity folder = FindNamed<FolderComponent>(scene, name))
				count += folder.Children().size();
		return static_cast<int>(count);
	}

	float GroundHeight(Scene& scene, const glm::vec3& point)
	{
		for (auto e : scene.GetAllEntitiesWith<TerrainComponent>())
		{
			Entity entity{ e, &scene };
			const AssetHandle handle = entity.GetComponent<TerrainComponent>().Terrain;
			if (!handle || AssetManager::GetAssetType(handle) != AssetType::Terrain)
				continue;
			const Ref<Terrain> terrain = AssetManager::GetAsset<Terrain>(handle);
			if (!terrain)
				continue;
			const glm::mat4 transform = scene.GetWorldSpaceTransformMatrix(entity);
			const glm::vec3 local = glm::inverse(transform) * glm::vec4(point, 1.0f);
			float height = 0.0f;
			if (terrain->GetHeight(local.x, local.z, height))
				return (transform * glm::vec4(local.x, height, local.z, 1.0f)).y;
		}
		return point.y;
	}

	Entity Sun(Scene& scene)
	{
		if (Entity sun = Find<DirectionalLightComponent>(scene))
			return sun;
		Entity sun = scene.CreateEntity("Sun");
		sun.AddComponent<DirectionalLightComponent>().Intensity = 9.4248f;
		sun.GetComponent<TransformComponent>().SetRotationEuler({ glm::radians(-40.0f), glm::radians(130.0f), 0.0f });
		return sun;
	}

	Entity Sky(Scene& scene)
	{
		if (Entity sky = Find<SkyLightComponent>(scene))
			return sky;
		Entity sky = scene.CreateEntity("Sky Light");
		sky.AddComponent<SkyLightComponent>();
		return sky;
	}

	Entity Clouds(Scene& scene)
	{
		scene.EnsureCloudLayer();
		Entity clouds = Find<CloudLayerComponent>(scene);
		auto& layer = clouds.GetComponent<CloudLayerComponent>();
		if (!layer.Enabled)
			static_cast<CloudLayerSettings&>(layer) = MakeCloudLayerPreset(CloudLayerPreset::FairWeather);
		return clouds;
	}

	void Fog(Scene& scene)
	{
		auto& fog = scene.GetPostProcessSettings().VolumetricFog;
		if (fog.Enabled)
			return;
		fog.Enabled = true;
		fog.Density = 0.002f;
		fog.HeightFalloff = 0.03f;
	}

	void GroundMist(Scene& scene, bool enabled)
	{
		auto& fog = scene.GetPostProcessSettings().VolumetricFog;
		if (!enabled)
		{
			fog.MapDensity = 0.0f;
			return;
		}
		Fog(scene);
		if (fog.MapDensity > 0.0f)
			return;
		fog.MapDensity = 0.012f;
		fog.MapHeight = 6.0f;
		fog.MapFalloff = 5.0f;
		fog.MapScale = 90.0f;
		fog.MapCoverage = 0.5f;
		fog.MapFollowsTerrain = true;
		fog.NoiseStrength = 0.6f;
		fog.NoiseScale = 14.0f;
	}

	Entity MistVolume(Scene& scene, const View& view)
	{
		Fog(scene);
		if (Entity mist = FindNamed<FogVolumeComponent>(scene, "Mist"))
		{
			mist.GetComponent<FogVolumeComponent>().Enabled = true;
			return mist;
		}
		Entity mist = scene.CreateEntity("Mist");
		auto& volume = mist.AddComponent<FogVolumeComponent>();
		volume.Shape = FogVolumeShape::Sphere;
		volume.Size = { 20.0f, 4.0f, 20.0f };
		volume.Density = 0.08f;
		volume.Softness = 0.7f;
		volume.NoiseStrength = 1.0f;
		volume.NoiseScale = 4.0f;
		volume.Wind = { 0.5f, 0.0f, 0.0f };
		Place(mist, { view.Point.x, GroundHeight(scene, view.Point) + 1.0f, view.Point.z });
		return mist;
	}

	Entity Water(Scene& scene, const View& view)
	{
		if (Entity water = Find<WaterComponent>(scene))
		{
			water.GetComponent<WaterComponent>().Enabled = true;
			return water;
		}
		Entity water = scene.CreateEntity("Water");
		auto& body = water.AddComponent<WaterComponent>();
		body.Shape = WaterShape::Ellipse;
		body.Size = { 30.0f, 30.0f };
		body.WaveHeight = 0.06f;
		body.WaveLength = 4.0f;
		Place(water, { view.Point.x, GroundHeight(scene, view.Point) + 0.1f, view.Point.z });
		return water;
	}

	Entity Rain(Scene& scene)
	{
		if (Entity rain = FindNamed<ParticleSystemComponent>(scene, "Rain"))
		{
			rain.GetComponent<ParticleSystemComponent>().Enabled = true;
			return rain;
		}
		Entity rain = scene.CreateEntity("Rain");
		auto& particles = rain.AddComponent<ParticleSystemComponent>();
		particles.FollowCamera = true;
		particles.PreviewInEditor = true;
		auto& s = particles.Settings;
		s.Prewarm = true;
		s.Rate = 9000.0f;
		s.MaxParticles = 16000;
		s.Lifetime = { 1.5f, 1.7f };
		s.Speed = { 11.0f, 13.0f };
		s.Size = { 0.012f, 0.018f };
		s.EmitShape = Particles::Shape::Box;
		s.BoxSize = { 40.0f, 1.0f, 40.0f };
		s.TrailLength = 0.05f;
		s.StartColor = { 0.72f, 0.78f, 0.9f, 0.45f };
		// Turned over, so the drops leave downwards. The position is an offset from the camera.
		rain.GetComponent<TransformComponent>().SetRotationEuler({ glm::pi<float>(), 0.0f, 0.0f });
		Place(rain, { 0.0f, 16.0f, 0.0f });
		return rain;
	}

	Entity Lightning(Scene& scene, const View& view)
	{
		Fog(scene); // the bolt is drawn by the fog
		if (Entity lightning = Find<LightningComponent>(scene))
		{
			lightning.GetComponent<LightningComponent>().Enabled = true;
			return lightning;
		}
		Entity lightning = scene.CreateEntity("Lightning");
		auto& strike = lightning.AddComponent<LightningComponent>();
		strike.Intensity = 30000.0f;
		strike.Radius = 1500.0f;
		strike.BoltLength = 135.0f;
		strike.Interval = 6.0f;
		strike.Duration = 0.7f;
		const glm::vec3 position = view.Point + Ahead(view.Yaw) * 350.0f;
		Place(lightning, { position.x, GroundHeight(scene, position) + 130.0f, position.z });
		return lightning;
	}

	void Stars(Scene& scene, float brightness)
	{
		Sky(scene).GetComponent<SkyLightComponent>().Stars = brightness;
	}

	void Moon(Scene& scene, float degrees)
	{
		Sky(scene).GetComponent<SkyLightComponent>().MoonSize = degrees;
		if (degrees > 0.0f)
			Sun(scene); // the moon sits where the directional light comes from
	}

	void ApplyWeather(Scene& scene, Weather weather, const View& view)
	{
		struct Look
		{
			float Elevation, YawOffset; // the sun, degrees and radians from the view direction
			glm::vec3 SunColour;
			float SunIntensity, SkyIntensity;
			float Coverage[2];
			float Density, Falloff, MapDensity, Droplets, RainDensity;
		};
		static constexpr float pi = glm::pi<float>();
		static const Look looks[] = {
			{ 40.0f, 2.2f, { 1.0f, 0.95f, 0.88f }, 9.4248f, 1.0f, { 0.1f, 0.4f }, 0.0005f, 0.03f, 0.0f, 0.0f, 0.0f },
			{ 14.0f, 2.2f, { 1.0f, 0.82f, 0.6f }, 9.4248f, 1.0f, { 0.1f, 0.4f }, 0.002f, 0.03f, 0.02f, 0.0f, 0.0f },
			{ 16.0f, 0.0f, { 1.0f, 0.82f, 0.6f }, 9.4248f, 1.0f, { 0.2f, 0.5f }, 0.004f, 0.008f, 0.008f, 1.0f, 0.0f }, // sun behind the viewer
			{ 21.0f, pi - 0.3f, { 0.45f, 0.6f, 1.0f }, 0.6f, 0.4f, { 0.0f, 0.12f }, 0.001f, 0.03f, 0.012f, 0.0f, 0.0f }, // moon ahead
			{ 24.0f, 1.0f, { 1.0f, 0.82f, 0.6f }, 9.4248f, 1.0f, { 0.7f, 0.95f }, 0.004f, 0.008f, 0.008f, 0.0f, 0.0012f },
		};
		const Look& look = looks[static_cast<int>(weather)];

		Entity sunEntity = Sun(scene);
		auto& sun = sunEntity.GetComponent<DirectionalLightComponent>();
		sun.Enabled = true;
		sun.Radiance = look.SunColour;
		sun.Intensity = look.SunIntensity;
		sun.Unit = LightUnit::Unitless;
		sun.UseColorTemperature = false;
		sunEntity.GetComponent<TransformComponent>().SetRotationEuler({ -glm::radians(look.Elevation), view.Yaw + look.YawOffset, 0.0f });

		auto& sky = Sky(scene).GetComponent<SkyLightComponent>();
		sky.Enabled = true;
		sky.Intensity = look.SkyIntensity;
		sky.Stars = weather == Weather::Night ? 1.2f : 0.0f;
		sky.MoonSize = weather == Weather::Night ? 2.2f : 0.0f;

		Entity clouds = Clouds(scene);
		auto& layer = static_cast<CloudLayerSettings&>(clouds.GetComponent<CloudLayerComponent>());
		layer = MakeCloudLayerPreset(weather == Weather::Storm ? CloudLayerPreset::Storm : CloudLayerPreset::FairWeather);
		layer.ShadowDensityScale = 0.2f;
		layer.Layers[0].Enabled = true;
		layer.Layers[0].CoverageMin = look.Coverage[0];
		layer.Layers[0].CoverageMax = look.Coverage[1];
		if (weather != Weather::Storm)
			layer.Layers[2].Enabled = false; // high streaks read as dirt against a clear sky

		GroundMist(scene, look.MapDensity > 0.0f);
		Fog(scene);
		auto& fog = scene.GetPostProcessSettings().VolumetricFog;
		fog.ReferenceHeight = GroundHeight(scene, view.Point);
		fog.Density = look.Density;
		fog.HeightFalloff = look.Falloff;
		fog.MapDensity = look.MapDensity;
		fog.WaterDroplets = look.Droplets;
		fog.RainDensity = look.RainDensity;
		fog.RainHeight = 700.0f;
		fog.Distance = 220.0f;
		fog.FarDistance = 5000.0f;
		fog.Anisotropy = 0.65f;

		if (weather == Weather::Storm)
		{
			Rain(scene);
			Lightning(scene, view);
			return;
		}
		if (Entity rain = FindNamed<ParticleSystemComponent>(scene, "Rain"))
			rain.GetComponent<ParticleSystemComponent>().Enabled = false;
		DisableAll<LightningComponent>(scene);
	}

	namespace {

		Entity Folder(Scene& scene, const char* name)
		{
			if (Entity folder = FindNamed<FolderComponent>(scene, name))
				return folder;
			Entity folder = scene.CreateEntity(name);
			folder.AddComponent<FolderComponent>();
			return folder;
		}

		// Copies at random in the circle, on ground that is not too steep, under `folder`. Call SortEntities after.
		int Place(Scene& scene, Entity folder, const glm::vec3& centre, float radius, int count, const GrassSettings& settings, AssetHandle mesh, std::mt19937& rng)
		{
			const auto random = [&rng](float a, float b) { return a + (b - a) * (static_cast<float>(rng()) / static_cast<float>(rng.max())); };
			int placed = 0;
			// Tries are bounded: ground that is all too steep gives fewer.
			for (int i = 0; i < count * 4 && placed < count; i++)
			{
				const float angle = random(0.0f, glm::two_pi<float>());
				const float reach = radius * std::sqrt(random(0.0f, 1.0f));
				glm::vec3 p = centre + glm::vec3(std::cos(angle) * reach, 0.0f, std::sin(angle) * reach);
				p.y = GroundHeight(scene, p);
				const float dx = GroundHeight(scene, p + glm::vec3(1.0f, 0.0f, 0.0f)) - GroundHeight(scene, p - glm::vec3(1.0f, 0.0f, 0.0f));
				const float dz = GroundHeight(scene, p + glm::vec3(0.0f, 0.0f, 1.0f)) - GroundHeight(scene, p - glm::vec3(0.0f, 0.0f, 1.0f));
				if (std::hypot(dx, dz) * 0.5f > settings.MaxSlope)
					continue;

				Entity copy = scene.CreateEntityWithID(UUID(), folder.GetName() == PaintedMeshFolder ? "Painted Mesh" : "Grass Tuft", false);
				copy.AddComponent<StaticMeshComponent>().StaticMesh = mesh;
				auto& transform = copy.GetComponent<TransformComponent>();
				transform.Translation = p - glm::vec3(0.0f, 0.02f, 0.0f);
				transform.Scale = glm::vec3(random(settings.ScaleMin, std::max(settings.ScaleMin, settings.ScaleMax)));
				transform.SetRotationEuler({ 0.0f, random(0.0f, glm::two_pi<float>()), 0.0f });
				copy.SetParent(folder);
				placed++;
			}
			return placed;
		}

	}

	int ScatterGrass(Scene& scene, const View& view, const GrassSettings& settings, AssetHandle mesh)
	{
		if (Entity old = FindNamed<FolderComponent>(scene, "Grass"))
			scene.DestroyEntity(old);

		std::mt19937 rng(settings.Seed);
		const int count = std::clamp(settings.Count, 0, std::max(0, MaxGrass - MeshCopies(scene)));
		const int placed = Place(scene, Folder(scene, "Grass"), view.Point, settings.Radius, count, settings, mesh, rng);
		scene.SortEntities();
		return placed;
	}

	int PaintMeshes(Scene& scene, const glm::vec3& centre, float radius, float density, const GrassSettings& settings, AssetHandle mesh, const char* folderName)
	{
		Entity folder = Folder(scene, folderName);
		int inside = 0;
		for (const UUID id : folder.Children())
		{
			Entity child = scene.TryGetEntityWithUUID(id);
			if (!child)
				continue;
			const glm::vec3& p = child.GetComponent<TransformComponent>().Translation;
			inside += glm::length(glm::vec2(p.x - centre.x, p.z - centre.z)) <= radius;
		}
		const int wanted = static_cast<int>(std::ceil(glm::pi<float>() * radius * radius * density));
		const int count = std::clamp(wanted - inside, 0, std::max(0, MaxGrass - MeshCopies(scene)));
		if (count == 0)
			return 0;
		std::mt19937 rng(static_cast<uint32_t>(static_cast<uint64_t>(UUID()))); // every dab differs
		const int placed = Place(scene, folder, centre, radius, count, settings, mesh, rng);
		scene.SortEntities();
		return placed;
	}

	int EraseMeshes(Scene& scene, const glm::vec3& centre, float radius)
	{
		std::vector<Entity> hit;
		for (const char* name : { "Grass", PaintedGrassFolder, PaintedMeshFolder })
		{
			Entity folder = FindNamed<FolderComponent>(scene, name);
			if (!folder)
				continue;
			for (const UUID id : folder.Children())
			{
				Entity child = scene.TryGetEntityWithUUID(id);
				if (!child)
					continue;
				const glm::vec3& p = child.GetComponent<TransformComponent>().Translation;
				if (glm::length(glm::vec2(p.x - centre.x, p.z - centre.z)) <= radius)
					hit.push_back(child);
			}
		}
		for (Entity entity : hit)
			scene.DestroyEntity(entity);
		return static_cast<int>(hit.size());
	}

	Entity AddRiverPoint(Scene& scene, Entity river, const glm::vec3& point, float width)
	{
		if (!river || !river.HasComponent<WaterComponent>())
		{
			river = scene.CreateEntity("Painted River");
			auto& body = river.AddComponent<WaterComponent>();
			body.Shape = WaterShape::River;
			body.WaveHeight = 0.04f;
			body.WaveLength = 3.0f;
			Place(river, point);
		}
		river.GetComponent<WaterComponent>().RiverWidth = width;
		Entity child = scene.CreateEntity("River Point");
		child.SetParent(river);
		// Relative to the river, which is never turned or scaled by this tool.
		Place(child, point - river.GetComponent<TransformComponent>().Translation + glm::vec3(0.0f, 0.1f, 0.0f));
		return river;
	}

	Entity StampMist(Scene& scene, const glm::vec3& point, float radius)
	{
		Fog(scene);
		Entity mist = scene.CreateEntity("Mist Patch");
		auto& volume = mist.AddComponent<FogVolumeComponent>();
		volume.Shape = FogVolumeShape::Sphere;
		volume.Size = { radius * 2.0f, std::max(2.0f, radius * 0.4f), radius * 2.0f };
		volume.Density = 0.08f;
		volume.Softness = 0.7f;
		volume.NoiseStrength = 1.0f;
		volume.NoiseScale = 4.0f;
		volume.Wind = { 0.5f, 0.0f, 0.0f };
		Place(mist, point + glm::vec3(0.0f, 1.0f, 0.0f));
		return mist;
	}

}

#pragma once

#include "Lux/Scene/Entity.h"
#include "Lux/Scene/Scene.h"

#include <glm/glm.hpp>

// One-call setup of sky, weather and ground effects, shared by the Environment panel and the create menu.
// Each tool turns on or reuses what the scene already has and creates an entity only when there is none, so
// running one twice changes nothing. Callers record the undo step.
namespace Lux::EnvironmentTools {

	enum class Weather { Clear = 0, Misty, Rainbow, Night, Storm };

	// Where to put new things: a point on the ground in view, and the direction looked in (radians, 0 = -z).
	struct View
	{
		glm::vec3 Point{ 0.0f };
		float Yaw = 0.0f;
	};

	// The scene's first entity with the component, or a null entity.
	template<typename T>
	Entity Find(Scene& scene)
	{
		for (auto e : scene.GetAllEntitiesWith<T>())
			return Entity{ e, &scene };
		return {};
	}

	// The terrain's height under `point`, or `point.y` off the terrain.
	float GroundHeight(Scene& scene, const glm::vec3& point);

	Entity Sun(Scene& scene);
	Entity Sky(Scene& scene);
	Entity Clouds(Scene& scene);
	void Fog(Scene& scene);                    // volumetric fog on
	void GroundMist(Scene& scene, bool enabled); // patches of low fog over the whole scene
	Entity MistVolume(Scene& scene, const View& view);
	Entity Water(Scene& scene, const View& view);
	Entity Rain(Scene& scene);
	Entity Lightning(Scene& scene, const View& view);
	void Stars(Scene& scene, float brightness);
	void Moon(Scene& scene, float degrees);
	void ApplyWeather(Scene& scene, Weather weather, const View& view);

	struct GrassSettings
	{
		int Count = 1500;
		float Radius = 20.0f; // metres around the view point
		float ScaleMin = 0.8f, ScaleMax = 1.4f;
		float MaxSlope = 0.65f; // rise over run on terrain
		uint32_t Seed = 1;
	};
	inline constexpr int MaxGrass = 8000; // one entity per tuft

	// Places copies of `mesh` (a mesh source) under a "Grass" folder, replacing what the folder held.
	// Returns how many were placed.
	int ScatterGrass(Scene& scene, const View& view, const GrassSettings& settings, AssetHandle mesh);

	// The brush. PaintMeshes fills the circle up to `density` copies per square metre, so holding still does not pile
	// them up; EraseMeshes removes scattered and painted copies in the circle. Both return how many changed.
	int PaintMeshes(Scene& scene, const glm::vec3& centre, float radius, float density, const GrassSettings& settings, AssetHandle mesh, const char* folder);
	int EraseMeshes(Scene& scene, const glm::vec3& centre, float radius);
	// Adds a point to `river`, creating a river at the point when it is null. Returns the river.
	Entity AddRiverPoint(Scene& scene, Entity river, const glm::vec3& point, float width);
	// Scattered and painted copies in the scene; the tools stop at MaxGrass.
	int MeshCopies(Scene& scene);
	Entity StampMist(Scene& scene, const glm::vec3& point, float radius);

	inline constexpr const char* PaintedGrassFolder = "Painted Grass";
	inline constexpr const char* PaintedMeshFolder = "Painted Meshes";

}

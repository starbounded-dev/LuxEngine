// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Asset/Asset.h"
#include "Lux/Core/Ref.h"
#include "Lux/Renderer/SceneEnvironment.h"
#include "Lux/Terrain/Terrain.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <cstdint>

// Reflection probes and decals as the renderer takes them: built from the scene on the main thread
// (Scene::SyncProbesAndDecals), held by the RenderScene, uploaded by SceneRenderer.
namespace Lux {

	// shortcut: the nearest 8 probes and 128 decals are used; more needs a probe atlas and clustered decals.
	inline constexpr uint32_t MaxReflectionProbes = 8; // LUX_MAX_REFLECTION_PROBES in ReflectionProbes.glslh
	inline constexpr uint32_t MaxDecals = 128;

	// std430, mirrored by GPUReflectionProbe in Include/GLSL/ReflectionProbes.glslh.
	struct GPUReflectionProbe
	{
		glm::mat4 WorldToBox{ 1.0f };      // rigid: to box space in metres
		glm::vec4 HalfExtentsBlend{ 0.0f }; // xyz half size, w blend distance
		glm::vec4 CenterIntensity{ 0.0f };  // xyz capture position, w intensity
	};

	struct SceneReflectionProbe
	{
		GPUReflectionProbe Data;
		Ref<Environment> Baked;
	};

	// std430, mirrored by GPUDecal in Include/GLSL/Decals.glslh.
	struct GPUDecal
	{
		glm::mat4 WorldToDecal{ 1.0f }; // to a unit box, -0.5..0.5
		glm::vec4 AxisX{ 1.0f, 0.0f, 0.0f, 1.0f }; // xyz tangent, w opacity
		glm::vec4 AxisY{ 0.0f, 1.0f, 0.0f, 0.0f }; // xyz bitangent, w cosine of the angle limit
		glm::vec4 AxisZ{ 0.0f, 0.0f, 1.0f, 1.0f }; // xyz toward the projector, w normal strength
		glm::uvec4 Material{ 0u };                 // x GPU material row, y 1 = affects roughness/metalness
	};

	inline constexpr uint32_t MaxFogVolumes = 32;

	// std430, mirrored by GPUFogVolume in Shaders/Fog/VolumetricFogMaterial.glsl.
	struct GPUFogVolume
	{
		glm::mat4 WorldToVolume{ 1.0f };  // to a unit box or ball, -0.5..0.5
		glm::vec4 Scattering{ 0.0f };     // rgb scattering, a extinction
		glm::vec4 Medium{ 0.0f };         // g, emissive, ambient, unused
		glm::vec4 Shape{ 0.0f };          // x FogVolumeShape, y FogVolumeBlend, z softness, w noise strength
		glm::vec4 Wind{ 0.0f };           // xyz metres per second, w noise scale
	};

	inline constexpr uint32_t MaxWaterBodies = 8;

	// std140, mirrored by GPUWater in Shaders/Include/GLSL/Water.glslh.
	struct GPUWater
	{
		glm::vec4 Center{ 0.0f }; // xyz, y the surface height
		glm::vec4 Extent{ 0.0f }; // half size x and z, wave height, wave length
		glm::vec4 Colour{ 0.0f }; // rgb colour of deep water, clarity in metres
		glm::vec4 Params{ 0.0f }; // wave speed, roughness, foam depth, unused
	};

	struct SceneFogTerrain
	{
		Ref<Terrain> Asset;
		glm::mat4 World{ 1.0f };
	};

	struct SceneDecal
	{
		GPUDecal Data; // Data.Material.x is filled by the RenderScene
		AssetHandle Material = 0;
		int32_t SortOrder = 0;
	};

	// Translation and rotation of a transform, its scale dropped; `outScale` gets the dropped scale.
	inline glm::mat4 RigidTransform(const glm::mat4& world, glm::vec3& outScale)
	{
		glm::mat4 rigid = world;
		for (int axis = 0; axis < 3; axis++)
		{
			outScale[axis] = glm::length(glm::vec3(world[axis]));
			rigid[axis] = outScale[axis] > 1e-6f ? world[axis] / outScale[axis] : glm::mat4(1.0f)[axis];
		}
		return rigid;
	}

	inline SceneReflectionProbe MakeReflectionProbe(const glm::mat4& world, const glm::vec3& size, float blend, float intensity, const Ref<Environment>& baked)
	{
		glm::vec3 scale;
		const glm::mat4 rigid = RigidTransform(world, scale);
		SceneReflectionProbe probe;
		probe.Data.WorldToBox = glm::inverse(rigid);
		probe.Data.HalfExtentsBlend = glm::vec4(glm::max(size * 0.5f, glm::vec3(0.005f)), glm::max(blend, 0.0f));
		probe.Data.CenterIntensity = glm::vec4(glm::vec3(world[3]), glm::max(intensity, 0.0f));
		probe.Baked = baked;
		return probe;
	}

	inline SceneDecal MakeDecal(const glm::mat4& world, const glm::vec3& size, float opacity, float normalStrength, bool affectSurface,
		float angleLimitDegrees, int32_t sortOrder, AssetHandle material)
	{
		glm::vec3 scale;
		const glm::mat4 rigid = RigidTransform(world, scale);
		const glm::vec3 extent = glm::max(size * scale, glm::vec3(0.001f));

		SceneDecal decal;
		decal.Data.WorldToDecal = glm::scale(glm::mat4(1.0f), 1.0f / extent) * glm::inverse(rigid);
		decal.Data.AxisX = glm::vec4(glm::vec3(rigid[0]), glm::clamp(opacity, 0.0f, 1.0f));
		decal.Data.AxisY = glm::vec4(glm::vec3(rigid[1]), glm::cos(glm::radians(glm::clamp(angleLimitDegrees, 0.0f, 90.0f))));
		decal.Data.AxisZ = glm::vec4(glm::vec3(rigid[2]), glm::max(normalStrength, 0.0f));
		decal.Data.Material.y = affectSurface ? 1u : 0u;
		decal.Material = material;
		decal.SortOrder = sortOrder;
		return decal;
	}

}

// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "ReflectionProbeBaker.h"
#include "Lux/Debug/Profiler.h"

#include "Lux/Asset/AssetManager.h"
#include "Lux/Project/Project.h"
#include "Lux/Renderer/Image.h"
#include "Lux/Renderer/Renderer.h"
#include "Lux/Renderer/SceneProbes.h"
#include "Lux/Scene/Entity.h"

#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>
#include <GLFW/deps/stb_image_write.h>

#include <algorithm>
#include <atomic>
#include <cstring>

namespace Lux {

	namespace {

		constexpr uint32_t FaceSize = 256;
		constexpr uint32_t PanoramaWidth = 1024; // <= 1024 keeps the filtered cube at 256 (Renderer::CreateEnvironmentMap)
		constexpr uint32_t PanoramaHeight = PanoramaWidth / 2;
		// Frames a face renders before it is read: shadow maps and texture streaming catch up.
		constexpr uint32_t SettleFrames = 4;
		constexpr float NearClip = 0.05f;
		constexpr float FarClip = 1000.0f;

		const glm::vec3 FaceForward[6] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };

		glm::mat4 FaceView(const glm::vec3& position, uint32_t face)
		{
			const glm::vec3 up = glm::abs(FaceForward[face].y) > 0.5f ? glm::vec3(0, 0, 1) : glm::vec3(0, 1, 0);
			return glm::lookAt(position, position + FaceForward[face], up);
		}

		SceneRendererCamera FaceCamera(const glm::vec3& position, uint32_t face)
		{
			SceneRendererCamera camera;
			camera.Camera.SetPerspectiveProjectionMatrix(glm::half_pi<float>(), float(FaceSize), float(FaceSize), NearClip, FarClip);
			camera.ViewMatrix = FaceView(position, face);
			camera.Near = NearClip;
			camera.Far = FarClip;
			camera.FOV = 90.0f;
			return camera;
		}

	}

	struct ReflectionProbeBaker::Capture
	{
		std::vector<glm::vec3> Faces[6]; // linear radiance, row 0 at the top
		std::atomic<uint32_t> Ready = 0;
		std::atomic<bool> Failed = false;
	};

	void ReflectionProbeBaker::Bake(const Ref<Scene>& scene, const std::vector<UUID>& probes)
	{
		LUX_PROFILE_SCOPE_NOSTACK("ReflectionProbeBaker::Bake");
		if (IsBaking() || !scene || probes.empty())
			return;

		m_Jobs.clear();
		for (uint32_t bounce = 0; bounce < 2; bounce++)
		{
			for (const UUID probe : probes)
				m_Jobs.push_back({ probe, bounce });
		}
		m_Scene = scene;

		if (!m_Renderer)
		{
			SceneRendererSpecification specification;
			specification.ViewportWidth = FaceSize;
			specification.ViewportHeight = FaceSize;
			specification.EnableEditorRenderTargets = false;
			m_Renderer = Ref<SceneRenderer>::Create(scene, specification);
		}
		m_Renderer->SetScene(scene);
		m_Capture = std::make_shared<Capture>();
		m_Face = 0;
		m_Frame = 0;
		LUX_CONSOLE_LOG_INFO("Baking {} reflection probe(s)...", probes.size());
	}

	void ReflectionProbeBaker::Cancel()
	{
		m_Jobs.clear();
		m_Capture.reset();
		m_Scene = nullptr;
		m_Renderer = nullptr;
	}

	void ReflectionProbeBaker::Update(const Ref<Scene>& activeScene)
	{
		LUX_PROFILE_SCOPE_NOSTACK("ReflectionProbeBaker::Update");
		if (!IsBaking())
			return;
		if (activeScene != m_Scene) // another scene was opened
		{
			Cancel();
			return;
		}
		if (m_Jobs.empty())
		{
			LUX_CONSOLE_LOG_INFO("Reflection probes baked. Save the scene to keep them.");
			Cancel();
			return;
		}
		if (!m_Renderer->IsReady())
			return;

		const Job job = m_Jobs.front();
		Entity probe = m_Scene->TryGetEntityWithUUID(job.Probe);
		if (!probe || !probe.HasComponent<ReflectionProbeComponent>() || m_Capture->Failed)
		{
			if (m_Capture->Failed)
				LUX_CONSOLE_LOG_ERROR("Reflection probe bake failed: the capture could not be read back");
			m_Jobs.erase(m_Jobs.begin());
			m_Capture = std::make_shared<Capture>();
			m_Face = 0;
			m_Frame = 0;
			return;
		}

		if (m_Face == 6)
		{
			// The readbacks run on the render thread.
			if (m_Capture->Ready < 6)
				return;
			if (!Save(job.Probe, *m_Capture))
				std::erase_if(m_Jobs, [&job](const Job& other) { return other.Probe == job.Probe; });
			else
				m_Jobs.erase(m_Jobs.begin());
			m_Capture = std::make_shared<Capture>();
			m_Face = 0;
			m_Frame = 0;
			return;
		}

		SceneRendererOptions& options = m_Renderer->GetOptions();
		options.ProbeCaptureFirstBounce = job.Bounce == 0;
		// Screen-space and view-dependent effects would differ from face to face.
		options.ShowGrid = false;
		options.EnableSSR = false;
		options.EnableGTAO = false;
		options.EnableSMAA = false;
		options.EnableJumpFlood = false;
		options.EnableOcclusionCulling = false;
		options.EnablePathTracer = false;
		options.EnableRTGI = false;
		options.EnableRealtimeGI = false;
		options.ResolutionScaleMode = SceneRendererOptions::RenderResolutionScaleMode::Native;

		m_Renderer->SetViewportSize(FaceSize, FaceSize);
		const glm::vec3 position = glm::vec3(m_Scene->GetWorldSpaceTransformMatrix(probe)[3]);
		m_Scene->RenderProbeView(m_Renderer, FaceCamera(position, m_Face));
		if (++m_Frame < SettleFrames)
			return;

		Ref<Image2D> color = m_Renderer->GetHDRSceneColor();
		Renderer::Submit([color, capture = m_Capture, face = m_Face]() mutable
		{
			Buffer pixels;
			if (color)
				color->CopyToHostBuffer(pixels);
			const bool valid = color && color->GetSpecification().Format == ImageFormat::RGBA16F
				&& color->GetSpecification().Width == FaceSize && color->GetSpecification().Height == FaceSize
				&& pixels.Size >= uint64_t(FaceSize) * FaceSize * 4 * sizeof(uint16_t);
			if (valid)
			{
				std::vector<glm::vec3>& out = capture->Faces[face];
				out.resize(size_t(FaceSize) * FaceSize);
				const uint16_t* half = static_cast<const uint16_t*>(pixels.Data);
				for (size_t i = 0; i < out.size(); i++)
				{
					glm::vec3 value(glm::unpackHalf1x16(half[i * 4]), glm::unpackHalf1x16(half[i * 4 + 1]), glm::unpackHalf1x16(half[i * 4 + 2]));
					// One broken or blazing pixel would smear over the whole filtered cube.
					for (int c = 0; c < 3; c++)
						value[c] = glm::isnan(value[c]) ? 0.0f : glm::clamp(value[c], 0.0f, 500.0f);
					out[i] = value;
				}
			}
			else
			{
				capture->Failed = true;
			}
			pixels.Release();
			capture->Ready++;
		});
		m_Face++;
		m_Frame = 0;
	}

	bool ReflectionProbeBaker::Save(UUID probeID, const Capture& capture)
	{
		LUX_PROFILE_SCOPE_NOSTACK("ReflectionProbeBaker::Save");
		const glm::mat4 projection = glm::perspectiveFov(glm::half_pi<float>(), float(FaceSize), float(FaceSize), NearClip, FarClip);
		glm::mat4 viewProjection[6];
		for (uint32_t face = 0; face < 6; face++)
			viewProjection[face] = projection * FaceView(glm::vec3(0.0f), face);

		std::vector<glm::vec3> panorama(size_t(PanoramaWidth) * PanoramaHeight);
		for (uint32_t y = 0; y < PanoramaHeight; y++)
		{
			for (uint32_t x = 0; x < PanoramaWidth; x++)
			{
				// The inverse of the lookup in EquirectangularToCubeMap.glsl.
				const float phi = ((x + 0.5f) / PanoramaWidth - 0.5f) * glm::two_pi<float>();
				const float theta = (y + 0.5f) / PanoramaHeight * glm::pi<float>();
				const glm::vec3 direction(glm::sin(theta) * glm::cos(phi), glm::cos(theta), glm::sin(theta) * glm::sin(phi));

				uint32_t face = 0;
				for (uint32_t i = 1; i < 6; i++)
				{
					if (glm::dot(direction, FaceForward[i]) > glm::dot(direction, FaceForward[face]))
						face = i;
				}

				const glm::vec4 clip = viewProjection[face] * glm::vec4(direction, 0.0f);
				// The viewport is flipped: NDC y = +1 is the top row.
				const glm::vec2 pixel = glm::clamp(glm::vec2(clip.x / clip.w * 0.5f + 0.5f, 0.5f - clip.y / clip.w * 0.5f) * float(FaceSize) - 0.5f,
					glm::vec2(0.0f), glm::vec2(FaceSize - 1.0f));
				const uint32_t x0 = uint32_t(pixel.x), y0 = uint32_t(pixel.y);
				const uint32_t x1 = std::min(x0 + 1, FaceSize - 1), y1 = std::min(y0 + 1, FaceSize - 1);
				const glm::vec2 f = pixel - glm::vec2(x0, y0);
				const std::vector<glm::vec3>& image = capture.Faces[face];
				panorama[size_t(y) * PanoramaWidth + x] = glm::mix(
					glm::mix(image[y0 * FaceSize + x0], image[y0 * FaceSize + x1], f.x),
					glm::mix(image[y1 * FaceSize + x0], image[y1 * FaceSize + x1], f.x), f.y);
			}
		}

		const std::filesystem::path path = Project::GetActiveAssetDirectory() / "Probes" / (std::to_string(static_cast<uint64_t>(probeID)) + ".hdr");
		std::error_code error;
		std::filesystem::create_directories(path.parent_path(), error);
		if (error || !stbi_write_hdr(path.string().c_str(), PanoramaWidth, PanoramaHeight, 3, &panorama[0].x))
		{
			LUX_CONSOLE_LOG_ERROR("Reflection probe bake failed: could not write {}", path.string());
			return false;
		}

		Ref<EditorAssetManager> assets = Project::GetEditorAssetManager();
		const AssetHandle handle = assets ? assets->ImportAsset(path) : AssetHandle(0);
		if (!handle)
		{
			LUX_CONSOLE_LOG_ERROR("Reflection probe bake failed: could not import {}", path.string());
			return false;
		}
		// A rebake keeps the handle: drop the previous image.
		AssetManager::ReloadData(handle);

		Entity probe = m_Scene->TryGetEntityWithUUID(probeID);
		probe.GetComponent<ReflectionProbeComponent>().BakedEnvironment = handle;
		return true;
	}

}

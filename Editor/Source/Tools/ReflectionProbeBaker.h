// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Core/Ref.h"
#include "Lux/Core/UUID.h"
#include "Lux/Renderer/SceneRenderer.h"
#include "Lux/Scene/Scene.h"

#include <memory>
#include <vector>

namespace Lux {

	// Bakes reflection probes in the editor with the rasteriser: six views from each probe's centre,
	// stitched into an HDR panorama saved as Assets/Probes/<entity>.hdr, which the engine then loads,
	// filters and exports like any environment map. Two bounces: first without the sky on surfaces
	// (else a closed room bakes the sky into its walls), then with the first bake lighting the scene.
	class ReflectionProbeBaker
	{
	public:
		void Bake(const Ref<Scene>& scene, const std::vector<UUID>& probes);
		// Once per frame while the scene is being edited. Renders at most one probe face.
		void Update(const Ref<Scene>& activeScene);
		void Cancel();
		bool IsBaking() const { return m_Scene != nullptr; }

	private:
		struct Capture;
		struct Job
		{
			UUID Probe;
			uint32_t Bounce = 0;
		};
		bool Save(UUID probe, const Capture& capture);

		Ref<Scene> m_Scene;
		Ref<SceneRenderer> m_Renderer;
		std::vector<Job> m_Jobs;
		std::shared_ptr<Capture> m_Capture;
		uint32_t m_Face = 0;
		uint32_t m_Frame = 0; // frames rendered for the current face
	};

}

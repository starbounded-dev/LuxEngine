// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Editor/EditorPanel.h"
#include "Lux/Editor/EnvironmentTools.h"

#include <functional>

namespace Lux {

	// Sky, weather, water and grass in one place: each row turns an effect on, creating what it needs.
	class EnvironmentPanel : public EditorPanel
	{
	public:
		// `view` says where the editor camera looks; new things are placed there.
		explicit EnvironmentPanel(std::function<EnvironmentTools::View()> view) : m_View(std::move(view)) {}
		void OnImGuiRender(bool& isOpen) override;
		void SetSceneContext(const Ref<Scene>& scene) override { m_Scene = scene; m_River = 0; }
		void OnClose() override { m_Painting = false; } // a closed panel holds no brush

		// The Scene View brush. The editor asks IsPainting, then reports the ground point under the mouse.
		bool IsPainting() const { return m_Painting && m_Scene; }
		void StopPainting() { m_Painting = false; }
		float GetBrushRadius() const { return m_Brush == Brush::River ? m_RiverWidth * 0.5f : m_BrushRadius; }
		void Stroke(const glm::vec3& point, bool pressed, bool erase);
		void EndStroke(); // records the stroke as one undo step

	private:
		enum class Brush { Grass = 0, River, Mist };

		void DrawBrush();
		void ScatterGrass();
		AssetHandle GrassMesh(); // copies the tuft into the project when it has none; 0 on failure

		std::function<EnvironmentTools::View()> m_View;
		Ref<Scene> m_Scene;
		EnvironmentTools::GrassSettings m_Grass;
		std::string m_GrassResult;
		bool m_Painting = false, m_Stroked = false;
		Brush m_Brush = Brush::Grass;
		float m_BrushRadius = 4.0f, m_Density = 2.0f, m_RiverWidth = 8.0f;
		AssetHandle m_BrushMesh = 0; // 0: the grass tuft
		glm::vec3 m_LastDab{ 0.0f };
		UUID m_River = 0; // the river the next click extends
	};

}

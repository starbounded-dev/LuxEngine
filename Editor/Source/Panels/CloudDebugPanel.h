// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Editor/EditorPanel.h"
#include "Lux/Renderer/SceneRenderer.h"

namespace Lux {

	// Debug views, march settings and timing of the volumetric clouds. Editor only.
	class CloudDebugPanel : public EditorPanel
	{
	public:
		void SetContext(const Ref<SceneRenderer>& renderer) { m_Renderer = renderer; }
		void OnImGuiRender(bool& isOpen) override;

	private:
		void DrawDebugViewTab();
		void DrawMarchTab();

		Ref<SceneRenderer> m_Renderer;
	};

}

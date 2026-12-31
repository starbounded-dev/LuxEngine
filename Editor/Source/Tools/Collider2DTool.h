// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Editor/EditorCamera.h"
#include "Lux/Scene/Collider2DHandles.h"

#include <optional>

namespace Lux
{
	// Edits the selected entity's 2D colliders in the Scene View: the 2D Collider tool, then drag the
	// handles; Shift+click removes a polygon or edge point. One drag is one undo step. Main thread only.
	class Collider2DTool
	{
	public:
		// Call inside the Scene View window, after its image. `selected` is empty when editing is not allowed.
		void OnViewport(Entity selected, const EditorCamera& camera, const glm::vec2* imageBounds, bool viewportHovered);

		// Whether the selected collider is being edited: the gizmo steps aside.
		bool IsEditing() const { return m_Editing; }
		void SetEnabled(bool enabled) { m_Enabled = enabled; }
		// Whether the mouse is on a handle: a click there is not a selection.
		bool IsHot() const { return m_Hot; }

	private:
		void EndDrag();

		Entity m_Entity;
		std::optional<Collider2DHandles::Handle> m_Drag;
		bool m_Enabled = false;
		bool m_Editing = false;
		bool m_Hot = false;
		bool m_Changed = false;
		bool m_WasDown = false;
	};
}

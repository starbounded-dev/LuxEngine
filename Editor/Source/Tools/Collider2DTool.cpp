// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "Collider2DTool.h"
#include "Lux/Debug/Profiler.h"
#include "Lux/Scene/Scene.h" // Entity's template members

#include "Lux/Core/Input.h"
#include "Lux/Editor/EditorStack.h"
#include "Lux/Scene/Components.h"

#include <imgui.h>
#include <glm/gtc/matrix_transform.hpp>

namespace Lux
{
	void Collider2DTool::EndDrag()
	{
		if (m_Drag && m_Changed && m_Entity)
			EditorStack::Get().MarkEntitiesEdited({ m_Entity.GetUUID() }, "Edit 2D collider");
		m_Drag.reset();
		m_Changed = false;
	}

	void Collider2DTool::OnViewport(Entity selected, const EditorCamera& camera, const glm::vec2* imageBounds, bool viewportHovered)
	{
		LUX_PROFILE_SCOPE_NOSTACK("Collider2DTool::OnViewport");
		const bool hasCollider = selected && (selected.HasComponent<BoxCollider2DComponent>() || selected.HasComponent<CircleCollider2DComponent>()
			|| selected.HasComponent<CapsuleCollider2DComponent>() || selected.HasComponent<PolygonCollider2DComponent>()
			|| selected.HasComponent<EdgeCollider2DComponent>());
		if (m_Entity != selected)
		{
			// The old entity may be gone with its scene, so an unfinished drag is dropped, not recorded.
			m_Drag.reset();
			m_Changed = false;
			m_Entity = selected;
		}
		const bool down = Input::IsMouseButtonDown(MouseButton::Left);
		const bool pressed = down && !m_WasDown;
		m_WasDown = down;
		m_Hot = false;
		m_Editing = hasCollider && m_Enabled;
		if (!hasCollider)
			return;

		const float unit = ImGui::GetFontSize();
		ImGui::SetCursorScreenPos(ImVec2(imageBounds[0].x + unit * 0.5f, imageBounds[1].y - ImGui::GetFrameHeight() - unit * 0.5f));
		if (ImGui::Button(m_Enabled ? "Done Editing##collider2d" : "Edit Collider##collider2d"))
			m_Enabled = !m_Enabled;
		m_Hot = ImGui::IsItemHovered();
		ImGui::SetItemTooltip("Drag the handles to shape the 2D collider. Shift+click removes a polygon or edge point.");
		if (!m_Editing)
		{
			EndDrag();
			return;
		}

		const glm::vec2 min = imageBounds[0], size = imageBounds[1] - imageBounds[0];
		if (size.x <= 1.0f || size.y <= 1.0f)
			return;
		// PhysicsScene2D places the body with the entity's own translation and Z rotation.
		const auto& transform = selected.GetComponent<TransformComponent>();
		const glm::mat4 body = glm::translate(glm::mat4(1.0f), transform.Translation)
			* glm::rotate(glm::mat4(1.0f), transform.GetRotationEuler().z, glm::vec3(0.0f, 0.0f, 1.0f));
		const glm::mat4 viewProjection = camera.GetViewProjection();
		const glm::vec2 mouse(Input::GetMouseX(), Input::GetMouseY());

		const auto toScreen = [&](glm::vec2 local, glm::vec2& screen)
		{
			const glm::vec4 clip = viewProjection * body * glm::vec4(local, 0.0f, 1.0f);
			if (clip.w <= 0.0f)
				return false;
			screen = min + glm::vec2(clip.x / clip.w * 0.5f + 0.5f, 0.5f - clip.y / clip.w * 0.5f) * size;
			return true;
		};

		std::vector<Collider2DHandles::Handle> handles = Collider2DHandles::Get(selected);
		const float radius = unit * 0.32f;
		const bool navigating = Input::IsKeyPressed(Key::LeftAlt) || Input::IsMouseButtonDown(MouseButton::Right) || Input::IsMouseButtonDown(MouseButton::Middle);
		const Collider2DHandles::Handle* hovered = nullptr;
		if (viewportHovered && !navigating && !m_Hot)
		{
			float best = radius * 1.6f;
			for (const auto& handle : handles)
			{
				glm::vec2 screen;
				if (toScreen(handle.Position, screen) && glm::distance(screen, mouse) < best)
				{
					best = glm::distance(screen, mouse);
					hovered = &handle;
				}
			}
		}

		if (pressed && hovered && !m_Drag)
		{
			if (Input::IsKeyPressed(Key::LeftShift) || Input::IsKeyPressed(Key::RightShift))
			{
				if (Collider2DHandles::Remove(selected, *hovered))
				{
					EditorStack::Get().MarkEntitiesEdited({ selected.GetUUID() }, "Remove collider point");
					hovered = nullptr;
					handles = Collider2DHandles::Get(selected);
				}
			}
			else
				m_Drag = *hovered;
		}

		if (m_Drag && down)
		{
			// The mouse ray against the body's plane, then into body space.
			const glm::mat4 inverseViewProjection = glm::inverse(viewProjection);
			const glm::vec2 ndc((mouse.x - min.x) / size.x * 2.0f - 1.0f, 1.0f - (mouse.y - min.y) / size.y * 2.0f);
			const glm::vec4 nearPoint = inverseViewProjection * glm::vec4(ndc, 0.0f, 1.0f);
			const glm::vec4 farPoint = inverseViewProjection * glm::vec4(ndc, 1.0f, 1.0f);
			const glm::mat4 inverseBody = glm::inverse(body);
			const glm::vec3 origin = glm::vec3(inverseBody * (nearPoint / nearPoint.w));
			const glm::vec3 direction = glm::vec3(inverseBody * (farPoint / farPoint.w)) - origin;
			// A press without movement changes nothing, so a click on a midpoint adds no point.
			glm::vec2 handleScreen;
			const bool moved = m_Changed || (toScreen(m_Drag->Position, handleScreen) && glm::distance(handleScreen, mouse) > 3.0f);
			if (moved && std::abs(direction.z) > 1e-8f)
			{
				const glm::vec2 local = glm::vec2(origin) + glm::vec2(direction) * (-origin.z / direction.z);
				m_Changed |= Collider2DHandles::Drag(selected, *m_Drag, local);
				handles = Collider2DHandles::Get(selected);
				hovered = nullptr;
			}
		}
		else
			EndDrag();

		m_Hot |= m_Drag.has_value() || hovered != nullptr;

		ImDrawList* drawList = ImGui::GetWindowDrawList();
		drawList->PushClipRect(ImVec2(min.x, min.y), ImVec2(imageBounds[1].x, imageBounds[1].y), true);
		for (const auto& handle : handles)
		{
			glm::vec2 screen;
			if (!toScreen(handle.Position, screen))
				continue;
			const bool midpoint = handle.Type == Collider2DHandles::Kind::Midpoint;
			const bool active = hovered == &handle || (m_Drag && m_Drag->Collider == handle.Collider
				&& m_Drag->Type == handle.Type && m_Drag->Index == handle.Index);
			const float r = midpoint ? radius * 0.7f : radius;
			const ImU32 fill = active ? IM_COL32(255, 204, 51, 255) : midpoint ? IM_COL32(40, 40, 40, 200) : IM_COL32(235, 235, 235, 255);
			drawList->AddCircleFilled(ImVec2(screen.x, screen.y), r, fill);
			drawList->AddCircle(ImVec2(screen.x, screen.y), r, IM_COL32(40, 200, 90, 255), 0, 2.0f);
		}
		drawList->PopClipRect();
	}
}

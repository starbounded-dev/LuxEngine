// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Editor/EditorCamera.h"
#include "Lux/Core/Assert.h"
#include "Lux/Renderer/Framebuffer.h"
#include "Lux/Renderer/Image.h"
#include "Lux/Renderer/SceneRenderer.h"
#include "Lux/Scene/Scene.h"

#include <imgui/imgui.h>
#include <imgui/imgui_internal.h>

#include <algorithm>
#include <functional>
#include <string>
#include <utility>

namespace Lux
{
	class Viewport : public RefCounted
	{
	public:
		enum class DisplayMode
		{
			Lit = 0,
			SelectedWireframe = 1
		};

	public:
		Viewport(std::string name = "Viewport")
			: m_Name(std::move(name)), m_Camera(60.0f, 1600.0f, 900.0f, 0.1f, 10000.0f)
		{
		}

		void Init(Ref<Scene> scene, const FramebufferSpecification& framebufferSpec, const SceneRendererSpecification& rendererSpec)
		{
			m_Framebuffer = Framebuffer::Create(framebufferSpec);
			m_Renderer = Ref<SceneRenderer>::Create(scene, rendererSpec);
			m_Camera = EditorCamera(60.0f, (float)framebufferSpec.Width, (float)framebufferSpec.Height, 0.1f, 10000.0f);
			m_Camera.SetActive(true);

			if (scene)
				scene->SetTargetFramebuffer(m_Framebuffer);
		}

		// A viewport that only presents its SceneRenderer's output. It has no framebuffer of its own:
		// that one only exists as a target for the scene's 2D renderer and the editor overlays.
		void InitRenderer(Ref<Scene> scene, const SceneRendererSpecification& rendererSpec)
		{
			m_Renderer = Ref<SceneRenderer>::Create(scene, rendererSpec);
		}

		void Shutdown()
		{
			m_Renderer.reset();
			m_Framebuffer.reset();
		}

		void SetScene(Ref<Scene> scene)
		{
			if (scene && m_Framebuffer)
				scene->SetTargetFramebuffer(m_Framebuffer);

			if (m_Renderer)
				m_Renderer->SetScene(scene);
		}

		// SyncSize, then points the scene's own 2D renderer at this viewport's framebuffer. Only the
		// viewport that owns the scene's 2D target calls this; the scene cameras' aspect is set by the
		// caller (Scene::OnViewportResize), since several viewports can show one scene.
		void SyncSceneViewport(Ref<Scene> scene)
		{
			if (!scene || !SyncSize())
				return;

			scene->SetTargetFramebuffer(m_Framebuffer);
		}

		// Resizes the renderer, framebuffer and editor camera to the panel. Returns false while the
		// panel has no usable size yet.
		bool SyncSize()
		{
			if ((!m_Framebuffer && !m_Renderer) || m_Size.x <= 1.0f || m_Size.y <= 1.0f)
				return false;

			// The panel size in pixels is the *output* size; the renderer decides the actual render
			// resolution from it (native, a fraction, or an absolute target). Everything that
			// defines what is rendered - framebuffer, camera aspect, scene viewport - has to follow
			// the render size, not the panel, or a fixed-resolution render comes out distorted.
			const glm::uvec2 outputSize = GetOutputSize();
			if (m_Renderer)
				m_Renderer->SetViewportSize(outputSize.x, outputSize.y);

			const glm::uvec2 renderSize = GetRenderSize();
			const uint32_t width = renderSize.x;
			const uint32_t height = renderSize.y;

			if (m_Framebuffer && (m_Framebuffer->GetWidth() != width || m_Framebuffer->GetHeight() != height))
				m_Framebuffer->Resize(width, height);
			m_Camera.SetViewportBounds(0, 0, width, height);

			return true;
		}

		// Physical output requested from the renderer. The panel can change size independently
		// during a drag, with UpdateImageBounds fitting the current render into the live panel.
		glm::uvec2 GetOutputSize() const
		{
			return m_OutputSize;
		}

		// Resolution the scene is actually rendered at. Matches the panel's pixels unless the
		// renderer is scaling (or pinned to an absolute target).
		glm::uvec2 GetRenderSize() const
		{
			if (m_Renderer && m_Renderer->GetViewportWidth() > 0 && m_Renderer->GetViewportHeight() > 0)
				return { m_Renderer->GetViewportWidth(), m_Renderer->GetViewportHeight() };

			return GetOutputSize();
		}

		// isOpen, when given, adds a close button to the window.
		bool BeginImGui(bool* isOpen = nullptr)
		{
			const bool visible = ImGui::Begin(m_Name.c_str(), isOpen);
			m_Visible = visible;
			m_PlatformViewportID = ImGui::GetWindowViewport()->ID;
			m_OverlayFontSize = ImGui::GetFontSize();
			if (!visible)
			{
				m_Focused = false;
				m_Hovered = false;
				return false;
			}

			if (m_Toolbar)
				m_Toolbar();

			const ImVec2 viewportMinRegion = {ImGui::GetWindowContentRegionMin().x, ImGui::GetCursorPosY()};
			const ImVec2 viewportMaxRegion = ImGui::GetWindowContentRegionMax();
			const ImVec2 viewportOffset = ImGui::GetWindowPos();

			m_Bounds[0] = { viewportMinRegion.x + viewportOffset.x, viewportMinRegion.y + viewportOffset.y };
			m_Bounds[1] = { viewportMaxRegion.x + viewportOffset.x, viewportMaxRegion.y + viewportOffset.y };

			m_Focused = ImGui::IsWindowFocused();
			m_Hovered = ImGui::IsWindowHovered() && ImGui::GetMousePos().y >= m_Bounds[0].y;

			// Avoid propagating zero-sized dock/drag transitions into the renderer.
			const ImVec2 viewportPanelSize = ImGui::GetContentRegionAvail();
			if (viewportPanelSize.x > 1.0f && viewportPanelSize.y > 1.0f)
			{
				m_Size = { viewportPanelSize.x, viewportPanelSize.y };

				// Each new extent replaces an entire set of GPU targets. Older sets stay alive
				// until their frames retire. Commit once on splitter release, or on a repeated
				// extent for native window resizes where ImGui may never see the mouse press.
				// Match ImGui's draw data when the backend supplies only the global scale.
				ImVec2 scale = ImGui::GetWindowViewport()->FramebufferScale;
				if (scale.x <= 0.0f || scale.y <= 0.0f)
					scale = ImGui::GetIO().DisplayFramebufferScale;
				if (scale.x > 0.0f && scale.y > 0.0f)
				{
					const glm::uvec2 pixels = PhysicalSize(m_Size * glm::vec2(scale.x, scale.y));
					if (m_LastPanelPixels.x == 0 || ImGui::IsMouseReleased(ImGuiMouseButton_Left) ||
						(!ImGui::IsMouseDown(ImGuiMouseButton_Left) && pixels == m_LastPanelPixels))
						m_OutputSize = pixels;
					m_LastPanelPixels = pixels;
				}
			}

			UpdateImageBounds();

			return m_Size.x > 1.0f && m_Size.y > 1.0f;
		}

		// Drawn across the top of the window, above the image. It leaves the cursor where the image starts.
		void SetToolbar(std::function<void()> toolbar) { m_Toolbar = std::move(toolbar); }

		void EndImGui()
		{
			ImGui::End();
		}

		Ref<Image2D> GetDisplayImage()
		{
			if (m_Renderer && m_Renderer->GetFinalPassImage())
				return m_Renderer->GetFinalPassImage();

			return m_Framebuffer ? m_Framebuffer->GetImage(0) : nullptr;
		}

		// Output size in pixels, for viewports drawn inside another panel instead of their own
		// window and for a pinned capture size (BeginImGui sets it for window-owning viewports).
		// Takes effect on SyncSize.
		void SetSize(const glm::vec2& size)
		{
			m_Size = size;
			m_OutputSize = PhysicalSize(size);
			m_LastPanelPixels = {};
		}

		Ref<Framebuffer> GetFramebuffer() const { return m_Framebuffer; }
		Ref<SceneRenderer> GetSceneRenderer() const { return m_Renderer; }
		EditorCamera& GetCamera() { return m_Camera; }
		const EditorCamera& GetCamera() const { return m_Camera; }

		const glm::vec2& GetSize() const { return m_Size; }
		// Screen-space rect of the whole panel. Use for overlays anchored to the panel (toolbar,
		// stats HUD, corner widgets).
		const glm::vec2* GetBounds() const { return m_Bounds; }
		ImGuiID GetPlatformViewportID() const
		{
			return m_PlatformViewportID;
		}
		float GetOverlayFontSize() const
		{
			return m_OverlayFontSize;
		}
		// Prepare a corner overlay for the same platform window as the scene panel. Insets
		// reserve room for neighboring overlays; limits apply to its entire window, not just text.
		bool PrepareOverlay(ImVec2 corner, ImVec2 inset = {}, float maximumWidth = 0.0f) const
		{
			if (!m_Visible)
				return false;
			const ImVec2 gap = ImGui::GetStyle().ItemSpacing;
			const ImVec2 minimum{m_Bounds[0].x + gap.x + (corner.x == 0.0f ? inset.x : 0.0f),
								 m_Bounds[0].y + gap.y + (corner.y == 0.0f ? inset.y : 0.0f)};
			const ImVec2 maximum{m_Bounds[1].x - gap.x - (corner.x == 1.0f ? inset.x : 0.0f),
								 m_Bounds[1].y - gap.y - (corner.y == 1.0f ? inset.y : 0.0f)};
			ImVec2 size{maximum.x - minimum.x, maximum.y - minimum.y};
			if (maximumWidth > 0.0f)
				size.x = std::min(size.x, maximumWidth);
			if (size.x < 1.0f || size.y < 1.0f)
				return false;
			ImGui::SetNextWindowViewport(m_PlatformViewportID);
			ImGui::SetNextWindowPos(
				{corner.x == 0.0f ? minimum.x : maximum.x, corner.y == 0.0f ? minimum.y : maximum.y},
				ImGuiCond_Always, corner);
			ImGui::SetNextWindowSizeConstraints({1.0f, 1.0f}, size);
			return true;
		}
		// Begin after PrepareOverlay; the caller always owns the matching ImGui::End.
		bool BeginOverlay(const char* name, ImGuiWindowFlags flags) const
		{
			const bool visible = ImGui::Begin(name, nullptr, flags);
			auto* scene = ImGui::FindWindowByName(m_Name.c_str());
			LUX_CORE_VERIFY(scene, "Scene View overlay requires its owner window");
			auto* owner = scene->RootWindowDockTree;
			auto* overlay = ImGui::GetCurrentWindow();
			if (ImGui::FindWindowDisplayIndex(owner) > ImGui::FindWindowDisplayIndex(overlay))
			{
				// Focusing a floating scene brings it above existing overlays. Insert the overlay
				// immediately above it without changing focus or lifting it over later popups.
				ImGui::BringWindowToDisplayBehind(overlay, owner);
				ImGui::BringWindowToDisplayBehind(owner, overlay);
			}
			return visible;
		}
		// The mouse in the space the bounds are in (the desktop, with multi-viewports). Input::GetMouseX is relative
		// to the main window, so it misses by the window's position unless that window sits at the desktop origin.
		static glm::vec2 MousePosition() { const ImVec2 mouse = ImGui::GetMousePos(); return { mouse.x, mouse.y }; }
		// Screen-space rect of the rendered image inside the panel. Equal to the panel rect unless
		// the render aspect differs, in which case the image is centred and letterboxed. Anything
		// mapping screen position to scene position - mouse picking, ImGuizmo - must use this, or
		// it will be offset by the bars.
		const glm::vec2* GetImageBounds() const { return m_ImageBounds; }
		glm::vec2 GetImageSize() const { return m_ImageBounds[1] - m_ImageBounds[0]; }
		bool IsFocused() const { return m_Focused; }
		bool IsHovered() const { return m_Hovered; }
		// True only when the viewport is the active, non-collapsed tab (false when another panel,
		// e.g. Beam, is docked on top of it). Use this to gate the viewport overlays.
		bool IsVisible() const { return m_Visible; }
		void Hide()
		{
			m_Visible = m_Focused = m_Hovered = false;
			m_PlatformViewportID = 0;
			m_Camera.SetActive(false);
		}

		DisplayMode GetDisplayMode() const { return m_DisplayMode; }
		void SetDisplayMode(DisplayMode displayMode) { m_DisplayMode = displayMode; }
		bool IsSelectedWireframeMode() const { return m_DisplayMode == DisplayMode::SelectedWireframe; }

	private:
		static glm::uvec2 PhysicalSize(const glm::vec2& size)
		{
			return glm::uvec2(glm::max(glm::round(size), glm::vec2(1.0f)));
		}

		// Fit the render aspect inside the panel and centre it, so a render whose aspect differs
		// from the panel is letterboxed instead of stretched. Aspects that match produce the full
		// panel rect and no bars, which is the usual case.
		void UpdateImageBounds()
		{
			const glm::uvec2 renderSize = GetRenderSize();
			if (m_Size.x <= 1.0f || m_Size.y <= 1.0f || renderSize.x == 0 || renderSize.y == 0)
			{
				m_ImageBounds[0] = m_Bounds[0];
				m_ImageBounds[1] = m_Bounds[1];
				return;
			}

			const float renderAspect = (float)renderSize.x / (float)renderSize.y;
			const float panelAspect = m_Size.x / m_Size.y;

			glm::vec2 imageSize = m_Size;
			if (panelAspect > renderAspect)
				imageSize.x = m_Size.y * renderAspect; // panel is wider - bars left/right
			else if (panelAspect < renderAspect)
				imageSize.y = m_Size.x / renderAspect; // panel is taller - bars top/bottom

			const glm::vec2 offset = (m_Size - imageSize) * 0.5f;
			m_ImageBounds[0] = m_Bounds[0] + offset;
			m_ImageBounds[1] = m_ImageBounds[0] + imageSize;
		}

		std::string m_Name;
		std::function<void()> m_Toolbar;
		ImGuiID m_PlatformViewportID = 0;
		float m_OverlayFontSize = 0.0f;
		Ref<Framebuffer> m_Framebuffer;
		Ref<SceneRenderer> m_Renderer;
		EditorCamera m_Camera;
		glm::vec2 m_Size = { 0.0f, 0.0f };          // window units
		glm::uvec2 m_OutputSize = { 1, 1 };
		glm::uvec2 m_LastPanelPixels = {};
		glm::vec2 m_Bounds[2] = {};
		glm::vec2 m_ImageBounds[2] = {};
		bool m_Focused = false;
		bool m_Hovered = false;
		bool m_Visible = false;
		DisplayMode m_DisplayMode = DisplayMode::Lit;
	};
}

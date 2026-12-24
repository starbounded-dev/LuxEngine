// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "StartupSplash.h"
#include "StartupWindow.h"

#include "Lux/Core/Application.h"
#include "Lux/Core/Version.h"
#include "Lux/ImGui/Colors.h"
#include "Lux/ImGui/ImGuiFonts.h"
#include "Lux/ImGui/ImGuiUtilities.h"
#include "Lux/Renderer/RHI/RHIDevice.h"

#include <imgui/imgui.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <format>

namespace Lux {

	namespace {

		// The hand-off ends after this many frames in a row with no pipeline compiling. Three are for the
		// main window: Run() presents a frame while it builds the next, and the dockspace lays itself out
		// during the first. The rest are for the scene's pipelines: the panels get their size in the second
		// frame, the third creates the pipelines, and the render thread queues them during the fourth.
		constexpr uint32_t k_HandOffFrames = 6;

		// Finish() draws at most this many frames (about half a second) waiting for the maximize.
		constexpr uint32_t k_MaximizeWaitFrames = 30;

		// The splash waits this long for pipelines at most; after it the editor opens and the passes that
		// miss one stay skipped until it is ready.
		constexpr std::chrono::seconds k_PipelineWait{60};

	}

	StartupSplash::StartupSplash()
	{
		LUX_CORE_VERIFY(ImGui::GetCurrentContext(), "The startup splash needs ImGui (ApplicationSpecification::EnableImGui)");
		LUX_CORE_ASSERT(!s_Instance, "Only one startup splash at a time");
		s_Instance = this;
		// On Linux the native window only covers the start: the main window is shown as the card all the same
		// (it has to be maximized before the editor lays out), and Report closes the native one over it.
#ifdef LUX_PLATFORM_LINUX
		m_Native = false;
#else
		m_Native = StartupWindow::IsOpen();
#endif
		m_OwnWindow = (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable) != 0;

		// Without platform viewports the splash can only draw inside the main window, so that window
		// is the card until Finish(). Otherwise (own window, or a fullscreen main window, which keeps
		// its mode) the main window is placed now, while it is still hidden.
		Application& app = Application::Get();
		Window& window = app.GetWindow();
		m_WindowIsCard = !m_Native && !m_OwnWindow && !app.GetSpecification().Fullscreen;
		if (m_WindowIsCard)
		{
			const float scale = ImGui::GetStyle()._MainScale;
			window.SetSize(static_cast<uint32_t>(std::round(StartupCard::Width * scale)), static_cast<uint32_t>(std::round(StartupCard::Height * scale)));
			window.CenterWindow();
		}
		else
		{
			app.PlaceWindow();
		}

		if (!m_Native && !m_OwnWindow)
			window.Show();
	}

	StartupSplash::~StartupSplash()
	{
		s_Instance = nullptr;
		// The main window first: closing the splash while it is the only window would hand the foreground to
		// another application.
		Application::Get().GetWindow().Show();
		StartupWindow::Close();
	}

	void StartupSplash::Report(float progress, std::string status)
	{
		StartupWindow::SetStatus(progress, status);
		// Hand-off frames are Run()'s own; a startup frame there would nest inside one.
		if (!s_Instance || s_Instance->m_Finished)
			return;

		LUX_CORE_ASSERT(Application::IsMainThread(), "The startup splash is drawn with ImGui, on the main thread");
		s_Instance->m_Progress = std::clamp(progress, 0.0f, 1.0f);
		s_Instance->m_Status = std::move(status);
		// Also with the native window: a startup frame hands the work queued so far to the render thread.
		Application::Get().RenderStartupFrame([]()
			{
				if (!s_Instance->m_Native)
					s_Instance->Draw();
			});
		if (!s_Instance->m_Native)
			StartupWindow::Close();
	}

	void StartupSplash::Finish()
	{
		LUX_CORE_ASSERT(Application::IsMainThread(), "The startup splash is drawn with ImGui, on the main thread");
		LUX_CORE_ASSERT(!m_Finished, "StartupSplash::Finish called twice");
		m_Finished = true;
		if (!m_WindowIsCard)
			return;

		Application& app = Application::Get();
		Window& window = app.GetWindow();
		const ApplicationSpecification& specification = app.GetSpecification();

		// The application's size first, even when maximizing: the window manager restores a
		// maximized window to the size it had before, which would otherwise be the card's.
		window.SetSize(specification.WindowWidth, specification.WindowHeight);
		app.PlaceWindow();
		m_WindowIsCard = false;
		if (!specification.StartMaximized)
			return;

		// A frame laid out at a smaller size would pull floating ImGui windows into it, and ImGui
		// saves where they end up, so the owner's first frame has to wait for the maximize.
		GLFWwindow* nativeWindow = window.GetNativeWindow();
		for (uint32_t frame = 0; frame < k_MaximizeWaitFrames; frame++)
		{
			if (glfwGetWindowAttrib(nativeWindow, GLFW_MAXIMIZED))
				return;
			app.RenderStartupFrame([this]() { Draw(); });
		}

		if (!glfwGetWindowAttrib(nativeWindow, GLFW_MAXIMIZED))
			LUX_CORE_WARN_TAG("StartupSplash", "The window manager has not maximized the main window after {} frames; continuing at its current size", k_MaximizeWaitFrames);
	}

	bool StartupSplash::DrawUntilPresented()
	{
		LUX_CORE_ASSERT(m_Finished, "Call StartupSplash::Finish at the end of OnAttach, before the hand-off frames");
		const auto now = std::chrono::steady_clock::now();
		if (m_HandOffStart == std::chrono::steady_clock::time_point{})
			m_HandOffStart = now;

		// The path tracer's own pipelines take up to a minute and have a fallback: they do not count.
		const uint32_t background = RHIDevice::BackgroundCompileCount(), warming = RHIDevice::WarmingPipelineCount();
		const uint32_t pending = background > warming ? background - warming : 0;
		if (pending > 0 && now - m_HandOffStart < k_PipelineWait)
		{
			m_HandOffFrames = 0;
			m_Status = std::format("Preparing shaders for your graphics card, {} left", pending);
			StartupWindow::SetStatus(m_Progress, m_Status);
		}
		else if (m_HandOffFrames++ >= k_HandOffFrames)
		{
			return false;
		}

		if (!m_Native)
			Draw();
		return true;
	}

	void StartupSplash::Draw() const
	{
		const float scale = ImGui::GetStyle()._MainScale;
		const auto S = [scale](int value) { return std::round(static_cast<float>(value) * scale); };

		const ImGuiViewport* mainViewport = ImGui::GetMainViewport();
		const ImVec2 size(S(StartupCard::Width), S(StartupCard::Height));
		ImGui::SetNextWindowPos(mainViewport->GetWorkCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
		ImGui::SetNextWindowSize(size, ImGuiCond_Always);
		if (m_OwnWindow)
		{
			// NoAutoMerge keeps it a platform window of its own although it sits over the main one.
			ImGuiWindowClass windowClass;
			windowClass.ViewportFlagsOverrideSet = ImGuiViewportFlags_NoDecoration | ImGuiViewportFlags_NoAutoMerge;
			ImGui::SetNextWindowClass(&windowClass);
		}

		constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize
			| ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoDocking;

		ImGuiEx::ScopedStyleStack style(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f), ImGuiStyleVar_WindowBorderSize, 0.0f, ImGuiStyleVar_WindowRounding, 0.0f);
		ImGuiEx::ScopedColour background(ImGuiCol_WindowBg, Colors::Brand::ground);
		if (ImGui::Begin("##lux_startup_splash", nullptr, flags))
		{
			// Over the owner's windows during the hand-off when it shares their viewport (Linux).
			ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());

			ImDrawList* drawList = ImGui::GetWindowDrawList();
			const ImVec2 origin = ImGui::GetWindowPos();
			const ImVec2 max(origin.x + size.x, origin.y + size.y);

			// Drawn in the main window, the rest of that window is the splash's ground too.
			if (!m_OwnWindow)
			{
				drawList->PushClipRectFullScreen();
				drawList->AddRectFilled(mainViewport->Pos, ImVec2(mainViewport->Pos.x + mainViewport->Size.x, mainViewport->Pos.y + mainViewport->Size.y), Colors::Brand::ground);
				drawList->PopClipRect();
			}

			using namespace StartupCard;
			ImGuiEx::Draw::DotGrid(drawList, ImVec2(origin.x + S(DotGridLeft), origin.y), ImVec2(max.x, origin.y + S(StatusY)), S(DotPitch), std::max(1.0f, S(DotSize)), Colors::Theme::muted);

			const ImVec2 markMin(origin.x + S(MarkX), origin.y + S(MarkY));
			const float markSize = S(MarkSize);
			const float clearSpace = S(MarkClearSpace);
			drawList->AddRectFilled(ImVec2(markMin.x - clearSpace, markMin.y - clearSpace), ImVec2(markMin.x + markSize + clearSpace, markMin.y + markSize + clearSpace), Colors::Brand::ground);
			ImGuiEx::Draw::LuxMark(drawList, markMin, markSize, Colors::Brand::ink, Colors::Brand::lux);

			ImFont* textFont = ImGuiEx::Fonts::Get("Default");
			const float left = origin.x + S(Margin);
			drawList->AddText(ImGuiEx::Fonts::Get("Display"), S(WordmarkSize), ImVec2(left, origin.y + S(WordmarkY)), Colors::Brand::ink, LUX_EDITOR_NAME);
			drawList->AddText(textFont, S(TextSize), ImVec2(left, origin.y + S(VersionY)), Colors::Brand::inkMuted, LUX_VERSION_DISPLAY);

			const float statusY = origin.y + S(StatusY);
			const ImVec4 statusClip(left, statusY, max.x - S(Margin), statusY + S(TextSize * 2));
			drawList->AddText(textFont, S(TextSize), ImVec2(left, statusY), Colors::Brand::ink, m_Status.c_str(), nullptr, 0.0f, &statusClip);

			const float barY = max.y - S(BarHeight);
			drawList->AddRectFilled(ImVec2(origin.x, barY), max, Colors::Brand::line);
			drawList->AddRectFilled(ImVec2(origin.x, barY), ImVec2(origin.x + size.x * m_Progress, max.y), Colors::Brand::lux);

			drawList->AddRect(origin, max, Colors::Brand::line);
		}
		ImGui::End();
	}

}

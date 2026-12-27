// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "Application.h"
#include "SimulationThread.h"
#include "Version.h"

#include "Lux/Debug/CrashWatchdog.h"

#include "Lux/Renderer/Renderer.h"
#include "Lux/Renderer/Framebuffer.h"
#include "Lux/Renderer/UI/Font.h"

#include <GLFW/glfw3.h>
#include <imgui/imgui.h>
#include "Lux/ImGui/Colors.h"

#include "Lux/Asset/AssetManager.h"
#include "Lux/Audio/AudioEngine.h"
//#include "Lux/Audio/AudioEvents/AudioCommandRegistry.h"

#include "Input.h"
#include "StartupSplash.h"
//#include "FatalSignal.h"

#include "Lux/Physics/PhysicsSystem.h"

#include "imgui/imgui_internal.h"

#include "Lux/Scripting/ScriptEngine.h"

#include "Lux/Utilities/StringUtils.h"
#include "Lux/Debug/Profiler.h"
#include "Lux/Core/JobSystem.h"
#include "Lux/Social/DiscordSocial.h"

//#include "Lux/Editor/EditorApplicationSettings.h"

#include <filesystem>
#include <nfd.hpp>

#include "Memory.h"

extern bool g_ApplicationRunning;
extern ImGuiContext* GImGui;
namespace Lux {

#define BIND_EVENT_FN(fn) std::bind(&Application::##fn, this, std::placeholders::_1)

	Application* Application::s_Instance = nullptr;

	static std::thread::id s_MainThreadID;

	Application::Application(const ApplicationSpecification& specification)
		: m_Specification(specification), m_RenderThread(specification.CoreThreadingPolicy), m_AppSettings(specification.SettingsPath)
	{
		//FatalSignal::Install();

		s_Instance = this;
		s_MainThreadID = std::this_thread::get_id();

		m_AppSettings.Deserialize();
#if LUX_ENABLE_PROFILING
		ProfilerCapture::DetailedFramesPerSecond = static_cast<uint32_t>(std::max(0,
			m_AppSettings.GetInt("Profiler.DetailedFramesPerSecond", ProfilerCapture::DefaultDetailedFramesPerSecond)));
		ProfilerCapture::CallstacksEnabled = m_AppSettings.Get("Profiler.CallStacks", "false") != "false";
#endif

		// Spin up the data-parallel job pool. It mirrors the render-thread policy: single-threaded
		// runs every job inline (zero workers), multi-threaded reserves cores for the main and render
		// threads (and leaves headroom for Jolt's own physics pool).
		{
			uint32_t jobWorkers = 0;
			if (specification.CoreThreadingPolicy == ThreadingPolicy::MultiThreaded)
				jobWorkers = std::max(1u, std::thread::hardware_concurrency() > 2 ? std::thread::hardware_concurrency() - 2 : 1u);
			JobSystem::Init(jobWorkers);
		}

		m_RenderThread.Run();

		if (!specification.WorkingDirectory.empty())
			std::filesystem::current_path(specification.WorkingDirectory);

		m_Profiler = lnew PerformanceProfiler();

		Renderer::SetConfig(specification.RenderConfig);

		WindowSpecification windowSpec;
		windowSpec.Title = specification.Name;
		windowSpec.Width = specification.WindowWidth;
		windowSpec.Height = specification.WindowHeight;
		windowSpec.Decorated = specification.WindowDecorated;
		windowSpec.Fullscreen = specification.Fullscreen;
		windowSpec.VSync = specification.VSync;
		windowSpec.IconPath = specification.IconPath;
		StartupSplash::Report(0.05f, "Starting the graphics card");
		m_Window = std::unique_ptr<Window>(Window::Create(windowSpec));
		m_Window->Init();
		m_Window->SetEventCallback([this](Event& e) { OnEvent(e); });

		// Optional newer SDL_GameControllerDB on top of GLFW's built-in one (projects can add their
		// own on activation, see Project::SetActive).
		if (std::filesystem::exists("Resources/gamecontrollerdb.txt"))
			Input::LoadGamepadMappings("Resources/gamecontrollerdb.txt");

		// Load editor settings (will generate default settings if the file doesn't exist yet)
		//EditorApplicationSettingsSerializer::Init();

		LUX_CORE_VERIFY(NFD::Init() == NFD_OKAY);

		// Init renderer and execute command queue to compile all shaders
		StartupSplash::Report(0.1f, "Loading shaders");
		Renderer::Init();
		PhysicsSystem::Init();
		// Render one frame (TODO: maybe make a func called Pump or something)
		m_RenderThread.Pump();

		m_Window->SetResizable(specification.Resizable);
		// A deferred window is placed by whoever shows it: on X11 a window maximized while hidden
		// cannot be restored before it is shown.
		if (!specification.DeferWindowShow)
		{
			PlaceWindow();
			m_Window->Show();
		}

		if (m_Specification.EnableImGui)
		{
			m_ImGuiLayer = ImGuiLayer::Create();
			PushOverlay(m_ImGuiLayer);
		}

		Font::Init();

		// Bring up the .NET host once; per-project assemblies are loaded in Project::SetActive.
		StartupSplash::Report(0.35f, "Starting C# scripting");
		ScriptEngine::GetMutable().InitializeHost();

		if (m_Specification.EnableDiscordRichPresence)
			DiscordSocial::Init();
	}

	Application::~Application()
	{
		ScriptEngine::GetMutable().Shutdown();
		ScriptEngine::GetMutable().ShutdownHost();

		NFD::Quit();

		//EditorApplicationSettingsSerializer::SaveSettings();

		m_Window->SetEventCallback([](Event& e) {});

		// Teardown pumps no messages, and RHIDevice::Shutdown waits out a pipeline compile the driver cannot
		// cancel (up to 40 s cold). Hidden, the window cannot show as "Not responding".
		m_Window->Hide();

		m_RenderThread.Terminate();

		for (Layer* layer : m_LayerStack)
		{
			layer->OnDetach();
			delete layer;
		}

		// Scene teardown detaches owned preparation jobs. Join the existing pool here,
		// while mesh refs and their deferred GPU frees still have a live renderer.
		JobSystem::Shutdown();

		// Rumble and adaptive-trigger effects persist on the controller; clear them before exiting.
		Input::ShutdownGamepadOutput();

		//ScriptEngine::Shutdown();
		//Project::SetActive(nullptr);
		PhysicsSystem::Shutdown();
		Font::Shutdown();
		AudioEngine::Shutdown();

		// Worker-side mesh destruction queues resource frees through the background
		// handoff. All producers have stopped; replay it before renderer queues retire.
		Renderer::ExecuteBackgroundThreadSubmits();
		Renderer::Shutdown();

		DiscordSocial::Shutdown();

		delete m_Profiler;
		m_Profiler = nullptr;
	}

	void Application::PushLayer(Layer* layer)
	{
		m_LayerStack.PushLayer(layer);
		m_AttachingLayer = true;
		layer->OnAttach();
		m_AttachingLayer = false;
	}

	void Application::PushOverlay(Layer* layer)
	{
		m_LayerStack.PushOverlay(layer);
		m_AttachingLayer = true;
		layer->OnAttach();
		m_AttachingLayer = false;
	}

	void Application::PopLayer(Layer* layer)
	{
		m_LayerStack.PopLayer(layer);
		layer->OnDetach();
		delete layer;
	}

	void Application::PopOverlay(Layer* layer)
	{
		m_LayerStack.PopOverlay(layer);
		layer->OnDetach();
		delete layer;
	}

	void Application::RenderImGui()
	{
		LUX_PROFILE_FUNCTION("Application::RenderImGui");
		LUX_SCOPE_PERF("Application::RenderImGui");

		m_ImGuiLayer->Begin();

		for (int i = 0; i < m_LayerStack.Size(); i++)
			m_LayerStack[i]->OnImGuiRender();
	}

	void Application::PlaceWindow()
	{
		if (m_Specification.StartMaximized)
			m_Window->Maximize();
		else
			m_Window->CenterWindow();
	}

	void Application::RenderStartupFrame(const std::function<void()>& drawImGui)
	{
		LUX_PROFILE_FUNCTION("Application::RenderStartupFrame");
		LUX_CORE_ASSERT(IsMainThread(), "Startup frames build ImGui, which is main-thread only");
		LUX_CORE_VERIFY(m_ImGuiLayer, "RenderStartupFrame needs the ImGui layer");

		// One iteration of Run()'s frame, minus everything that belongs to the layers: their
		// updates, their UI, the event queue, audio and Discord.
		m_RenderThread.BlockUntilRenderComplete();

		m_InStartupFrame = true;
		m_Window->ProcessEvents();
		m_InStartupFrame = false;

		m_ImGuiLayer->Begin();
		drawImGui();
		m_ImGuiLayer->End();

		m_RenderThread.NextFrame();
		m_RenderThread.Kick();

		Renderer::Submit([this]()
			{
				Renderer::RT_BeginFrame();
				m_Window->BeginFrame();
			});
		Renderer::BeginFrame();
		Renderer::ExecuteBackgroundThreadSubmits();
		m_ImGuiLayer->SubmitDrawData();
		Renderer::EndFrame();
		Renderer::Submit([this]()
			{
				m_Window->Present();
			});

		m_CurrentFrameIndex = (m_CurrentFrameIndex + 1) % Renderer::GetConfig().FramesInFlight;
	}

	void Application::SyncEvents()
	{
		std::scoped_lock<std::mutex> lock(m_EventQueueMutex);
		for (auto& [synced, _] : m_EventQueue)
		{
			synced = true;
		}
	}

	void Application::Run()
	{
		OnInit();
		CrashWatchdog::SetHangDetection(true);
		while (m_Running)
		{
			CrashWatchdog::Heartbeat();

			// Wait for render thread to finish frame
			{
				LUX_PROFILE_SCOPE("Wait");
				Timer timer;

				m_RenderThread.BlockUntilRenderComplete();

				m_PerformanceTimers.MainThreadWaitTime = timer.ElapsedMillis();
			}

			LUX_PROFILE_BEGIN_FRAME;

			static uint64_t frameCounter = 0;
			//LUX_CORE_INFO("-- BEGIN FRAME {0}", frameCounter);

			ProcessEvents(); // Poll events when both threads are idle

			m_ProfilerPreviousFrameData = m_Profiler->GetPerFrameData();
			m_Profiler->Clear();

			// Layer work that needs the render thread idle, in every build (not only those with ImGui).
			LUX_PROFILE_RENDER_BATCH("Replay::IdleAndUISetup");
			{
				LUX_PROFILE_SCOPE_NOSTACK("Application::RenderThreadIdleHooks");
				for (Layer* layer : m_LayerStack)
					layer->OnRenderThreadIdle();
			}

			// Dear ImGui's GLFW backend performs native window operations that must run on
			// the thread that owns the window. Build and snapshot the UI while the render
			// thread is idle; only immutable GPU draw work is submitted below.
			if (!m_Minimized && m_Specification.EnableImGui)
			{
				RenderImGui();
				m_ImGuiLayer->End();
			}

			m_RenderThread.NextFrame();

			// Start rendering previous frame
			m_RenderThread.Kick();

			Timer cpuTimer;
			if (!m_Minimized)
			{
				// On Render thread. Present() below skips itself when this acquire fails; the result is
				// not passed through a local here because these lambdas run during the NEXT loop
				// iteration, after any local captured by reference has gone out of scope.
				LUX_PROFILE_RENDER_BATCH("Replay::FrameAcquire");
				Renderer::Submit([&]()
					{
						Renderer::RT_BeginFrame();
						m_Window->BeginFrame();
					});

				Renderer::BeginFrame();

				// Replay GPU work that background threads (e.g. the asset worker loading streamed
				// textures/meshes) deferred, now that we're on the main thread building this frame's
				// queue. Done before layer updates so the resources exist before any draw that uses them.
				LUX_PROFILE_RENDER_BATCH("Replay::BackgroundUploads");
				Renderer::ExecuteBackgroundThreadSubmits();

				{
					LUX_PROFILE_RENDER_BATCH("Replay::Layers");
					LUX_PROFILE_SCOPE("Application::UpdateLayers");
					LUX_SCOPE_PERF("Application Layer::OnUpdate");
					for (Layer* layer : m_LayerStack)
						layer->OnUpdate(m_TimeStep);
				}

				{
					// Dispatches every Discord SDK callback on this thread, so presence state
					// mutates only here and needs no locking.
					LUX_SCOPE_PERF("Discord::Update");
					DiscordSocial::Update();
				}
				/*
				Ref<Scene> activeScene = ScriptEngine::GetInstance().GetCurrentScene();
				if (activeScene)
				{
					m_PerformanceTimers.ScriptUpdate = activeScene->GetPerformanceTimers().ScriptUpdate;
					m_PerformanceTimers.PhysicsStepTime = activeScene->GetPerformanceTimers().PhysicsStep;
				}*/

				LUX_PROFILE_RENDER_BATCH("Replay::ImGui");
				if (m_Specification.EnableImGui)
					m_ImGuiLayer->SubmitDrawData();
				Renderer::EndFrame();

				// On Render thread
				LUX_PROFILE_RENDER_BATCH("Replay::SwapChain");
				Renderer::Submit([&]()
					{
						m_Window->Present();
					});

				m_CurrentFrameIndex = (m_CurrentFrameIndex + 1) % Renderer::GetConfig().FramesInFlight;
			}

			// Pump audio even while minimized so streaming, callbacks and releases keep working.
			{
				LUX_SCOPE_PERF("AudioEngine::Update");
				AudioEngine::SetApplicationFocused(IsFocused());
				AudioEngine::Update();
			}
			m_PerformanceTimers.MainThreadWorkTime = cpuTimer.ElapsedMillis();

			//ScriptEngine::InitializeRuntimeDuplicatedEntities();
			Input::ClearReleasedKeys();

			// Release the events deferred during this frame (DispatchEvent without
			// DispatchImmediately) to the next ProcessEvents. Until they are sync'd they block the
			// whole queue, including every QueueEvent behind them.
			SyncEvents();

			float time = GetTime();
			m_Frametime = time - m_LastFrameTime;
			m_TimeStep = glm::min<float>(m_Frametime, 0.0333f);
			m_LastFrameTime = time;

			//LUX_CORE_INFO("-- END FRAME {0}", frameCounter);
			frameCounter++;
			m_FrameNumber++;

			LUX_PROFILE_MARK_FRAME;

			LimitFrameRate();
		}
		// Layers get to end their game while everything it uses is still up; the destructor tears the script host down first.
		m_RenderThread.BlockUntilRenderComplete();
		for (Layer* layer : m_LayerStack)
			layer->OnApplicationQuit();

		// Shutdown may take long (the GPU drains, assets release); a crash in it is still reported.
		CrashWatchdog::SetHangDetection(false);
		OnShutdown();
	}

	void Application::SetTargetFrameRate(uint32_t framesPerSecond)
	{
		if (m_TargetFrameRate == framesPerSecond)
			return;

		m_TargetFrameRate = framesPerSecond;
		// Drop the old deadline: it belongs to the previous rate, and carrying it over
		// would stall or race the first frame after a change.
		m_NextFrameDeadline = {};
	}

	void Application::LimitFrameRate()
	{
		LUX_PROFILE_FUNCTION("Application::LimitFrameRate");

		if (m_TargetFrameRate == 0)
		{
			m_NextFrameDeadline = {};
			return;
		}

		const auto frameDuration = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
			std::chrono::duration<double>(1.0 / double(m_TargetFrameRate)));

		const auto now = std::chrono::steady_clock::now();

		// No deadline yet, or we fell more than a whole frame behind (asset load, shader
		// recompile, a breakpoint). Resync instead of spinning to "catch up" on frames
		// that are already gone, which would otherwise run the loop flat out.
		if (m_NextFrameDeadline.time_since_epoch().count() == 0 || now > m_NextFrameDeadline + frameDuration)
		{
			m_NextFrameDeadline = now + frameDuration;
			return;
		}

		// Sleep the bulk, spin the remainder. sleep_for has millisecond-scale granularity
		// on Windows, which is coarser than a whole frame at the higher targets, so
		// sleeping the full remainder would undershoot the rate badly at 240+.
		//
		// The margin is capped against the frame itself: a flat 1.2 ms would be most of a
		// 1.39 ms frame at 720 fps (and longer than the whole frame at 1000), which would
		// peg a core in the yield loop and starve the render thread and job workers of the
		// very CPU the high targets need.
		const auto spinMargin = std::min(
			std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::microseconds(1200)),
			frameDuration / 4);
		const auto remaining = m_NextFrameDeadline - now;
		if (remaining > spinMargin)
			std::this_thread::sleep_for(remaining - spinMargin);

		while (std::chrono::steady_clock::now() < m_NextFrameDeadline)
			std::this_thread::yield();

		m_NextFrameDeadline += frameDuration;
	}

	void Application::Close()
	{
		m_Running = false;
	}

	void Application::OnShutdown()
	{
		m_EventCallbacks.clear();
		g_ApplicationRunning = false;
	}

	void Application::ProcessEvents()
	{
		LUX_PROFILE_SCOPE("Application::ProcessEvents");
		Input::TransitionPressedKeys();
		Input::TransitionPressedButtons();

		m_Window->ProcessEvents();

		// Take the synced prefix of the queue, up to the first event not yet sync'd, and run it
		// unlocked: a func() may be slow, and one that queues another event would deadlock on the
		// lock. Events queued while these run are processed on the next call.
		std::deque<std::pair<bool, std::function<void()>>> readyEvents;
		{
			LUX_PROFILE_SCOPE("Events::TakeReady");
			std::scoped_lock<std::mutex> lock(m_EventQueueMutex);
			while (!m_EventQueue.empty() && m_EventQueue.front().first)
			{
				readyEvents.push_back(std::move(m_EventQueue.front()));
				m_EventQueue.pop_front();
			}
		}

		{
			LUX_PROFILE_SCOPE_NOSTACK("Events::DispatchReady");
			for (auto& entry : readyEvents)
				entry.second();
		}
	}

	void Application::OnEvent(Event& event)
	{
		EventDispatcher dispatcher(event);
		dispatcher.Dispatch<WindowResizeEvent>([this](WindowResizeEvent& e) { return OnWindowResize(e); });
		dispatcher.Dispatch<WindowMinimizeEvent>([this](WindowMinimizeEvent& e) { return OnWindowMinimize(e); });
		dispatcher.Dispatch<WindowCloseEvent>([this](WindowCloseEvent& e) { return OnWindowClose(e); });

		// A layer is on the stack before its OnAttach builds its members, and OnAttach can pump the
		// window: startup frames poll events, and on Wayland glfwShowWindow's roundtrip delivers the
		// configure (a resize) synchronously. The layers are not ready for events until it returns.
		if (m_InStartupFrame || m_AttachingLayer)
			return;

		for (auto it = m_LayerStack.end(); it != m_LayerStack.begin(); )
		{
			(*--it)->OnEvent(event);
			if (event.Handled)
				break;
		}

		if (event.Handled)
			return;

		// TODO(Peter): Should these callbacks be called BEFORE the layers recieve events?
		//				We may actually want that since most of these callbacks will be functions REQUIRED in order for the game
		//				to work, and if a layer has already handled the event we may end up with problems
		for (auto& eventCallback : m_EventCallbacks)
		{
			eventCallback(event);

			if (event.Handled)
				break;
		}

	}

	bool Application::OnWindowResize(WindowResizeEvent& e)
	{
		const uint32_t width = e.GetWidth(), height = e.GetHeight();
		if (width == 0 || height == 0)
		{
			//m_Minimized = true;
			return false;
		}
		//m_Minimized = false;

		auto& window = m_Window;
		Renderer::Submit([&window, width, height]() mutable
			{
				//m_Window->GetDeviceManager()->ResizeSwapChain();
				//window->GetSwapChain().OnResize(width, height);
			});

		return false;
	}

	bool Application::OnWindowMinimize(WindowMinimizeEvent& e)
	{
		m_Minimized = e.IsMinimized();
		return false;
	}

	bool Application::IsFocused() const
	{
		bool focused = glfwGetWindowAttrib(m_Window->GetNativeWindow(), GLFW_FOCUSED) != 0;
		if (m_Specification.EnableImGui && ImGui::GetCurrentContext())
		{
			for (auto* viewport : ImGui::GetPlatformIO().Viewports)
				if (auto* window = static_cast<GLFWwindow*>(viewport->PlatformHandle))
					focused = focused || glfwGetWindowAttrib(window, GLFW_FOCUSED) != 0;
		}
		return focused && !m_Minimized;
	}

	bool Application::OnWindowClose(WindowCloseEvent& e)
	{
		Close();
		return false; // give other things a chance to react to window close
	}

	float Application::GetTime() const
	{
		return (float)glfwGetTime();
	}

	const char* Application::GetConfigurationName()
	{
		return LUX_BUILD_CONFIG_NAME;
	}

	const char* Application::GetPlatformName()
	{
		return LUX_BUILD_PLATFORM_NAME;
	}

	std::thread::id Application::GetMainThreadID() { return s_MainThreadID; }

	bool Application::IsGameThread() { return IsMainThread() || SimulationThread::IsCurrent(); }

	bool Application::IsMainThread()
	{
		return std::this_thread::get_id() == s_MainThreadID;
	}


}

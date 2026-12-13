// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Core/Base.h"
#include "Lux/Core/Timestep.h"
#include "Lux/Core/Timer.h"
#include "Lux/Core/Window.h"
#include "Lux/Core/LayerStack.h"
#include "Lux/Renderer/RendererConfig.h"

#include "Lux/Core/ApplicationSettings.h"
#include "Lux/Core/Events/ApplicationEvent.h"
#include "Lux/Core/RenderThread.h"

#include "Lux/ImGui/ImGuiLayer.h"

#include <chrono>
#include <deque>


namespace Lux {

	struct ApplicationSpecification
	{
		std::string Name = "Lux";
		uint32_t WindowWidth = 1600, WindowHeight = 900;
		bool WindowDecorated = false;
		bool Fullscreen = false;
		bool VSync = true;
		std::string WorkingDirectory;
		bool StartMaximized = true;
		bool Resizable = true;
		// Leave the window hidden and unplaced after construction; the client places it
		// (Application::PlaceWindow) and shows it (GetWindow().Show()). The editor's StartupSplash does
		// both: it may first show the window at the splash's own size.
		bool DeferWindowShow = false;
		bool EnableImGui = true;
		//ScriptEngineConfig ScriptConfig;
		RendererConfig RenderConfig;
		ThreadingPolicy CoreThreadingPolicy = ThreadingPolicy::MultiThreaded;
		// Opt-in: run game simulation on a dedicated thread (a frame ahead of render submission).
		// Only honored when CoreThreadingPolicy == MultiThreaded. Default off - it is experimental and
		// requires the layer to feed render state through a FrameRenderPacket (see RuntimeLayer).
		bool EnableSimulationThread = false;
		// Allows the app to refuse the Discord integration outright. Even when true it stays gated
		// on the "Discord.RichPresenceEnabled" setting, which defaults to off.
		bool EnableDiscordRichPresence = true;
		std::filesystem::path IconPath;
		// Where the ApplicationSettings (GetSettings()) are read from and saved to.
		std::filesystem::path SettingsPath = "App.lsettings";
	};

	class Application
	{
		using EventCallbackFn = std::function<void(Event&)>;
	public:
		struct PerformanceTimers
		{
			float MainThreadWorkTime = 0.0f;
			float MainThreadWaitTime = 0.0f;
			float RenderThreadWorkTime = 0.0f;
			float RenderThreadWaitTime = 0.0f;
			float RenderThreadGPUWaitTime = 0.0f;

			float ScriptUpdate = 0.0f;
			float PhysicsStepTime = 0.0f;
		};
	public:
		Application(const ApplicationSpecification& specification);
		virtual ~Application();

		void Run();
		void Close();
		// True once Close() ran, until the loop ends and the layers detach.
		bool IsClosing() const { return !m_Running; }
		// Whether the window, or any ImGui platform window of the editor, has the focus and the application is not minimized.
		bool IsFocused() const;

		virtual void OnInit() {}
		virtual void OnShutdown();
		virtual void OnUpdate(Timestep ts) {}

		virtual void OnEvent(Event& event);

		void PushLayer(Layer* layer);
		void PushOverlay(Layer* layer);
		void PopLayer(Layer* layer);
		void PopOverlay(Layer* layer);
		void RenderImGui();

		// Renders one frame outside Run() whose only UI is `drawImGui`, for a splash shown while a
		// layer's OnAttach is still loading. Main thread, before Run(). OS events are polled so the
		// windows stay responsive, but none reach the layers (they may be half attached) and the
		// event queue is left for Run().
		void RenderStartupFrame(const std::function<void()>& drawImGui);

		// Puts the main window where the specification asks: maximized (StartMaximized) or centred.
		// The constructor does it unless DeferWindowShow is set. Maximizing is up to the window
		// manager, which may apply it a few events later.
		void PlaceWindow();

		void AddEventCallback(const EventCallbackFn& eventCallback) { m_EventCallbacks.push_back(eventCallback); }

		void SetShowStats(bool show) { m_ShowStats = show; }

		template<typename Func>
		void QueueEvent(Func&& func)
		{
			std::scoped_lock<std::mutex> lock(m_EventQueueMutex);
			m_EventQueue.emplace_back(true, func);
		}

		// Creates & Dispatches an event either immediately, or adds it to an event queue which will be processed after the next call
		// to SyncEvents().
		// Waiting until after next sync gives the application some control over _when_ the events will be processed.
		// An example of where this is useful:
		// Suppose an asset thread is loading assets and dispatching "AssetReloaded" events.
		// We do not want those events to be processed until the asset thread has synced its assets back to the main thread.
		template<typename TEvent, bool DispatchImmediately = false, typename... TEventArgs>
		void DispatchEvent(TEventArgs&&... args)
		{
#ifndef LUX_COMPILER_GCC
			// TODO(Emily): GCC causes this to fail for AnimationGraphCompiledEvent for some reason. Investigate.
			static_assert(std::is_assignable_v<Event, TEvent>);
#endif

			std::shared_ptr<TEvent> event = std::make_shared<TEvent>(std::forward<TEventArgs>(args)...);
			if constexpr (DispatchImmediately)
			{
				OnEvent(*event);
			}
			else
			{
				std::scoped_lock<std::mutex> lock(m_EventQueueMutex);
				m_EventQueue.emplace_back(false, [event]() { Application::Get().OnEvent(*event); });
			}
		}

		// Mark all waiting events as sync'd.
		// Thus allowing them to be processed on next call to ProcessEvents()
		void SyncEvents();

		inline Window& GetWindow() { return *m_Window; }

		static inline Application& Get() { return *s_Instance; }

		Timestep GetTimestep() const { return m_TimeStep; }
		Timestep GetFrametime() const { return m_Frametime; }
		float GetTime() const; // TODO: This should be in "Platform"

		static std::thread::id GetMainThreadID();
		static bool IsMainThread();

		static const char* GetConfigurationName();
		static const char* GetPlatformName();

		const ApplicationSpecification& GetSpecification() const { return m_Specification; }

		PerformanceProfiler* GetPerformanceProfiler() { return m_Profiler; }

		ImGuiLayer* GetImGuiLayer() { return m_ImGuiLayer; }

		RenderThread& GetRenderThread() { return m_RenderThread; }
		uint32_t GetCurrentFrameIndex() const { return m_CurrentFrameIndex; }
		// Frames the main loop has finished: unlike the frame index it never wraps.
		uint64_t GetFrameNumber() const { return m_FrameNumber; }
		const PerformanceTimers& GetPerformanceTimers() const { return m_PerformanceTimers; }
		PerformanceTimers& GetPerformanceTimers() { return m_PerformanceTimers; }
		const std::unordered_map<const char*, PerformanceProfiler::PerFrameData>& GetProfilerPreviousFrameData() const { return m_ProfilerPreviousFrameData; }

		ApplicationSettings& GetSettings() { return m_AppSettings; }
		const ApplicationSettings& GetSettings() const { return m_AppSettings; }

		// Frames per second the main loop paces itself to. 0 means unpaced - the loop runs
		// as fast as presentation allows, which under VSync is the display refresh.
		//
		// This only ever slows the loop down. Reaching a target above the display refresh
		// also requires a present mode that does not block on vblank; see Window::SetVSync.
		void SetTargetFrameRate(uint32_t framesPerSecond);
		uint32_t GetTargetFrameRate() const { return m_TargetFrameRate; }

		static bool IsRuntime() { return s_IsRuntime; }

		// The Vulkan device bring-up and the swapchain settings; the GPU API itself is RHIDevice.
		static VulkanDevice* GetGraphicsDeviceManager() { return Application::Get().GetWindow().GetDeviceManager(); }
	private:
		void ProcessEvents();
		// Blocks until this frame's deadline, when a target frame rate is set.
		void LimitFrameRate();

		bool OnWindowResize(WindowResizeEvent& e);
		bool OnWindowMinimize(WindowMinimizeEvent& e);
		bool OnWindowClose(WindowCloseEvent& e);
	private:
		std::unique_ptr<Window> m_Window;
		ApplicationSpecification m_Specification;
		bool m_Running = true, m_Minimized = false;
		bool m_InStartupFrame = false;   // inside RenderStartupFrame: OnEvent stops before the layers
		bool m_AttachingLayer = false;   // inside a layer's OnAttach: OnEvent stops before the layers
		LayerStack m_LayerStack;
		ImGuiLayer* m_ImGuiLayer = nullptr; // Stays null when EnableImGui is off (Dist runtime).
		Timestep m_Frametime;
		Timestep m_TimeStep;
		PerformanceProfiler* m_Profiler = nullptr; // TODO: Should be null in Dist
		std::unordered_map<const char*, PerformanceProfiler::PerFrameData> m_ProfilerPreviousFrameData;
		bool m_ShowStats = true;

		RenderThread m_RenderThread;

		std::mutex m_EventQueueMutex;
		std::deque<std::pair<bool, std::function<void()>>> m_EventQueue;
		std::vector<EventCallbackFn> m_EventCallbacks;

		float m_LastFrameTime = 0.0f;
		uint32_t m_CurrentFrameIndex = 0;
		uint64_t m_FrameNumber = 0;

		// 0 == unpaced. Deadline is carried between frames rather than recomputed from
		// "now" each time, so per-frame oversleep cannot accumulate into rate drift.
		uint32_t m_TargetFrameRate = 0;
		std::chrono::steady_clock::time_point m_NextFrameDeadline{};

		PerformanceTimers m_PerformanceTimers; // TODO(Yan): remove for Dist

		ApplicationSettings m_AppSettings;

		static Application* s_Instance;

		friend class Renderer;
	protected:
		inline static bool s_IsRuntime = false;
	};

	// Implemented by CLIENT
	Application* CreateApplication(int argc, char** argv);
}

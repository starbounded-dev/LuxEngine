// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Core/Base.h"
#include "Lux/Core/Ref.h"
#include "Lux/Core/Timestep.h"
#include "Lux/Core/UUID.h"
#include "Lux/Renderer/SceneRenderer.h"

#include <glm/glm.hpp>

#include <atomic>
#include <chrono>
#include <array>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace Lux {

	class EditorCamera;
	class Scene;
	class Viewport;

	// Deterministic frame capture for renderer regression tests ("golden images"). It is inert unless
	// LUX_GOLDEN_DIR is set, in which case the editor opens one scene, renders it with a fixed camera,
	// resolution and option set, waits for asset streaming to go idle, writes the final image and
	// averaged timings to LUX_GOLDEN_DIR, and closes.
	//
	// Environment (see .claude/docs/Rendering.md Â§ Golden image capture):
	//   LUX_GOLDEN_DIR          output directory; unset = the tool does nothing
	//   LUX_GOLDEN_SCENE        scene path relative to the project's asset directory (required)
	//   LUX_GOLDEN_PROJECT      .luxproj to open first (optional; default: whatever the editor opens)
	//   LUX_GOLDEN_NAME         output file stem (default: the scene file stem)
	//   LUX_GOLDEN_SIZE         render size, "WIDTHxHEIGHT" (default 1280x720)
	//   LUX_GOLDEN_FRAME        minimum frames after the scene opens before capturing (default 300)
	//   LUX_GOLDEN_IDLE_FRAMES  consecutive frames with no pending asset loads required (default 60)
	//   LUX_GOLDEN_TIMEOUT      frames after which a capture still waiting on loads fails (default 6000)
	//   LUX_GOLDEN_PERF_FRAMES  frames averaged into <name>.perf.json after the capture (default 300)
	//   LUX_GOLDEN_OPTIONS      comma-separated Name=Value renderer overrides, e.g. "SSR=0,GTAO=1".
	//                           MoveEntities=N moves the first N static-mesh entities (by UUID) along a
	//                           loop every frame and captures on a frame where the loop is back at
	//                           its start, so the image must match the unmoved capture.
	//                           CameraWalk=M walks the camera M metres a frame, 40 frames along +x and
	//                           40 back, also while timing.
	//                           MoveStop=K (with MoveEntities) stops them at the loop's start once
	//                           the capture could happen and captures K frames later, while the
	//                           renderer still treats them as settling: their shadows must be there.
	//   LUX_GOLDEN_PLAY         "1" enters normal Play and verifies Soundwave LF values
	//   LUX_GOLDEN_EXPORT_DIR   optional empty parent folder for normal runtime export after capture
	//   LUX_GOLDEN_SELFTEST     "1" also runs RenderGraph::RunValidationSelfTests
	//   LUX_GOLDEN_EXIT         "0" keeps the editor open afterwards (default: close)
	//
	// Threading: every member runs on the main thread from EditorLayer::OnUpdate, except the image
	// readback and file write, which run inside a Renderer::Submit lambda on the render thread and
	// report back through CaptureResult's atomics.
	class GoldenCapture
	{
	public:
		struct Hooks
		{
			std::function<bool()> StartPlay;
			std::function<Entity(glm::vec2)> CpuPick;
			std::function<void()> StopPlay;
			// BakeProbes=1: bakes every reflection probe in the scene; =save also saves the scene afterwards.
			std::function<void()> BakeProbes;
			std::function<bool()> IsBakingProbes;
			std::function<void()> SaveScene;
			// GenerateWorld=<seed>: the terrain inspector's button, then the camera moved onto a road.
			std::function<bool(uint32_t)> GenerateWorld;
			std::function<void(const std::filesystem::path&)> OpenProject;
			std::function<bool(const std::filesystem::path&)> OpenScene;   // absolute scene file path
			std::function<bool(const std::filesystem::path&, std::string&)> StartRuntimeExport;
			// False while work is pending; true with package paths or an error at completion.
			std::function<bool(std::filesystem::path&, std::filesystem::path&, std::string&)> PollRuntimeExport;
		};

		// Null unless LUX_GOLDEN_DIR is set.
		static Scope<GoldenCapture> CreateFromEnvironment(Hooks hooks);

		explicit GoldenCapture(Hooks hooks);

		// Call at the top of EditorLayer::OnUpdate, before anything that needs a project.
		void BeginFrame();
		// Runs every application iteration, also while the window is minimized and no layer updates (WindowCycle restores from here).
		void OnIdleTick();
		// Call before Viewport::SyncSceneViewport: pins the render resolution.
		void ConfigureViewport(Viewport& viewport);
		void PrepareScenePanel() const;
		// Call after the editor applied its per-frame renderer options, before rendering.
		void ConfigureFrame(Scene& scene, EditorCamera& camera, SceneRenderer& renderer);
		// Call after the frame's render work has been submitted.
		void EndFrame(const Ref<SceneRenderer>& renderer, Ref<Scene> scene);
		// FreezeAfter=N: particles advance 1/60 s a frame for the first N scene frames, then hold, so two captures show the same ones.
		Timestep ParticleTimestep(Timestep ts) const
		{
			return !m_FreezeAfter ? ts : Timestep(m_SceneFrames < m_FreezeAfter ? 1.0f / 60.0f : 0.0f);
		}
		bool UsesPrimaryCamera() const
		{
			const auto option = m_Options.find("PrimaryCamera");
			return option != m_Options.end() && option->second == "1";
		}

		// Editor overlays (icons, gizmos, audio visualisation) depend on user preferences and
		// animate, so a capture leaves them out.
		bool SuppressOverlays() const { return true; }

	private:
		enum class Stage
		{
			OpenProject,
			OpenScene,
			WarmUp,
			WaitForReadback,
			Perf,
			ExportRuntime,
			Done
		};

		struct CaptureResult : public RefCounted
		{
			std::atomic<bool> Finished{ false };
			std::atomic<bool> Succeeded{ false };
		};

		struct PassTiming
		{
			double CPUTime = 0.0;
			double GPUTime = 0.0;
			uint32_t Samples = 0;   // frames the pass ran in (some passes run only some frames)
		};

		void ParseOptions(const std::string& options);
		void ApplyOptions(SceneRenderer& renderer) const;
		void ComputeCameraPose(Scene& scene);
		void MoveEntities(Scene& scene);
		void RestoreMovedEntities();
		void RequestReadback(Ref<SceneRenderer> renderer);
		void AccumulatePerf(const SceneRenderer& renderer);
		void WritePerf() const;
		void RunSelfTest() const;
		// Pick=u/v:u/v...: each point picked through the ID buffer and by the CPU ray, into <name>.pick.txt. False while it waits.
		bool RunPicks(const SceneRenderer& renderer, Scene& scene);
		void VerifyAudio(Scene& scene);
		void Finish(bool success, const std::string& reason);

	private:
		Hooks m_Hooks;
		bool m_SaveAfterProbeBake = false;

		std::filesystem::path m_OutputDirectory;
		std::filesystem::path m_ProjectPath;
		std::filesystem::path m_ExportDirectory;
		std::filesystem::path m_ScenePath;
		std::string m_Name;
		glm::uvec2 m_Size = { 1280, 720 };
		uint32_t m_PanelCycles = 0;
		bool m_VaryPanelSizes = false;
		uint32_t m_PanelFrame = 0;
		glm::uvec2 m_PreviousOutput = {};
		uint32_t m_MinFrames = 300;
		uint32_t m_IdleFramesRequired = 60;
		uint32_t m_TimeoutFrames = 6000;
		uint32_t m_PerfFrames = 300;
		// Frames rendered after the readback (which blocks the queue) before timing starts.
		uint32_t m_PerfWarmupFrames = 30;
		bool m_RunSelfTest = false;
		uint32_t m_FreezeAfter = 0;
		std::shared_ptr<SceneRenderer::PickRequest> m_Pick;
		size_t m_PickOffset = 0;
		std::string m_PickReport;
		bool m_Play = false, m_PlayStarted = false, m_AudioVerified = false, m_PlainPlay = false;
		bool m_ExitWhenDone = true;
		uint32_t m_LightmapBakeSamples = 0;
		bool m_LightmapBakeStarted = false;
		bool m_LightmapBakeCompleted = false;
		struct TextureFixture : RefCounted
		{
			std::array<std::string, 2> IDs;
			std::string Error;
			std::atomic<bool> Done{ false };
		};
		Ref<TextureFixture> m_TextureFixture;
		bool m_TextureFixtureApplied = false;
		std::map<std::string, std::string> m_Options;

		Stage m_Stage = Stage::OpenProject;
		uint32_t m_SceneFrames = 0;
		uint32_t m_CompilingFrames = 0; // frames spent waiting for background compiles; they do not count toward the timeout
		std::chrono::steady_clock::time_point m_WindowRestoreAt{};
		uint32_t m_IdleFrames = 0;
		uint32_t m_PerfSamples = 0;
		uint32_t m_PathTraceSamples = 0;
		uint32_t m_ReadyAfterFrames = 0;       // scene frames until the capture condition held
		uint32_t m_PerfWarmupDone = 0;
		uint32_t m_PerfFramesSeen = 0;         // timed frames, kept or not
		uint32_t m_LostReadinessFrames = 0;    // timed frames dropped because asset streaming restarted
		std::vector<double> m_FrameSamples, m_GPUSamples;
		uint32_t m_ClusterEntries = 0, m_ClusterLightsDropped = 0; // last entries, most dropped in any frame
		uint32_t m_StreamedTextures = 0, m_StreamingPromotions = 0, m_StreamingEvictions = 0;
		uint64_t m_PeakFineTextureBytes = 0;
		uint32_t m_VirtualPages = 0, m_VirtualPageUploads = 0, m_VirtualPageEvictions = 0;

		struct CameraPose
		{
			glm::vec3 FocalPoint = { 0.0f, 2.0f, 0.0f };
			float Distance = 20.0f;
			float Pitch = 0.35f;
			float Yaw = -0.6f;
		} m_CameraPose;

		Ref<CaptureResult> m_Result;

		// MoveEntities: the moved entities' original translations, and the loop phase applied this frame.
		uint32_t m_SculptRadius = 0, m_SculptFrame = 0;
		uint32_t m_MoveEntityCount = 0;
		uint32_t m_MoveFrame = 0;
		uint32_t m_MovePhase = 0;
		uint32_t m_WalkFrames = 0; // CameraWalk
		// MoveStop: frames to wait after the entities stop (0 = never stop), and frames waited so far.
		uint32_t m_MoveStopFrames = 0;
		bool m_MoveStopped = false;
		Scene* m_AttachedScene = nullptr;
		bool m_Selected = false; // Select=<entity name> done
		uint32_t m_FramesSinceMoveStop = 0;
		Scene* m_MovedScene = nullptr;
		std::vector<std::pair<UUID, glm::vec3>> m_MovedEntities;

		double m_GPUTime = 0.0;
#ifndef LUX_DIST
		uint64_t m_MeshDraws = 0;
		uint64_t m_IndirectMeshDraws = 0;
		uint64_t m_MeshInstances = 0;
#endif
		double m_CPUTime = 0.0;
		double m_MainThreadWorkTime = 0.0;
		double m_RenderThreadWorkTime = 0.0;
		// Whole main-loop iterations, so captures under the two threading policies compare.
		double m_FrameTime = 0.0;
		std::map<std::string, PassTiming> m_PassTimings;
	};

}

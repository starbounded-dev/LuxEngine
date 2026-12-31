// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include <future>

#include "Lux/Core/SimulationThread.h"
#include "Lux/Terrain/Terrain.h"
#include "Tools/ReflectionProbeBaker.h"
#include "Lux.h"

#include "Lux/Project/Project.h"
#include "Lux/Project/ProjectUpgrade.h"

#include <functional>
#include <map>
#include <optional>

#include "Panels/LightSettingsPanel.h"
#include "CommandPalette.h"
#include "EditorShortcuts.h"
#include "RuntimeExportUtils.h"
#include "SplashScreen.h"
#include "Lux/Core/StartupSplash.h"
#include "Lux/Editor/EditorConsolePanel.h"

#include "Lux/Asset/Asset.h"
#include "Lux/Scene/Entity.h"
#include "Lux/Scene/Scene.h"
#include "Lux/Editor/EditorCamera.h"
#include "Lux/ImGui/ImGuiEx.h"
#include "Lux/Project/UserPreferences.h"
#include "Lux/Renderer/Renderer2D.h"
#include "Lux/Renderer/Framebuffer.h"
#include "Lux/Renderer/Shader.h"
#include "Lux/Renderer/VertexBuffer.h"

#include "entt/entt.hpp"
#include "Lux/Editor/EditorToolHost.h"
#include "Lux/Editor/PanelManager.h"
#include "Lux/Renderer/SceneRenderer.h"
#include "Tools/Collider2DTool.h"
#include "Tools/GoldenCapture.h"
#include "Viewport/Viewport.h"
#include "Workspace/EditorWorkspaceManager.h"

namespace Lux
{
	class SceneHierarchyPanel;
	class SceneRendererPanel;
	class RendererDebuggerPanel;
	class ProfilerPanel;
	class CloudDebugPanel;
	class EnvironmentPanel;
	class HelpPanel;
	class AudioDebugPanel;
	class ParticleEditorPanel;
	class TilePalettePanel;
	class GameViewPanel;
	struct AudioVisualisationSettings;

	class EditorLayer : public Layer
	{
	public:
		explicit EditorLayer(std::filesystem::path requestedProject = {});
		virtual ~EditorLayer() = default;

		virtual void OnAttach() override;
		virtual void OnDetach() override;

		virtual void OnUpdate(Timestep ts) override;
		virtual void OnRenderThreadIdle() override { if (m_GoldenCapture) m_GoldenCapture->OnIdleTick(); }
		virtual void OnImGuiRender() override;
		virtual void OnEvent(Event& e) override;
	private:
#ifndef LUX_DIST
		bool RunViewportOverlaySelfTests(std::vector<std::string>& failures);
		bool RunTitlebarSelfTests(std::vector<std::string>& failures);
#endif
		bool OnKeyPressed(KeyPressedEvent& e);
		bool OnMouseButtonPressed(MouseButtonPressedEvent& e);
		bool OnTitleBarHitTest(WindowTitleBarHitTestEvent& e);
		//bool OnWindowDrop(WindowDropEvent& e);

		void OnOverlayRender();
		void DrawCameraAndLightVolumes();
		void DrawAudioVisualisation(const glm::mat4& view);
		void UI_AcousticMaterialLegend();
		void DrawAudioOcclusion(const glm::mat4& view, const AudioVisualisationSettings& settings);
		void DrawAudioZoneWeights(const glm::mat4& view);
		void DrawOverlayLabel(const std::string& text, const glm::vec3& position, const glm::vec4& color, const glm::mat4& view);
		void UI_RoomAcousticsReadout();


		void UI_DrawTitlebar();
		void UI_DrawSceneView(bool& open);
		void UI_DrawMenubar();
		void UI_AboutPopup();
		// The dialogs of opening a project made by another Lux: the upgrade offer, and a project that cannot be opened.
		void UI_ProjectDialogs();
		void UI_StartupSplashHandOff();
		void RegisterCommands();
		void SetCameraBookmark(int slot);       // 1..9, captures the current editor camera
		void JumpToCameraBookmark(int slot);
		void ToggleEntityBookmark();            // pins/unpins the current selection
		void JumpToEntityBookmark(UUID entityID); // select + frame the camera on it
		void CreatePrefabFromSelection();       // saves the first selected entity as a .lprefab asset
		void SetEditorLayoutMode(bool simple);
		void UI_TitlebarTransport(float minimumX, float maximumX);
		void UI_TransportButtons(float size, float transportSpacing);
		void UI_PanelRail(ImVec2 position, ImVec2 size);
		void UI_SceneToolbar();
		void UI_GameToolbar();
		enum class EditorTool { Select, Move, Rotate, Scale, Sculpt, PaintTerrain, Grass, River, Mist, Tiles, Collider2D };
		void SetTool(EditorTool tool);
		void UI_ToolShelf();
		void DrawToolOptions();
		void ScaleBrush(float factor);
		void UI_ViewportSettings();
		void UI_ViewportOrientationGizmo();
		void UI_StatusBar(float height);
		float GetGPUFrameTime() const; // ms, scene and interface
		std::string GetPerformanceReadout() const;
		void UI_ViewportPerformanceHUD();
		Entity CastMousePick();
		Entity CastPick(glm::vec2 uv); // uv: 0..1 across the rendered image, from its top left
		// GPU picking: a click asks the renderer and applies the answer when it arrives.
		bool RequestGPUPick();
		void ApplyGPUPick();
		bool IsInObjectIDBuffer(Entity entity) const;
		bool GetPickRay(glm::vec2 uv, glm::vec3& outOrigin, glm::vec3& outDirection);
		std::shared_ptr<SceneRenderer::PickRequest> m_PendingPick;
		Entity m_PickFallback;
		glm::vec3 m_PickRayOrigin{ 0.0f }, m_PickRayDirection{ 0.0f };
		void AcceptTextureLibraryMaterial(Entity entity, std::optional<uint32_t> slot);
		bool UpdateTilePainting();
		void CreateDroppedSprite(AssetHandle handle, AssetType type);
		bool UpdateTerrainSculpting(float deltaTime);
		void EndTerrainStroke();
		void DrawTerrainBrush();
		bool UpdateEnvironmentPainting();
		void DrawEnvironmentBrush();
		struct TerrainStroke
		{
			AssetHandle Terrain = 0;
			TerrainPatch Before; // the whole terrain; cropped to Rect when the stroke ends
			TerrainRect Rect;
			float FlattenHeight = 0.0f;
		};
		std::optional<TerrainStroke> m_TerrainStroke;
		EditorTool m_ActiveTool = EditorTool::Select; // the one tool the Scene View's mouse belongs to
		TerrainBrush m_TerrainBrush;
		float m_ToolShelfWidth = 0.0f; // screen pixels the shelf covers, so other overlays make room
		bool m_TerrainMouseWasDown = false;
		bool m_TerrainBrushVisible = false;
		glm::vec3 m_TerrainBrushCenter{ 0.0f };
		float m_TerrainBrushRadius = 0.0f;
		glm::mat4 m_TerrainBrushWorld{ 1.0f };
		AssetHandle m_TerrainBrushTerrain = 0;
		Ref<EnvironmentPanel> m_EnvironmentPanel;
		bool m_PaintMouseWasDown = false, m_PaintStroking = false;
		std::optional<glm::vec3> m_PaintPoint; // under the mouse while the environment brush is on
		// View and (unreversed) projection of the camera the viewport is rendering through.
		void GetViewportCameraMatrices(glm::mat4& outView, glm::mat4& outProjection);
		bool RayIntersectsEntity(Entity entity, const glm::vec3& rayOrigin, const glm::vec3& rayDirection, float& outDistance) const;

		void NewProject();
		bool OpenProject();
		void OpenProject(const std::filesystem::path& path);
		// Writes the project, default geometry and a named C# starter, then opens it.
		bool CreateProject(const std::string& name, const std::filesystem::path& location, const std::string& scriptClass, bool twoD = false);
		// The 2D template's Main scene: a 2D camera, a ground and a falling box. Saved and made the start scene.
		bool CreateStarterScene2D();
		void CloseProject();   // back to the splash screen
		void SaveProject();
		void ExportRuntime();
		// Export... in the export window. It starts m_PendingRuntimeExport: a Lux-Runtime or script
		// build on m_RuntimeBuildJob when one is stale, then the writing steps, one per frame from
		// UpdateRuntimeBuild, while UI_RuntimeExportProgress locks the editor.
		void ExportRuntimeNow(const std::filesystem::path& targetFolder = {}, bool runWhenDone = false);
		bool ValidateRuntimeExportAudio(const Ref<Project>& project);
		enum class RuntimeExportStep : uint8_t
		{
			Prepare, AssetPack, RuntimeProject, Executable, Resources, ShaderPack, Scripts, Finish, Count
		};
		struct PendingRuntimeExport;
		bool RunRuntimeExportStep(PendingRuntimeExport& pending, RuntimeExportStep step);
		void CancelPendingRuntimeExport();
		void UpdateRuntimeBuild();
		void UI_RuntimeExportProgress();
		void RenderRuntimeExportWindow();
		void SyncRuntimeExportWindowFromProject();

		void NewScene();
		void OpenScene();
		void OpenScene(AssetHandle handle);
		void SaveScene();
		void SaveSceneAs();

		bool SerializeScene(Ref<Scene> scene, const std::filesystem::path& filepath);

		// Autosave (SceneRecovery): a copy of the edited scene under Cache, offered back after a crash.
		std::filesystem::path RecoveryPath(const std::filesystem::path& scenePath) const;
		void MarkSceneChanged();
		void UpdateAutosave();
		void UpdateCloudPanel(); // F6, and the Game View takes the panel's cloud settings
		void KeepPlayClouds();   // the panel's Save: takes the Play scene's clouds
		void ApplyKeptClouds();  // puts the clouds saved during Play into the edited scene
		CursorMode m_CursorBeforeCloudPanel = CursorMode::Normal;
		void OfferRecovery(const std::filesystem::path& scenePath);
		void ApplyRecovery();                                    // outside ImGui: swaps the scene
		void UI_RecoveryDialog();
#ifndef LUX_DIST
		// Shortcuts, autosave and recovery checks, plus undo timings on 10,000 entities (run_autosave.py).
		void RunAutosaveSelfTests(const std::filesystem::path& directory, std::vector<std::string>& failures, std::string& timings);
#endif
		void SceneSaved(const std::filesystem::path& previousPath, const std::filesystem::path& path);

		// Prefab focus/edit mode: edit a prefab's own scene in isolation, then save back to the asset
		// (and propagate to instances). ApplyEditorScene is the shared context-swap used by both
		// OpenScene and the enter/exit here.
		void ApplyEditorScene(Ref<Scene> scene, const std::filesystem::path& path);
		void EnterPrefabEditMode(AssetHandle prefabHandle);
		void SavePrefabEdits();
		void ExitPrefabEditMode(bool save);
		void UI_PrefabEditBanner();
		// Base→variant inheritance: after a base prefab is saved, refresh variant assets derived from it.
		void PropagateToVariants(AssetHandle baseHandle, Ref<Scene> oldBase, Ref<Scene> newBase);

		// One undo step. A scene edit carries a per-entity diff; a non-scene edit (renderer settings,
		// …) carries closures instead — when CustomUndo is set, the diff fields are ignored.
		struct EntityDelta
		{
			UUID Handle = 0;
			std::string Before;   // empty => entity did not exist before the edit
			std::string After;    // empty => entity does not exist after the edit
		};
		struct UndoCommand
		{
			std::string Label;
			bool MetaChanged = false;
			std::string MetaBefore;
			std::string MetaAfter;
			std::vector<EntityDelta> Entities;
			std::function<void()> CustomUndo;
			std::function<void()> CustomRedo;
			size_t ApproxBytes = 0;   // heap payload, for the memory budget (see TrimUndoStack)
		};

		// Undo/redo (snapshot-based, granular per-entity storage). See docs/Editor/Undo-Redo.md.
		// The edit-mode history targets m_EditorScene; a separate transient play-mode history targets
		// the runtime m_ActiveScene and is discarded on Stop. UndoSceneEdit/RedoSceneEdit operate on
		// whichever is active for the current SceneState.
		std::map<UUID, std::string> CaptureSceneEntities(const Ref<Scene>& scene, std::string& outMeta) const;
		void ResetUndoHistory();                                  // baseline = current, clear stacks
		void CommitSceneSnapshot();                               // diff vs baseline; push a step for the changed entities
		void PollSceneEditForUndo();                              // per-frame: commit once an active edit finishes
		void UndoSceneEdit();
		void RedoSceneEdit();
		void RestoreSceneState(const std::string& meta, const std::map<UUID, std::string>& entities);
		void RestoreSceneStep(const UndoCommand& command, bool undo);  // patch only the step's entities in place
		void RestoreSelection(const std::vector<UUID>& handles);  // select the entities an undo/redo touched
		void UI_UndoToast();                                      // transient "Undo/Redo: <label>" overlay
		void UI_ScriptToast();                                    // transient C#-reload status overlay
		void ReloadScriptsWithFeedback();                         // reload C# + sync storage + toast the result
		void OpenHelpTopic(std::string_view topic);               // shows the Help panel at a manual topic
		void AdoptEditorScene(const Ref<Scene>& scene);           // retarget panels/viewport/renderer

		// Play-mode undo (Phase 7): a transient stack over the runtime scene, discarded on Stop. An
		// undo restores by rebuilding the runtime scene from a snapshot and restarting its runtime, so
		// physics/scripts reset to that point.
		std::vector<UndoCommand>& ActiveUndoStack() { return m_SceneState == SceneState::Edit ? m_UndoStack : m_PlayUndoStack; }
		std::vector<UndoCommand>& ActiveRedoStack() { return m_SceneState == SceneState::Edit ? m_RedoStack : m_PlayRedoStack; }
		void BeginPlayUndoHistory();                              // baseline the runtime scene, clear play stacks
		void CommitPlaySnapshot();                                // diff the runtime scene, push a play step
		void RestoreRuntimeState(const std::string& meta, const std::map<UUID, std::string>& entities);
		void SwitchPlayScene(AssetHandle sceneHandle);            // a script loaded another scene during Play (C# Scene.Load)
		void AdoptRuntimeScene(const Ref<Scene>& scene);          // stop old runtime, swap, restart, retarget

		// Non-scene undo commands push through this (renderer/project settings, and future subsystems).
		void PushUndoCommand(const std::string& label, std::function<void()> undo, std::function<void()> redo, size_t bytes = 0);
		void TrimUndoStack(std::vector<UndoCommand>& stack);      // evict oldest steps past the size/byte budget
		// Renderer/project settings (Phase 6): captured/compared as a ProjectSceneRendererSettings,
		// which excludes the transient debug-view toggles by construction.
		ProjectSceneRendererSettings CaptureRendererSettings() const;
		void CaptureRendererSettingsBaseline();
		void CommitRendererSettings();
		void ApplyRendererSettings(const ProjectSceneRendererSettings& settings);

		void UpdateDiscordPresence();

		void OnScenePlay();
		void OnSceneSimulate();
		void OnSceneStop();
		void OnScenePause();   // toggles
		void OnSceneStepFrame();
		void ResetRendererDebugViews();
		void SyncEditorDebugViewsFromRenderer();
		void SuspendRendererDebugViewsForPlay();
		void RestoreRendererDebugViewsAfterPlay();

		void OnDuplicateEntity();

		// UI Panels
		void LoadEditorPreferences();
		void SaveEditorPreferences() const;
		void ApplyEditorPreferences();
		void UpdateGamepadNavigation();
		void LoadUserPreferences();
		void SaveUserPreferences() const;
		void AddRecentProject(const std::filesystem::path& projectPath);
		void RemoveRecentProject(const std::filesystem::path& projectPath);
		std::vector<RecentProject> GetRecentProjects() const;
		std::filesystem::path GetStartupProjectPath() const;
		std::filesystem::path m_RequestedProject; // from the command line; wins over the startup preference
	private:
		// Before m_PanelManager: ProjectSettingsWindow holds a reference to it.
		RuntimeExport::RuntimeBuildJob m_RuntimeBuildJob;
		Scope<PanelManager> m_PanelManager;
		Scope<EditorWorkspaceManager> m_Workspaces;

		bool m_VSync = true;
		// Frames per second the main loop is paced to when VSync is off. 0 == unlimited.
		int m_TargetFrameRate = 0;
		// Swapchain image count. Under MAILBOX this sets the frame-rate ceiling at roughly
		// (count - 1) x display refresh, so it is a perf control, not just memory.
		int m_SwapChainBufferCount = 3;
		// IMMEDIATE (tears, can exceed refresh) vs MAILBOX (tear-free) when VSync is off.
		bool m_PreferImmediatePresentMode = false;

		Ref<Renderer2D> m_Renderer2D;

		Ref<Viewport> m_EditorViewport;
		Ref<SceneRenderer> m_SceneRenderer;
		ReflectionProbeBaker m_ProbeBaker;
		// Renderer regression capture; null unless LUX_GOLDEN_DIR is set.
		Scope<GoldenCapture> m_GoldenCapture;
		// LUX_PLAY_SELFTEST=<frames> (tests/play/run_play.py): Play the start scene that many
		// frames, then close. 0 when unset; never set in Dist.
		uint32_t m_PlayTestFrames = 0;
		SimulationThread m_SimulationThread;
		bool m_PlayTestStarted = false;
		// LUX_STARTUP_SELFTEST=<report> (tests/editor/run_dist_editor_start.py), every config: after this
		// many frames (so material graphs had their Update), write PASS there and close. 0 when unset.
		uint32_t m_StartupTestFrames = 0;
		std::string m_StartupTestReport;
		// Filled by a detached thread; Done is set last, so the main thread reads the rest only after it.
		struct Release
		{
			std::atomic<bool> Done = false;
			std::string Version, Notes, Url;
		};
		std::shared_ptr<Release> m_NewRelease;
		void CheckForNewRelease();
		void DrawNewRelease();
#ifndef LUX_DIST
		void DrivePanelSmoke();
		std::string m_PanelSmokeReport;
		uint32_t m_PanelSmokeFrame = 0;
		size_t m_PanelSmokeLayout = 0;
#endif
		Ref<SceneHierarchyPanel> m_SceneHierarchyPanel;
		Ref<SceneRendererPanel> m_SceneRendererPanel;
		Ref<RendererDebuggerPanel> m_RendererDebuggerPanel;
		Ref<ProfilerPanel> m_ProfilerPanel;
		Ref<CloudDebugPanel> m_CloudDebugPanel;
		Ref<Scene> m_KeptClouds; // the Play scene's clouds, taken by the cloud panel's Save
		Ref<HelpPanel> m_HelpPanel;
		// Kept only so OnOverlayRender can read its visualisation settings; the PanelManager owns
		// the panel and drives everything else about it.
		Ref<AudioDebugPanel> m_AudioDebugPanel;
		Ref<TilePalettePanel> m_TilePalettePanel;
		Collider2DTool m_Collider2DTool;
		Ref<ParticleEditorPanel> m_ParticleEditorPanel;
		Ref<EditorConsolePanel> m_ConsolePanel;
		// OnUpdate drives its per-frame render around the scene update.
		Ref<GameViewPanel> m_GameViewPanel;

		Scope<CommandPalette> m_CommandPalette;
		// Scene queries and edits for scripted or external tools; its queue runs after the undo poll,
		// between user edits, and each completed edit is one undo step.
		Scope<EditorToolHost> m_ToolHost;
		Scope<SplashScreen> m_SplashScreen;   // startup / Help → Splash Screen; forced while no project is open
		Scope<StartupSplash> m_StartupSplash; // the loading splash: OnAttach, then the first few frames

		// Viewport camera bookmarks: Ctrl+<1-9> sets, <1-9> jumps (session-only for now).
		struct CameraBookmark
		{
			glm::vec3 FocalPoint{ 0.0f };
			float Distance = 10.0f;
			float Pitch = 0.0f;
			float Yaw = 0.0f;
			bool Set = false;
		};
		std::array<CameraBookmark, 10> m_CameraBookmarks{};   // slots 1..9; index 0 unused

		// Pinned entities (by UUID) for the current scene; cleared on scene load, jump = select + frame.
		std::vector<UUID> m_EntityBookmarks;

		// Temp
		Ref<VertexBuffer> m_SquareVA;
		Ref<Shader> m_FlatColorShader;
		Ref<Framebuffer> m_Framebuffer;

		Ref<Scene> m_ActiveScene;
		Ref<Scene> m_EditorScene;
		std::filesystem::path m_EditorScenePath;

		// Prefab focus/edit mode state. While active, m_EditorScene is a copy of the prefab's scene and
		// m_PreFocusScene is the scene to restore on exit.
		bool m_PrefabEditMode = false;
		AssetHandle m_EditingPrefabHandle = 0;
		std::string m_EditingPrefabName;
		std::string m_EditingPrefabBaseName;   // non-empty when editing a variant
		Ref<Scene> m_PreFocusScene;
		std::filesystem::path m_PreFocusScenePath;

		// Undo/redo: a labelled command stack with granular, per-entity storage. Each step records
		// only the entities that actually changed (before/after YAML; an empty string means the entity
		// was absent — i.e. created or deleted), plus the scene metadata if it changed — so history is
		// O(change), not O(scene). m_Baseline* is the current committed state kept whole; a commit
		// diffs the scene against it and stores the difference. Restore reassembles the target state
		// and runs the whole-scene deserialize, which is why it stays safe against the two-way
		// parent/child links. m_UndoCommitPending defers the commit until the active edit finishes.
		// (EntityDelta / UndoCommand are defined near the top of the class, above the undo methods.)
		std::vector<UndoCommand> m_UndoStack;
		std::vector<UndoCommand> m_RedoStack;
		std::string m_BaselineMeta;
		std::map<UUID, std::string> m_BaselineEntities;
		ProjectSceneRendererSettings m_RendererSettingsBaseline;

		// Transient play-mode history (over the runtime m_ActiveScene); baselined on Play/Simulate,
		// discarded on Stop.
		std::vector<UndoCommand> m_PlayUndoStack;
		std::vector<UndoCommand> m_PlayRedoStack;
		std::string m_PlayBaselineMeta;
		std::map<UUID, std::string> m_PlayBaselineEntities;
		std::string m_PendingUndoLabel = "Edit";
		bool m_UndoCommitPending = false;
		// Transient "Undo: <label>" / "Redo: <label>" toast (Phase 9 polish).
		std::string m_UndoToastText;
		double m_UndoToastTime = -100.0;

		std::string m_ScriptToastText;
		double m_ScriptToastTime = -100.0;
		ImU32 m_ScriptToastColor = 0;
		bool m_GizmoWasUsing = false;
		// History is bounded by both a step count and a memory budget; a commit evicts the oldest steps
		// until it is under both (but always keeps at least one, even if a single step is huge).
		static constexpr size_t s_MaxUndoDepth = 256;
		static constexpr size_t s_MaxUndoBytes = 128ull * 1024 * 1024;   // 128 MB of snapshot payload
		Ref<UserPreferences> m_UserPreferences;
		std::filesystem::path m_UserPreferencesPath;
		std::string m_ImGuiIniPath; // io.IniFilename points into this; OnDetach saves and clears it before the layer dies.
		Entity m_SquareEntity;
		Entity m_CameraEntity;
		Entity m_SecondCamera;

		bool m_PrimaryCamera = true;

		Ref<Texture2D> m_CheckerboardTexture;

		glm::vec4 m_SquareColor = { 0.2f, 0.3f, 0.8f, 1.0f };

		int m_GizmoType = -1;

		bool m_ShowPhysicsColliders = false;
		SceneRenderer::GridSettings m_GridSettings;
		bool m_ShowBoundingBoxes = false;
		AssetHandle m_LastInvalidBoundsMesh = 0;
		bool m_ShowEntityIcons = true;
		// Viewport wireframes: each camera's view frustum, and each light's reach (a point light's range
		// sphere, a spot light's cone, an area light's shadow frustum or range sphere). Persisted as
		// Editor.CameraFrustums / Editor.LightVolumes.
		enum class OverlayVolumeMode : int32_t
		{
			Off = 0, Selected = 1, All = 2
		};
		OverlayVolumeMode m_CameraFrustumMode = OverlayVolumeMode::Selected;
		OverlayVolumeMode m_LightVolumeMode = OverlayVolumeMode::Selected;
		bool m_ShowViewportPerformanceHUD = false;
		float m_StatusGPUTime = 0.0f;
		// Drive editor UI with a controller (ImGui gamepad navigation). Persisted as
		// Editor.GamepadNavigation*; suspended during Play so the game gets the pad.
		bool m_GamepadNavigation = false;
		// Chosen controller. Empty GUID = Auto (first connected gamepad). JoystickID is the slot it
		// was last seen in, used to tell identical models (same GUID) apart.
		ImGuiGamepadInfo m_GamepadNavigationDevice;

		// Editor layout mode: Simple (a fixed, minimal default arrangement) vs Advanced (a fuller
		// workspace with the diagnostic panels docked). Persisted as Editor.SimpleLayout.
		bool m_SimpleLayout = true;
		// Frosted-glass backdrops behind popups and the translucent viewport overlays.
		bool m_GlassOverlays = true;
		bool m_FocusSceneViewRequested = false;
		bool m_ShowRuntimeExportWindow = false;
		std::string m_RuntimeExportError;
		std::filesystem::path m_LastRuntimeExportRoot, m_LastRuntimeExportExecutable;
		// The export in progress, with the settings Export was clicked with. While it exists the export
		// overlay locks the editor.
		struct PendingRuntimeExport
		{
			Ref<Project> ExportedProject;
			std::filesystem::path Folder;
			ProjectRuntimeExportSettings Settings;
			// False while its build runs. Then one RuntimeExportStep per frame, so the overlay redraws.
			bool Writing = false;
			bool OpenFolderWhenDone = true;
			// "Export and Run": start the exported game when the export finishes.
			bool RunWhenDone = false;
			uint32_t NextStep = 0;
			// Resolved by RuntimeExportStep::Prepare for the steps after it.
			std::filesystem::path RuntimeExe;
			std::filesystem::path ResourcesSource;
			std::filesystem::path DotNetSource;
			std::filesystem::path ScriptModule;
			std::filesystem::path ExportRoot;
			std::filesystem::path ExportAssets;
			std::filesystem::path ExportedExe;
			std::string BuildName;
		};
		std::optional<PendingRuntimeExport> m_PendingRuntimeExport;
		// 2D view: snap moves to whole pixels at this scale (1 / pixels-per-unit world units).
		bool m_PixelSnap2D = true;
		bool m_ShowTileGrid2D = true;      // 2D view: cell lines over each tilemap

		float m_PixelsPerUnit2D = 100.0f;
		bool m_UseGizmoSnap = false;
		float m_TranslationSnapValue = 0.5f;
		float m_RotationSnapValue = 45.0f;
		float m_ScaleSnapValue = 0.1f;
		AssetHandle m_RuntimeExportIcon = 0;
		char m_RuntimeExportGameNameBuffer[256] = {};
		char m_RuntimeExportVersionBuffer[32] = {};

		enum class SceneState
		{
			Edit = 0, Play = 1, Simulate = 2
		};
		SceneState m_SceneState = SceneState::Edit;

		struct RendererDebugViewState
		{
			bool ShowGrid = false;
			bool ShowSelectedInWireframe = false;
			bool ShowPhysicsColliders = false;
			SceneRendererOptions::PhysicsColliderView PhysicsColliderMode = SceneRendererOptions::PhysicsColliderView::SelectedEntity;
			bool ShowPhysicsCollidersOnTop = false;
			bool ShowShadowCascades = false;
			bool ShowCascadeFrustums = false;
			bool ShowLightComplexity = false;
			bool ShowMaterialComplexity = false;
			bool ShowBoundingBoxes = false;
			bool ShowEntityIcons = true;
			OverlayVolumeMode CameraFrustumMode = OverlayVolumeMode::Selected;
			OverlayVolumeMode LightVolumeMode = OverlayVolumeMode::Selected;
			SceneRenderer::DebugViewMode RendererDebugView = SceneRenderer::DebugViewMode::Final;
			Viewport::DisplayMode DisplayMode = Viewport::DisplayMode::Lit;
		};
		RendererDebugViewState m_PlayModeDebugViewState;
		bool m_PlayModeDebugViewsSuspended = false;

		ImVec4 m_AnimatedTitlebarColor = ImGui::ColorConvertU32ToFloat4(Colors::Theme::borderSubtle);
		ImVec2 m_TitleBarDragRectMin = { 0.0f, 0.0f };
		ImVec2 m_TitleBarDragRectMax = { 0.0f, 0.0f };
		// Local-space rect of the titlebar transport, excluded from the drag zone so its buttons
		// stay clickable instead of initiating a window move.
		ImVec2 m_ToolbarPopupPos = { 0.0f, 0.0f }; // where the Scene View toolbar's open menu hangs
		ImVec2 m_TitleBarTransportRectMin = { 0.0f, 0.0f };
		ImVec2 m_TitleBarTransportRectMax = { 0.0f, 0.0f };
		static constexpr float k_TitlebarHeight = 40.0f;
		float m_TitlebarHeight = k_TitlebarHeight;

		bool m_ShowImGuiMetrics = false;
		bool m_ShowImGuiStyleEditor = false;
		bool m_ShowAboutPopup = false;
#if LUX_ENABLE_PROFILING
		// Starts the Tracy program, or opens the dialog that offers to install it.
		void OpenTracy();
		void UI_TracyPopup();
		bool m_ShowTracyPopup = false;
		std::future<std::string> m_TracyInstall; // an error, or empty when it worked
		std::string m_TracyMessage;
#endif

		// A project with older files, waiting for the person to choose Upgrade or Cancel (docs/PROJECT_FORMAT_PLAN.md).
		struct PendingProjectUpgrade
		{
			std::filesystem::path Path;
			ProjectUpgradeReport Report;
		};
		std::optional<PendingProjectUpgrade> m_PendingProjectUpgrade;
		std::string m_ProjectNotice; // why a project was not opened; shown until closed

		bool m_SceneChangedSinceAutosave = false;
		bool m_PreFocusSceneChanged = false;              // the same flag, kept while editing a prefab
		double m_NextAutosaveTime = 0.0;
		std::optional<std::filesystem::path> m_RecoveryOffer;  // scene path with a newer autosave; empty == unsaved scene
		bool m_RecoveryAccepted = false;

		// Editor resources
		Ref<Texture2D> m_IconPlay, m_IconPause, m_IconStep, m_IconSimulate, m_IconStop;
	};
}

# Panels Reference

Every panel in the editor: what it is for, how to use it, how it was built, and how to change it.
All panels derive from `EditorPanel` and are registered in `EditorLayer::OnAttach`
(`Editor/Source/EditorLayer.cpp:350`–`393`). See [Architecture → Panel system](Architecture.md#the-panel-system-panelmanager)
for the mechanism; this page is the per-panel catalogue.

Panels split across two source homes:

- **Core panels** (`Core/Source/Lux/Editor/`) — reusable, engine-level panels that a runtime tool or
  another front-end could also use (Scene Hierarchy, Console).
- **Editor panels** (`Editor/Source/Panels/`) — editor-application-specific panels.

---

## Scene Hierarchy + Inspector

**Class:** `SceneHierarchyPanel` · `Core/Source/Lux/Editor/SceneHierarchyPanel.{h,cpp}`
**Registered as:** "Scene Hierarchy", open by default.

### What it is

The entity tree of the active scene **and** the property inspector for the selected entity — one
panel, split into a hierarchy region on top and a components region below (Hazel-style combined
outliner + inspector).

### How to use it

- **Select** an entity by clicking its row; the selection drives the gizmo, the inspector, and the
  viewport selection badge.
- **Reparent** by dragging one row onto another.
- **Rename** via double-click / F2.
- **Add components** through the inspector's "Add Component" button; each component draws its own
  editable widgets.
- The **Transform** component draws position/rotation/scale as three coloured X/Y/Z drag fields.

### How it was built

`SetSceneContext` (called by the manager on scene changes) points the panel at the live
`entt::registry`. The tree is drawn recursively from root entities; the inspector switches on each
attached component type and draws the matching widgets.

The transform's three-axis control is `DrawVec3Control` (`SceneHierarchyPanel.cpp`, ~line 200). It
uses ImGui's `PushMultiItemsWidths(3, …)` so the X/Y/Z fields share the row width, a coloured button
per axis, and `ImGui::DragFloat("##X", &values.x, …)` for each field.

> **Gotcha, already fixed — do not reintroduce it.** The fields must be raw `ImGui::DragFloat`, *not*
> `ImGuiEx::Property("##X", …)`. `Property` draws its label as visible `ImGui::Text`, so the `##X`
> would render literally, and it pushes/pops its own item width (ignoring `PushMultiItemsWidths`),
> breaking the layout. Row vertical spacing comes from a trailing `ImGui::Dummy(ImVec2(0, 5))` and
> the axis buttons are separated with `ImGui::SameLine(0.0f, 8.0f)`.

### How to modify

- **Add a component to the inspector:** add a `DrawComponent<YourComponent>(...)` block in the
  inspector section, following an existing component as a template. (Also update `Components.h`, the
  serializer, copy/prefab paths — see the silent-failure checklist in `.claude/skills/cr/SKILL.md`.)
- **Change transform field spacing/precision:** edit `DrawVec3Control` — the `"%.2f"` format, the
  `0.1f` drag speed, the `Dummy` height, the `SameLine` gap.

---

## Log / Console

**Class:** `EditorConsolePanel` · `Core/Source/Lux/Editor/EditorConsolePanel.{h,cpp}`,
with `EditorConsole/ConsoleMessage.h` and `EditorConsole/EditorConsoleSink.h`.
**Registered as:** "Log", open by default.

### What it is

The in-editor log. It receives engine and script log messages through a **spdlog sink**
(`EditorConsoleSink`, a `friend class`) and renders them as a filterable, colour-coded list.

### How to use it

- Messages are tagged **INFO / WARNING / ERROR** and tinted accordingly.
- Filter by level and clear the log from the panel's controls.
- Script `Console.Log`-style calls and engine `LUX_*` logs both land here.

### How it was built

`EditorConsoleSink` implements spdlog's sink interface and pushes each formatted record as a
`ConsoleMessage` into the panel's buffer (thread-safe, since logs can come from any thread). The
panel renders rows with the message body and timestamp in the **Mono** font for alignment, the
timestamp dimmed (`textDarker`), and the level tag coloured:

```cpp
s_InfoTint    = ImVec4(0.471f, 0.667f, 1.0f, 1.0f);   // blue
s_WarningTint = ImVec4(0.878f, 0.635f, 0.302f, 1.0f); // amber
s_ErrorTint   = ImVec4(0.910f, 0.329f, 0.329f, 1.0f); // red
```

### How to modify

- **Retune the level colours:** edit `s_InfoTint` / `s_WarningTint` / `s_ErrorTint` in
  `EditorConsolePanel.cpp`.
- **Change the row font:** the row wraps the timestamp+message in
  `ImGuiEx::Fonts::PushFont("Mono")` / `PopFont()` — swap the font name to restyle.
- **Capture a new log source:** anything logged through the engine's spdlog logger already appears;
  no wiring needed.

---

## Content Browser

**Class:** `ContentBrowserPanel` · `Editor/Source/Panels/ContentBrowserPanel.{h,cpp}` +
`Editor/Source/Panels/ContentBrowser/ContentBrowserItem.{h,cpp}`.
**Registered as:** "Content Browser", open by default.

The asset browser is large and was recently rebuilt (grid/list, type-filter chips, sort, favourites,
details footer). It has its **[own page: Content Browser](Content-Browser.md)**.

---

## Beam (text editor)

**Class:** `TextEditorPanel` · `Editor/Source/Panels/TextEditorPanel.{h,cpp}`.
**Registered as:** "Beam", open by default.

### What it is

An in-editor, multi-tab code/text editor (branded **Beam**), used to edit script and text files
without leaving the editor. Built on the ImGuiColorTextEdit widget with a custom themed shell.

### How to use it

Open a file by activating a script (`.cs`) in the Content Browser — the editor forces the Beam panel
open and loads the file into a new tab (`EditorLayer.cpp:450`+). Shortcuts (Beam must be focused):

| Shortcut | Action |
|---|---|
| `Ctrl+N` | New file |
| `Ctrl+S` | Save current tab |
| `Ctrl+W` | Close current tab |
| `Ctrl+F` | Find / Replace |
| `Ctrl+G` | Go to line |
| `Ctrl+PageDown` / `Ctrl+PageUp` | Next / previous tab |

(`Ctrl+Tab` is intentionally **not** used — ImGui reserves it for window navigation;
`TextEditorPanel.cpp:249`.)

### How it was built

Each open file is a `Document { TextEditor Editor; std::filesystem::path Path; bool Dirty; }`, held in
a `std::vector<Scope<Document>>` with `m_ActiveDocument` as the current index. The shell adds:

- A **"BEAM" wordmark** (Display font) and a toolbar of icon buttons (new/save/find — FontAwesome
  glyphs `LUX_ICON_FILE_O`, `LUX_ICON_FLOPPY_O`, `LUX_ICON_SEARCH`).
- A **Mono status bar** (line/column, dirty state).
- A **tab bar**, one tab per document, id'd by the document's address so tabs stay unique.
- Shortcut handling in `HandleShortcuts()` (`TextEditorPanel.cpp:226`), and a go-to-line popup and
  find/replace window.

### How to modify

- **Add a shortcut:** extend `HandleShortcuts()` — guard on `io.KeyCtrl` and
  `ImGui::IsKeyPressed(ImGuiKey_X, false)` (the `false` disables repeat).
- **Restyle the shell:** the wordmark uses `ImGuiEx::Fonts::PushFont("Display")`, the status bar
  `"Mono"`; toolbar buttons go through the panel-local `ToolbarIconButton(...)` helper.
- **Change what opens in Beam:** the Content Browser activation callback for `AssetType::ScriptFile`
  in `EditorLayer.cpp` decides which asset types route here.

---

## Scene Renderer

**Class:** `SceneRendererPanel` · `Editor/Source/Panels/SceneRendererPanel.{h,cpp}`.
**Registered as:** "Scene Renderer", closed by default (Advanced layout).

### What it is

The control surface for **every renderer setting** of the active scene's `SceneRenderer` — quality
presets, culling, LODs, mesh shaders/VRS, render-scale modes (with a custom scale up to 2 and upscale sharpness), GTAO, SSR, SMAA, shadows, bloom, DOF,
and the **scene post-processing** (exposure, tonemap, colour grading). It also owns the **Save
Renderer Settings** button (project-level) and the "Unsaved renderer settings" dirty indicator.

### Key design facts

- Two accumulators drive the end-of-frame refresh: `projectSettingsChanged` (writes back to project
  settings via `SyncProjectSettingsFromContext()`) and `screenSpaceResourcesChanged` (triggers
  `m_Context->RefreshScreenSpaceEffectResources()`). Every setting `|=`'s the right one.
- **Post-processing** (exposure/tonemap/grading) is saved with the **scene**, not the project — the
  scene owns those settings now that per-volume post-processing is gone
  (`SceneRendererPanel.h:17`).
- Some settings gate on GPU capability (`Renderer::SupportsMeshShaders` /
  `SupportsVariableRateShading`) and show a disabled fallback when unsupported.

### How to modify

- **Add a setting:** add the widget in the matching section, wire it to the `SceneRendererOptions`
  field, and `|=` the correct accumulator. Preserve the clamps and the `m_Context->` refresh calls.
- A from-scratch presentation revamp of this panel (search box + collapsible category cards + a
  modern toggle widget) is designed in `.claude/plans/lexical-scribbling-robin.md` — read it before
  restyling; the key risk is silently dropping a setting or a `|=`.

---

## Renderer Debugger

**Class:** `RendererDebuggerPanel` · `Editor/Source/Panels/RendererDebuggerPanel.{h,cpp}`.
**Registered as:** "Renderer Debugger", closed by default.

The deep per-pass GPU profiler: a frame-history plot and a per-pass GPU-time bar chart (ImPlot),
plus render-graph introspection. Distinct from the **Profiler**, which is the consolidated
CPU+GPU overview. Use this when you need render-graph-level detail beyond the Profiler's pass list.

---

## Profiler

**Class:** `ProfilerPanel` · `Editor/Source/Panels/ProfilerPanel.{h,cpp}`.
**Registered as:** "Profiler", closed by default.

The consolidated in-editor performance view — pure visualization over data the engine already
collects, so it adds no instrumentation of its own:

- **Stat chips** — FPS, frame time, CPU (main-thread work), GPU (scene) — turning red over the
  selected frame budget (30/60/120/144 fps).
- **Frame-time graph** — CPU (amber) and GPU (teal) history overlaid, with a dashed budget line;
  pausable.
- **CPU** — the coarse `Application::PerformanceTimers` (main/render thread work & wait, script,
  physics) plus every named `ScopePerfTimer` zone (`Application::GetProfilerPreviousFrameData()`),
  sorted by cost.
- **GPU Passes** — `SceneRenderer::Statistics::PassProfiles` sorted by GPU time, with pipeline
  statistics.
- **Scene & Memory** — draw calls, visible/GPU-visible instances, and VRAM/texture/buffer/render-
  target usage (folded in from the former Statistics panel).

This replaced the old lightweight **Statistics** panel; the Renderer Debugger keeps the deeper
per-pass render-graph view.

> **Build note:** `ProfilerPanel` is a source file that must be in the generated project. On
> Windows, adding it requires re-running `scripts\Win-GenProjects.bat`, or you get
> `LNK2001 unresolved external symbol … ProfilerPanel::OnImGuiRender`. Premake does not regenerate
> itself (see `.claude/docs/Building.md`).

---

## Command Palette

**Class:** `CommandPalette` · `Editor/Source/CommandPalette.{h,cpp}`.
**Invoked with:** `Ctrl+Shift+P` (not a docked panel — a centered overlay owned by `EditorLayer`).

A fuzzy-searchable launcher for every menu action and panel: type to filter, `↑`/`↓` to move,
`Enter` to run, `Esc` or click-outside to dismiss. `EditorLayer::RegisterCommands()` builds the list
(File/Edit/Scene/View/Tools/Help actions plus a toggle-open command for each registered panel);
commands carry an optional `Enabled` predicate so context-invalid entries (e.g. Undo with an empty
stack) grey out.

---

## Splash Screen

**Class:** `SplashScreen` · `Editor/Source/SplashScreen.{h,cpp}`.
**Invoked with:** startup (when *Application Settings → Show Splash Screen* is on) and
*Help → Splash Screen* — not a docked panel, a centered window owned by `EditorLayer`.

Modelled on Blender's splash: a banner with the engine version, **New Project…** / **Open Project…**
on the left and **Recent Projects** on the right (hover for path and last-opened time, right-click
to open, show in Explorer, or remove from the list). A footer holds the two startup preferences —
*Show at startup* (`UserPreferences::ShowSplashScreen`) and *Reopen last project automatically*
(`Editor.AutoOpenMostRecentProject`). With a project open, the editor below the titlebar is dimmed;
Esc (once no field is being edited) or a click outside dismisses it. It replaces Hazel's separate
launcher executable. The card is drawn to the "LuxEngine Splash Screen" design (theme colours only),
with every size run through `ImGuiEx::Fonts::GetScale()` so it follows the editor's UI scale.

- **No project open** — `EditorLayer::OnImGuiRender` keeps the dockspace alive
  (`ImGuiDockNodeFlags_KeepAliveOnly`) but draws no panels or viewport, `OnUpdate` skips scene
  rendering, and the splash is forced open and cannot be dismissed. File → Close Project gets here.
- **New Project** opens the splash's form (name + location). The name must be a C# identifier (it
  becomes `DefaultNamespace` and the script assembly name). `EditorLayer::CreateProject` writes
  `<location>/<name>/<name>.luxproj` plus an empty `Assets/` tree (Scenes, Scripts/Source, Materials,
  Meshes/Source, Textures) and opens it. No C# project is generated yet — scripting stays off until
  one exists.
- Opening any project (from the splash, the File menu or `Ctrl+O`) closes the splash.

---

## Application Settings

**Class:** `ApplicationSettingsPanel` · `Editor/Source/Panels/ApplicationSettingsPanel.{h,cpp}`.
**Registered as:** "Application Settings", closed by default.

Editor-wide / engine-wide settings that are not project-specific: VSync, target frame rate (0 =
unlimited when VSync off), swapchain buffer count, present mode (Immediate vs Mailbox), and the
**core threading policy** (Single vs Multi — the setting that `LuxEditorApp.cpp` reads from
`App.lsettings` at startup). It also sets how many frames a second a connected Tracy profiler records in detail and whether it records call stacks (`Profiler.h`). Constructed with the content-browser handle, the editor-preferences
bindings, and the user preferences (`EditorLayer.cpp:388`).

---

## Asset Manager

**Class:** `AssetManagerPanel` · `Editor/Source/Panels/AssetManagerPanel.{h,cpp}`.
**Registered as:** "Asset Manager", closed by default.

A view into the `AssetManager`'s registry — every known `AssetHandle`, its type, and its source path.
Use it to inspect/debug asset import state (which handles resolved, which are missing). See the asset
pipeline section of `CLAUDE.md` for the underlying model.

---

## Project Settings

**Class:** `ProjectSettingsWindow` · `Editor/Source/Panels/ProjectSettingsWindow.{h,cpp}`.
**Registered as:** "Project Settings", closed by default.

Per-project configuration (the `Project` object's settings) — physics, scripting, renderer defaults,
input actions, and the startup scene. Changes here write to the `.luxproj` file.

---

## History

**Class:** `UndoHistoryPanel` · `Editor/Source/Panels/UndoHistoryPanel.h` (header-only).
**Registered as:** "History", closed by default.

A dockable view of the undo/redo stack (past states at the top, current position in the middle,
redoable states below, dimmed). Clicking any row jumps straight to that state. It is decoupled from
`EditorLayer` by a set of function **bindings** (label getters + undo/redo drivers) passed to its
constructor, and it's header-only so it adds no `.cpp` (no project regen). See
[Undo / Redo](Undo-Redo.md) for the system behind it.

---

## Light Settings

**Class:** `LightSettingsPanel` · `Editor/Source/Panels/LightSettingsPanel.{h,cpp}`.
**Registered as:** "Light Settings", closed by default.

Scene-level lighting/environment controls (sky, ambient, environment map) that aren't tied to a
single light entity.

---

## Clouds

**Class:** `CloudDebugPanel` · `Editor/Source/Panels/CloudDebugPanel.{h,cpp}`, content in `Core/Source/Lux/Editor/CloudEditorUI.h`.
**Registered as:** "Clouds", closed by default; `F6` toggles it, also during Play.

Tabs for placed clouds (add, remove, shape and look), sky layers, render settings and shader data. During Play,
**Save to Scene** keeps the clouds as they are: they go into the edited scene when Play stops, as one undo step.
Without it they are dropped. Debug and Release players show the same panel on `F6` but cannot save.

**Rebuild over 4 Frames** (render settings, off by default) draws the clouds at half resolution and traces one pixel in
four each frame, filling the rest from the frame before. Clouds are sharper and cost less, but fast movement can leave
trails.

---

## Environment

**Class:** `EnvironmentPanel` · `Editor/Source/Panels/EnvironmentPanel.{h,cpp}`, tools in `Core/Source/Lux/Editor/EnvironmentTools.{h,cpp}`.
**Registered as:** "Environment", closed by default.

Weather presets, one row per effect and the grass scatter (the brushes are on the Scene View's tool shelf). See [Environment panel](Environment.md).

---

## Material Editor

**Classes:** `MaterialEditorPanel`, `MaterialPreview`, `MaterialThumbnailer` ·
`Editor/Source/Panels/MaterialEditor/`.
**Registered as:** "Material Editor", closed by default. Opens itself when a material is opened.

Open a material by double-clicking it in the Content Browser, or with the **Edit** button under a
Static Mesh in the Inspector. Each material gets a tab; a dot marks unsaved changes, and closing a
dirty tab asks to Save, Discard or Cancel.

- **Preview** (left): a live render of the material on a sphere, cube, cylinder, plane or torus from
  the project's `Meshes/Source/Default/` folder. Drag to orbit, scroll to zoom; the sky light can be
  turned off. Changes show immediately, in the scene too.
- **Properties** (right): Surface (base color, metallic, roughness, specular, and opacity on
  transparent materials), Emission (color, intensity, map), Texture Maps (base color, normal with
  strength, metallic / roughness / occlusion with a channel picker for packed ORM maps, height as a
  bump map), UV (tiling, offset, rotation) and Rendering (cast shadows).
- **Save / Revert**: edits change the loaded material right away but reach the `.lmat` file only on
  Save. Revert returns to the saved state. Every finished edit — a whole slider drag, a Revert — is
  one step on the editor's undo stack (`Ctrl+Z`).

The Inspector lists **Material Slots** for meshes with more than one submesh, so each slot can take
its own material. The Content Browser shows a rendered thumbnail for each material, regenerated
after the file changes.

---

## Audio Debugger

Read-only view of the live audio stack — backends, banks, events, voices, acoustics timings, bus
meters and project validation — plus the controls for the Soundwave acoustics overlay drawn into
the viewport. `Editor/Source/Panels/AudioDebugPanel.{h,cpp}`, opened with **View → Audio
Debugger**, closed by default and docked bottom in the default layout.

One thing to know before editing it: its `AudioVisualisationSettings` is *edited* here but *drawn*
by `EditorLayer::OnOverlayRender`.

Full page: **[Audio](Audio.md)**.

---

## Where to go next

- The Content Browser has its own deep-dive: **[Content Browser](Content-Browser.md)**.
- To add your own panel: **[Extending → Add a panel](Extending.md#recipe-add-a-new-panel)**.
- Panel styling (fonts, colours, icons, the `ImGuiEx` helpers): **[Theme, Fonts & Icons](Theme-Fonts-Icons.md)**.

## Scene Renderer: Path Tracing (ray-traced features)

The **Path Tracing** card in the Scene Renderer panel controls the opt-in ray-traced features. They need a GPU with ray queries
(the card says so when it has none) and cost nothing while off; the raster renderer stays the default.

- **Enable Path Tracer** displays a progressive path-traced frame and saves the choice with **Max Bounces** and **Target Samples** in the scene. Accumulation restarts when the camera, scene or lights change. **Reset Accumulation** restarts the current view. **Uniform Environment** enables the white-furnace test.
- **Diff vs Raster** shows an error heat map of the raster frame against the path tracer, with MAE and PSNR; **Diff Scale** is the error mapped to red and **Diff Peak (HDR)** lets bright areas count. The **Diff Lightmap**, **Diff Realtime GI** and **Diff RTGI** buttons set the right combination.
- **Power Light Sampling** and **Multiple Importance Sampling** (on) lower the noise with many or large lights without changing the converged image. **Adaptive Threshold** (0 = off) stops tracing pixels whose estimate has settled; **Sample Count Heat Map** shows how many samples each pixel got. **ReSTIR DI (biased)** resamples direct light across pixels and frames (many lights at a few samples; pixel-centre rays). **Ray Sorting** is experimental and measured slower, so it is off.
- **RTGI History**, **ReSTIR GI Reuse (biased)** and **RTGI Denoiser** tune temporal GI. **Half-Resolution RTGI** denoises at half width and height, then reconstructs indirect light at full resolution. **Compact BLASes**, **Refit Skinned BLASes** and **Refit TLAS** are enabled by default.
- **NVIDIA NRD** uses RELAX to denoise native-resolution ray-traced GI. **DLSS Ray Reconstruction** denoises one path-traced sample per frame and upscales it from the chosen **Reconstruction Resolution** (100%, 67%, 58% or 50%). **Reconstruction Samples** sets 1 to 16 light samples per traced pixel. **Reconstruction Preset** sets both at once. Both SDK options are available in compatible builds and saved with the scene. [Optional SDK build instructions](../../.claude/docs/Building.md#optional-nvidia-nrd-sdk)
- **Lobes**, **Glass** and **Subsurface Scattering** (all on) enable clearcoat, sheen, anisotropy, refraction and subsurface transport. Glass also transmits tinted shadow rays. **Fog Density / Albedo / Anisotropy / Radius** control homogeneous fog in the path tracer, probes, ray-traced GI, lightmap baking, ReSTIR DI and reflections. A radius of zero makes the fog unbounded.
- **Ray-Traced Reflections** replaces SSR on smooth surfaces. **Reflections Replace Sky** lets a geometry hit replace the environment reflection. **Adaptive Reflection Rays** varies the ray budget with roughness, and **Reflection Denoiser** filters rough reflections. Mirrors trace one ray.
- **Ray-Traced Shadows** traces the sun and **RT Area-Light Shadows** traces supported area lights. **RT Contact Shadows** uses a short directional trace, and **RT Ambient Occlusion** darkens diffuse light near occluders. **RT Translucent Shadows** colours transmitted light. **RT Caustics** adds focused illumination from glass.
- **Debug View** replaces the path-traced image with a heat map of bounces, rays, noise or samples per pixel. **Probe Spacing** (metres, 0 = fixed grid) sizes the realtime GI probe grid from the scene. Lightmap bakes are denoised after they finish.
- **Shader Execution Reordering** switches the path tracer to the hardware ray-tracing pipeline on supported Vulkan devices. It defaults to off and restarts path-tracer accumulation when changed.
- **Adaptive Probe Placement** moves probe planes toward areas of measured lighting variation after realtime GI warms up. It preserves the probe count set by **Probe Spacing** and defaults to off.
- The **Texture Library** panel in the View menu imports CC0 textures from Poly Haven and ambientCG. Imported maps and materials live under `Assets/Textures/Library/<name>/`.
- **Bake Lightmaps** progressively bakes indirect illumination and writes `Assets/Lightmaps/<scene>.lxlm`. Use **Generate Lightmap UVs** on mesh sources before baking. **Use Lightmaps**, **Realtime GI** and **Ray-Traced GI** select the indirect-light source.

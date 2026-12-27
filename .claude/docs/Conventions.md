# LuxEngine — Code Conventions

Project-wide style and helper-reuse rules. Read before writing or reviewing C++ in this repo.

This doc complements the rule list in `.claude/skills/send-pr/SKILL.md` (enforced by `/cr` and
`/send-pr`). Those rules are general engineering quality; the rules below are the specific choices
LuxEngine has already made. Where a rule states a ratio ("dominant", "~90%"), that number was
measured against the tree — it is the existing convention, not an aspiration imported from
somewhere else.

---

## Naming and layout

| Thing | Form | Example |
|---|---|---|
| Namespace | `Lux`, plus `Lux::Utils`, `Lux::ImGuiEx`, `Lux::Log` | `namespace Lux {` |
| Types | PascalCase | `SceneRenderer`, `MeshDrawCommand` |
| Functions / methods | PascalCase | `Renderer::BeginFrame()` |
| Member variables | `m_PascalCase` | `m_RenderThread`, `m_CurrentFrameIndex` |
| Static class members | `s_PascalCase` | `s_Instance`, `s_UniformBuffers` |
| File-scope constants | `k_PascalCase` / `kPascalCase` | `kHLSLConstantBufferPrefix` |
| Macros | `LUX_SCREAMING_SNAKE` | `LUX_CORE_ASSERT`, `LUX_PROFILE_FUNCTION` |
| Render-thread-only methods | `RT_` prefix | `RT_GetCurrentFrameIndex`, `RT_GetMaterialDescriptorSet` |

**The `RT_` prefix is load-bearing, not decorative.** A function named `RT_*` may only be called
from the render thread (or from inside a `Renderer::Submit` lambda, which runs there). Adding a
`RT_`-prefixed function means you are asserting that contract; calling one from the main thread is a
bug. See `.claude/docs/Threading.md`.

**Indentation is tabs** (`.editorconfig`: `indent_style = tab`, LF line endings, final newline).
~97% of engine lines are tab-indented — do not introduce space-indented blocks.

**Braces are Allman** (opening brace on its own line) for functions, types, and control flow.

---

## Style

These rules apply to every line you write or edit, even when nearby code differs. Bring the lines
you touch into conformance; do **not** mass-reformat untouched lines in the same change (that is
drive-by churn — see `send-pr` §1). If a whole file is inconsistent, fixing it is its own change.

### Control-flow bodies go on their own line

Measured: ~3600 Allman-style `if (...)` vs ~305 same-line bodies. The former is the convention.

```cpp
// Good
if (!m_Instance)
    return;

// Good
if (!m_Instance)
{
    Cleanup();
    return;
}

// Avoid in new code
if (!m_Instance) return;
```

Same for `else`, `for`, `while`, `do`. Exception: one-line getters/setters declared inline in a
class body (`bool IsRunning() const { return m_IsRunning; }`) — those are member definitions, not
control flow, and are used heavily throughout the engine.

### Namespace qualification

Inside `namespace Lux { ... }`, **omit the `Lux::` prefix** for anything ordinary lookup finds.
Measured: ~55 in-namespace `Lux::` uses across the whole engine — it is the rare exception, not the
norm.

```cpp
// Good — inside namespace Lux
Ref<Texture2D> tex = Renderer::GetWhiteTexture();

// Bad — redundant
Ref<Texture2D> tex = Lux::Renderer::GetWhiteTexture();
```

Exception: disambiguating a nested type against a same-named member or local, which is why
`Scene.h` writes `Ref<::Lux::RenderScene>` (the class has a private `RenderScene(EditorCamera&)`
method that would otherwise shadow the type).

### C standard-library functions — `std::`-qualified

Use `std::memcpy`, `std::memset`, `std::malloc`, `std::strlen`; include `<cstring>` / `<cstdlib>`,
not `<string.h>` / `<stdlib.h>`. Measured: 64 qualified vs 41 bare — qualified is already the
majority, and it is the portability-correct spelling (the `<cxxx>` headers only *guarantee* the
names in namespace `std`; leaking them into the global namespace is unspecified).

### Casts

Prefer `static_cast` / `reinterpret_cast` / `const_cast` / `dynamic_cast` in new code. C-style casts
are common in older engine code (`Ref.h`, `Renderer::Submit`) — treat those as legacy, not
precedent. Do not mass-rewrite them as a drive-by; do write named casts in the lines you touch.

Aggregate/functional construction of a class type (`ImVec2{ x, y }`, `Ref<T>(ptr)`) is construction,
not a cast, and stays as-is.

### File-scope declarations at the top

Anonymous namespaces, file-`static`s, and `constexpr` constants belong just below the includes —
never introduced partway down a `.cpp`. Hoist non-obvious literals into a named `constexpr` rather
than inlining them at the use site.

### Precompiled header

`Core` builds with `lpch.h` (`pchsource Source/lpch.cpp`). New `Core` `.cpp` files must include
`lpch.h` **first**. A handful of files are excluded via `flags { "NoPCH" }` in `Core/premake5.lua`
(vendored FastNoise / rapidyaml's `ryml.cpp` / imgui_stdlib, plus
`ApplicationSettings.cpp` and `DiscordppImpl.cpp`) — if you add a file that cannot use the PCH, add it to that filter rather than
fighting the include order.

---

## Memory and ownership

LuxEngine uses its own smart pointers. Headers: `Core/Source/Lux/Core/Ref.h`,
`Core/Source/Lux/Core/Base.h`, `Core/Source/Lux/Core/Memory.h`.

- **`Ref<T>`** — intrusive, atomically refcounted. `T` must derive from `RefCounted`. Create with
  `Ref<T>::Create(args...)` (or the free `CreateRef<T>(...)`). Cast with `.As<T2>()`; raw access via
  `.Raw()` / `.get()`. Pass by value to share ownership, `const Ref<T>&` to observe.
- **`WeakRef<T>`** — non-owning. Reach the object only through `Lock()`, which returns a `Ref<T>`
  (null once the object is destroyed or being destroyed) and is safe against another thread
  releasing the last strong reference at the same moment. There is no `->`: a check followed by a
  raw access can lose the object in between. `IsValid()` is advisory (pruning lists, asserts). The
  first `WeakRef` to an object creates its `WeakControlBlock` (`Core/Ref.h`), which outlives the
  object, so a `WeakRef` never mistakes a new object at a freed address for the old one. A `WeakRef`
  made from `this` in a constructor reads as dead until a `Ref` owns the object. Don't take `Lock()`
  inside a lock that the object's destructor also takes: the temporary `Ref` can be the last one.
- **`Scope<T>`** — alias for `std::unique_ptr<T>`; create with `CreateScope<T>(...)`.

**Why `Ref` deletes off the atomic's own result:** `DecRefCount()` returns the post-decrement value
and `DecRef()` deletes only when *that* returns 0. Do not "simplify" this into a decrement followed
by a `GetRefCount() == 0` check — two threads can both observe 0 and double-free. The comment in
`Ref.h` says so; keep it.

**Forbidden in engine code:** raw `new` / `delete`, `std::shared_ptr`, `std::make_shared`. Bare
`std::unique_ptr` appears in a few places (`Application::m_Window`) but `Scope<T>` is the spelling to
use.

`LUX_TRACK_MEMORY` (Debug + Release) routes `Ref<T>::Create` through a tagged allocator
(`new(typeid(T).name()) T(...)`) for the memory panel. Anything allocating outside `Ref`/`Scope`
disappears from those stats.

---

## Logging, asserts, profiling

### Logging — always tagged

`Core/Source/Lux/Core/Log.h`. Two logger families plus an editor-console logger.

```cpp
LUX_CORE_TRACE_TAG("Renderer", "GPU Info:");
LUX_CORE_WARN_TAG("AssetManager", "Missing asset {0}", handle);
LUX_CORE_ERROR_TAG("Renderer", "Uniform buffer binding collision at (set={0}, binding={1})", set, binding);
```

- Core (engine): `LUX_CORE_{TRACE,INFO,WARN,ERROR,FATAL}_TAG(tag, ...)`
- Client: `LUX_{TRACE,INFO,WARN,ERROR,FATAL}_TAG(tag, ...)`
- Untagged `LUX_CORE_INFO(...)` variants exist; **prefer the tagged forms** — the editor console
  filters on the tag (`Log::EnabledTags()`), so an untagged line cannot be filtered.
- A tag with no entry in `Log::s_DefaultTagDetails` (or the project's `Log:` block) uses the untagged
  `""` settings. Before 2026-09-27 such tags were silently dropped — `"Editor"`, `"Discord"`,
  `"RenderGraph"` and others never printed — so give a new subsystem tag a default entry when it
  needs a quieter level than Trace.

- The editor **Log panel** mirrors the terminal: one `EditorConsoleSink` sits on the Core, Client
  and editor-console loggers, so every line that passes the tag/level filters shows in both. C#
  `Log.*` calls go through `LUX_CONSOLE_LOG_*` (via `NativeLog`). The sink is thread-safe: messages
  queue and the panel drains them on the UI thread, which keeps the newest 10,000 and draws only the
  visible rows.

Tag with the subsystem name (`"Renderer"`, `"AssetManager"`, `"ScriptEngine"`, `"Physics"`,
`"Project"`). Reuse an existing tag string rather than inventing a near-duplicate.

Format strings go through `std::format` (spdlog is built with `SPDLOG_USE_STD_FORMAT`), so
`{0}`/`{}` placeholders — never `printf` style.

### Asserts

`Core/Source/Lux/Core/Assert.h`.

| Macro | Compiled in | Use for |
|---|---|---|
| `LUX_CORE_ASSERT(cond, ...)` | Debug only (`LUX_ENABLE_ASSERTS`) | Internal invariants; free in Release/Dist |
| `LUX_CORE_VERIFY(cond, ...)` | **All configs** (`LUX_ENABLE_VERIFY` is unconditional) | Invariants that must hold in shipped builds |
| `LUX_ASSERT` / `LUX_VERIFY` | same, Client logger | Client/editor-side code |

Both break into the debugger (`LUX_DEBUG_BREAK`) rather than throwing. There is no soft
"log-and-continue" assert — if you want that, log an error and handle the case explicitly.

### Profiling

`Core/Source/Lux/Debug/Profiler.h` wraps Tracy. `LUX_ENABLE_PROFILING` is `(!LUX_DIST &&
TRACY_ENABLE)` — off in Dist, and off entirely when projects were generated with `--no-tracy`.

- `LUX_PROFILE_FUNCTION_AUTO` — zone named from the source location. The default for broad coverage.
- `LUX_PROFILE_FUNCTION("Name")` / `LUX_PROFILE_SCOPE("Name")` — explicitly named zone.
- `LUX_PROFILE_FUNCTION_COLOR("Name", 0x8CCBFF)` — named + colored.
- `LUX_PROFILE_MARK_FRAME` — frame boundary. `LUX_PROFILE_THREAD("name")` — name a thread.

- `LUX_PROFILE_SCOPE_NOSTACK("Name")` gives a frequent batch a static zone without a stack walk.
- `LUX_PROFILE_PHASES();` declares one local tracker. Each `LUX_PROFILE_PHASE("Name");`
  replaces its previous zone. Switch at the same nesting depth after child scopes have closed.
  Use `LUX_PROFILE_PHASE_END();` to stop before the tracker leaves scope.
- `LUX_PROFILE_PLOT("Name", value)` records a numeric counter. Use a static name and sample
  existing data outside real-time callbacks.
- `LUX_PROFILE_RENDER_BATCH("Replay::Name")` in `Renderer.h` starts a command group at the
  current submission position. Its CPU timing is recorded during replay (see `Threading.md`).

All macros compile to nothing when profiling is off, so they are safe to leave in hot paths. ~570
call sites exist; match the surrounding density rather than instrumenting every new function.

---

## Helper reuse — look here before writing a utility

`WordHasher64` in `Lux/Core/Hash.h` hashes byte ranges in native word order. It mixes the length
of each `Add`, so keep the call boundaries and input layout stable for persisted cache keys.

If an existing helper *almost* does what you need, **extend the helper** in its home namespace
rather than writing a one-off at the call site. A near-miss utility is a signal to grow it, not to
route around it.

### Running a program — `Lux::Process`

`Core/Source/Lux/Utilities/Process.h`. To run a tool and read its output, use `Process::Run` with an argument array (no shell, no
quoting, no console window) from a worker thread; never `std::system`. `ScriptBuilder::Build` is the model: it turns the lines
into `BuildDiagnostic`s with `ParseCompilerDiagnostic`. `FindSourceLocation` finds a `file:line` in any text.

### Asset references in saved files — `Lux::AssetReference`

`Core/Source/Lux/Asset/AssetReference.h`. A serializer that writes an asset reference calls
`AssetReference::WriteValue` and reads it with `ReadValue`; never write `AssetHandle` as a bare number
or read it with `as<uint64_t>`. Files store Assets-relative paths (see Architecture §2.8). Only a file
save opens a `PathModeScope`; anything the player or an undo diff reads must stay numeric.

`Core/Source/Lux/Asset/AssetUsage.h` answers who uses an asset (`FindReferencingFiles`) and rewrites
saved paths after a move (`RewriteReferencingFiles`). Anything that moves an asset file calls the latter.

### Files and directories — `Lux::FileSystem`

`Core/Source/Lux/Utilities/FileSystem.h`. Do not reach for `std::filesystem` directly until you have
checked for a wrapper.

Queries: `Exists`, `IsDirectory`, `IsNewer`, `GetLastWriteTime`, `GetUniqueFileName`,
`GetWorkingDirectory`, `GetPersistentStoragePath`.
Mutations: `CreateDirectory`, `DeleteFile`, `MoveFile`, `CopyFile`, `Move`, `Copy`, `Rename`,
`RenameFilename`, `WriteBytes`, `ReplaceFileAtomically` (atomically replace a destination with a completed
same-volume temporary file; implemented on Windows and Linux, reports failure).
`WriteFileAtomically` writes a complete text snapshot through a same-volume `<path>.tmp` file.
`TryLockFile` returns an owning OS file lock or an empty scope when unavailable; hold it across
revision checks and writes when coordinating editor processes.
Reads: `ReadBytes`, `TryOpenFile`, `TryOpenFileAndWait`.
Shell/OS: `ShowFileInExplorer`, `OpenDirectoryInExplorer`, `OpenExternally`,
`{Has,Get,Set}EnvironmentVariable`.
Dialogs: `OpenFileDialog`, `OpenFolderDialog`, `SaveFileDialog` (also `Utilities/FileDialogs.h`).

Note the `#undef CreateDirectory / DeleteFile / MoveFile / CopyFile` block at the top of the header —
that is deliberate (Windows headers macro-define those names). Don't "clean it up".

`std::filesystem::relative` and `weakly_canonical` ask the file system about every component (about 0.1 ms
per path on Windows). For a path built under a root you already hold (a directory iteration under the
asset directory), use `lexically_relative` and, for registry lookups, `AssetRegistry::PathKey` with
`GetAssetHandleFromPathKey`. The Content Browser's refresh scanned 900 files with `relative` and cost
70-150 ms per registry change; it costs about 12 ms now.

### Optional shared libraries — `Lux::SharedLibrary`

`Core/Source/Lux/Core/SharedLibrary.h` (`Load`, `GetSymbol`, `Unload`; per-platform in
`Core/Platform/<OS>/<OS>SharedLibrary.cpp`). Use it for a vendored library the engine must run
without: load it at runtime, type the entry points with `decltype(&SdkFunction)` from the SDK's
own declarations, and never link its import library. `Platform/Vulkan/Debug/Aftermath.cpp` is the
example.

### Strings — `Lux::Utils` / `Lux::Utils::String`

`Core/Source/Lux/Utilities/StringUtils.h`: `ToLowerCopy`, `ToUpperCopy`, `SubStr`, `TrimWhitespace`,
`RemoveWhitespace`, `GetCurrentTimeString`, `GetExtension`, `RemoveExtension`, `SplitAtUpperCase`,
`BytesToString`, `DurationToString`, `ReadFileAndSkipBOM`, `AddSuffixToMakeUnique`,
`CreateUserFriendlyTypeName`, `TemplateToParenthesis`.

`BytesToString` and `DurationToString` in particular are re-implemented ad hoc a lot — use them.
`Utils::PathToUTF8(path)` returns UTF-8 with portable separators for UI labels and portable path
text; avoid `path.string()` for ImGui filenames on Windows. It changes presentation, not file ownership.

### ImGui — `Lux::ImGuiEx`

`Core/Source/Lux/ImGui/`. RAII scopes live in **`ImGuiUtilities.h`** (not `ImGuiEx.h`, despite the
namespace being shared): `ScopedStyle`, `ScopedColour`, `ScopedFont`, `ScopedID`, `ScopedColourStack`,
`ScopedStyleStack`, `ScopedItemFlags`, `ScopedDisable`.

Use those instead of paired `ImGui::Push*` / `Pop*` — an early `return` between a push and its pop is
a corrupted style stack, and the scopes make that unrepresentable.

The editor is dense. Take spacing from the theme instead of adding `ShiftCursor`, `Spacing` or a
separator per row, and give a toolbar one row. A side panel must work at 17 font heights wide (272 px)
on a 1366x768 screen. A property's help text goes in its label's tooltip. Floating panels take their first
size from `SetNextPanelSize` (`PanelControls.h`), which keeps them inside a small screen.
Widgets and layout helpers are in `ImGuiEx.h` / `ImGuiWidgets.h` (property rows, message boxes,
collapsing headers, `ShiftCursor`, `HelpMarker`, `Draw::Underline`, …); fonts in `ImGuiFonts.h`.
`ScopedDisable` and the `ImGuiEx::BeginDisabled`/`EndDisabled` pair follow ImGui's balanced
contract even when `disabled` is false. Every begin owns one end; it must never consume an
outer window's or caller's disabled scope.
Markdown text (headings, lists, tables, code blocks with Copy, links) renders with
`ImGuiEx::RenderMarkdown` (`ImGuiMarkdown.h`), and a help icon that opens a manual page is
`ImGuiEx::DocsButton` (`Editor/EditorDocs.h`).
New reusable widgets go into `ImGuiEx`, not inline in a panel.
`PanelControls.h` provides `PanelActionBar`, `PanelEmptyState` and `PanelMessage`. Actions are
caller-owned descriptors with stable integer IDs, labels, optional icons/shortcuts, enabled/selected
state and primary/menu-only hints. The action bar returns an ID; it owns no callbacks or documents.
It measures current font/style metrics, retains primary actions first, compacts them to icons when
needed and exposes hidden actions behind the `…` button. `IconOnly` is for icons people already know
(the label becomes the tooltip), and `fit` ends the bar at its last action so a search field can share
the row. Use a stable child ID per bar; callers handle commands
and keyboard shortcuts. Empty/message text wraps to the available width. These controls run on main.
`PanelListItem` renders literal bounded selectable text with a stable caller ID. Clipped labels,
or an optional complete tooltip, are available as wrapped hover text; the helper owns no selection.
`PanelSplitWidths` computes two regions from caller-owned proportions and font-based minimums;
`PanelSplitHandle` adjusts that proportion by dragging or keyboard activation and Left/Right. When both minimums
cannot fit, callers supply an alternate view without overwriting the preferred fraction. Material
Preview and graph Details use this contract; presentation state stays with their panel owner.
`DiagnosticPlot.h` provides `TimingHistory` (a bounded 240-sample ring), `TimingPlotState`,
`TimingPlotControls` and `DrawTimingPlot`. Owners record existing published CPU/GPU milliseconds on
main while visible; the helper creates no telemetry or renderer resources. GPU <= 0/nonfinite is
missing data, represented as a gap. CPU is `Theme::chartCPU` and GPU is `Theme::chartGPU`. Pass the actual
CPU source in the caption. Pause stops recording; inspection disables live-follow before ImPlot's
axis locking, and Fit resets the retained range. Keep audio/curve units and ownership separate.
`ImGuiEx::DragScalar` honors keyboard activation with `ImGuiActivateFlags_PreferInput` as well
as Ctrl-click/double-click to enter numeric text. Numeric properties with an explicit `defaultValue`
opt into **double-click reset**; Ctrl-click still enters numeric text. `NumericControlMenu` supplies
right-click Reset / Copy / Paste, rejects non-finite clipboard input, and clamps pasted/reset values
to the supplied bounds. Pass real authored defaults, never the current value. Consume its returned
edit through the owning panel's existing undo path. Float/uint32 properties and float sliders expose
an optional default; existing callers retain their text-entry gestures when no default is provided.
Text can bypass drag bounds unless AlwaysClamp is used; authored settings panels must clamp or
reject edited values before marking data dirty.
`BeginPropertyGrid(columns, labelWidth, maxControlWidth)` can keep labels fixed and cap controls;
zero widths preserve the existing layout. `GetPropertyItemWidth` reads the current grid's cap, and
`EndPropertyGrid` restores the outer grid's setting. Full-width graphs remain outside the grid.
`PropertyLabel(label, helpText)` bounds text to its current column, reserves space for optional
Help and exposes clipped labels on hover. Property overloads share it; labels are literal text.
`BoundedCollapsingHeader` keeps the normal header ID/state and arrow interaction while clipping
long titles to the available width; clipped titles have wrapped hover text.
`Widgets::EditVec3` stacks its axis controls when the supplied region cannot fit three usable
inputs. It keeps the existing axis-reset, mixed-value and typed-edit behavior; never pass a
negative field width to ImGui as a substitute for a compact layout.
`ImGuiEx::PropertyEntityReference` provides a scene entity picker with search, clear, hierarchy
drag/drop, and scene snapshot undo. Pass the current scene and a UUID field; it validates dropped
entities against that scene.
`ImGuiEx::ClosePopupByID(id)` closes that popup and its children on main, without an active
window scope; use it for owned popup teardown in panel `OnClose`/context changes. A missing or
zero ID returns false normally. It does not dismiss unrelated popup stacks.

For display scaling, `ImGuiScaling.h` supplies `DpiStyle` (metrics recomputed from an unscaled
baseline) and `ScopedWindowScale` (per-panel detached-window metrics, restored exactly). Fonts
are registered at logical sizes and ImGui 1.92 dynamically bakes at viewport DPI; do not bake a
startup DPI multiplier into the base size and then apply DPI again. On Wayland (and macOS) window
coordinates are logical and `DisplayFramebufferScale` carries the output scale, so the vendored GLFW backend
(`ImGui_ImplGlfw_GetContentScaleForWindow/Monitor`) returns 1.0 there; reporting the content scale would double
fonts and viewport sizes. `ImGuiRenderer` must not pre-scale clip rects (`ScaleClipRects`) because the draw loop and
`DrawGlassBackdrop` already apply `FramebufferScale`. GLFW reports 1.0 until the window enters an output, then flips. Explicit `PushFont` sizes
are logical; direct draw-list font sizes and fixed geometry use the current style `_MainScale`.

### ImGui correctness — close every scope, give every widget a unique ID

Every ImGui change is checked against the three lists below before it is called done. A missing
`End`/`Pop` corrupts the stacks for everything drawn after it, and a duplicate ID makes two widgets
share hover/active/open state — clicking one toggles the other. Both usually *look* fine until a
specific state is reached, so they are verified by reading, not by glancing at the panel.

**1. Every scope is closed, on every path** (vendored ImGui is 1.92 — contracts from `imgui.h`):

| Open | Close | Rule |
|---|---|---|
| `Begin` / `BeginChild` | `End` / `EndChild` | **Always**, whatever the return value |
| `BeginGroup`, `BeginDisabled`, and every push: `PushID`, `PushStyleColor`, `PushStyleVar`, `PushFont`, `PushItemWidth`, `PushTextWrapPos`, `PushClipRect`, `Indent` | matching `End*` / `Pop*` / `Unindent` | **Always**, with matching counts (`PopStyleColor(n)` / `PopStyleVar(n)`) |
| `BeginMenuBar`, `BeginMainMenuBar`, `BeginMenu`, `BeginPopup*`, `BeginTable`, `BeginTabBar`, `BeginTabItem`, `BeginCombo`, `BeginListBox`, `BeginTooltip` / `BeginItemTooltip`, `BeginDragDropSource` / `Target` | matching `End*` | **Only if it returned true** |
| `TreeNode*`, `ImGuiEx::PropertyGridHeader`, `ImGuiEx::TreeNodeWithIcon` | `ImGui::TreePop()` | Only if it returned true (and not `ImGuiTreeNodeFlags_NoTreePushOnOpen`). `CollapsingHeader` needs no pop |

- Check every early `return`, `continue`, and `break` between an open and its close. Prefer the RAII
  scopes (`ScopedID`, `ScopedStyle`, `ScopedColour`, `ScopedFont`, `ScopedDisable`, …) so an early
  exit cannot leak a push.
- A loop that opens per item closes per item, inside the loop.
- `ImGuiEx::PushID()` / `PopID()` pair the same way as `ImGui::PushID` / `PopID`. Scopes opened one after
  another at the same level are numbered 0, 1, 2… within the frame, so consecutive property grids differ.

**2. Every ID in a scope is unique.** An ID is the hash of the label combined with the ID stack
(window → `PushID` scopes → tree nodes, tables, tab bars).

- Two widgets with the **same label in the same ID scope are the same widget.** Two `Button("Reset")`
  in one window, two icon buttons using the same `LUX_ICON_*` glyph, or two empty labels (`""`,
  `"##"`) all collide. Give each a suffix: `"Reset##Shadows"`, `LUX_ICON_TRASH "##remove_light"`.
- The text after `##` is hidden but **is** part of the ID; `###` makes **only** the text after it
  the ID. So a toggle that shows `On` / `Off` should use a stable ID —
  `std::format("{}###shadow_toggle", enabled ? "On" : "Off")` — and two *different* toggles must
  not share the part after `###`.
- Anything drawn in a loop is wrapped in `ImGui::PushID` / `ScopedID` keyed by a **stable identity**
  (entity UUID, asset handle, object pointer), not the loop index when the list can reorder or
  filter.
- String IDs that must match each other are checked as a pair: `OpenPopup` / `BeginPopup*`, a
  window title and its `DockBuilderDockWindow` name, the panel name used in `s_AdvancedPanels`.
  Window titles are global IDs — two panels with the same title merge into one window.
- `ImGuiEx::GenerateID()` / `GenerateLabelID()` number widgets by call order since the last
  `ImGuiEx::PushID()` and return a shared buffer. Use the result immediately, and use an explicit
  `##name` for a stateful widget that follows conditionally drawn ones — otherwise its ID shifts when
  the condition changes.

**3. Verify it running.** Open the panel in the editor and drive **every** state the change added —
each branch, toggle value, empty and non-empty list, open popup, Play mode. ImGui 1.92 highlights ID
conflicts and shows an error popup (`io.ConfigDebugHighlightIdConflicts`, on by default); a missing
`End`/`Pop` asserts in Debug. Do not add `ImGuiItemFlags_AllowDuplicateId` or turn those checks off
to quiet a report — fix the ID.

ImGui is main-thread only: never call it inside a `Renderer::Submit` lambda (`Threading.md`).

### Colours — `Colors::Theme`

`Core/Source/Lux/ImGui/Colors.h`. Never hardcode `IM_COL32(...)` / `ImVec4(...)` for theme colours.
Use the named constants (`Theme::accent`, `Theme::background`, `Theme::titlebar`, `Theme::text`,
`Theme::textError`, `Theme::selection`, `Theme::groupHeader`, `Theme::muted`, …). The theme is
`constexpr` so a new colour means adding a constant, not a literal at the call site.

`Colors::Brand` (same header) holds the brand sheet's tokens (`ground`, `line`, `ink`, `inkMuted`,
`lux`), which `Theme` is built on. Only brand surfaces (the Lux mark, the startup splash, the welcome
banner) use them directly; editor UI stays on `Theme`. Meaning is fixed: `accent` = selection, focus,
primary action; `signal` = running/live/succeeded; `textWarning` / `textError` for problems; `muted` is
a line colour, too dark for text. `Fonts::PushFont(name)` is safe in a context with its own font atlas
(self-tests); `Fonts::Get` is not. Draw the mark and the dot texture with `ImGuiEx::Draw::LuxMark` / `Draw::DotGrid`
(`ImGuiUtilities.h`) rather than re-deriving their geometry.

### Assets and project — `AssetManager`, `Project`

`AssetManager::` (`Asset/AssetManager.h`) is the **only** entry point to assets from outside the
asset module. Do not call `EditorAssetManager` / `RuntimeAssetManager` directly from renderer, scene,
script, or editor code — that is what breaks runtime builds.

`Project::GetActive()`, `GetActiveProjectDirectory()`, `GetActiveAssetDirectory()`,
`GetActiveCacheDirectory()`, `GetActiveScriptModuleFilePath()`, `GetAssetManager()`. Don't parse
`.luxproj` yourself when an accessor exists.

### Serialization

`Utilities/SerializationMacros.h` (`LUX_SERIALIZE_PROPERTY`) and the YAML helpers used by
`SceneSerializer` / `ProjectSerializer` / `MaterialSerializer`. New YAML code uses
**`Lux::Yaml`** (`Serialization/Yaml.h`, over rapidyaml): `Load`/`LoadFile` → `Node`, `Writer`,
and the `Convert<T>` conversions (glm, `UUID`, lenient bools, shortest floats) — never rapidyaml
directly. An 8-bit value (`uint8_t`) must be cast before writing (the `Writer` rejects it).
`tests/yaml/run.py` checks that every tracked YAML asset still reads to its recorded values; run it
after touching `Lux::Yaml`. Missing keys must deserialize to the struct default — never hard-fail a load on an absent optional field.
The writer explicitly double-quotes multiline strings so indented text, embedded YAML and ImGui
ini snapshots retain exact whitespace; rapidyaml's automatic single-quoted style cannot represent
every indented multiline scalar.

---

## Code organisation

### Platform divergence: separate translation units, not scattered `#ifdef`

Platform-specific implementations live in `Core/Platform/Windows/` and `Core/Platform/Linux/`
(`WindowsFileSystem.cpp` / `LinuxFileSystem.cpp`, `WindowsThread.cpp` / `LinuxThread.cpp`,
`WindowsRenderThread.cpp` / `LinuxRenderThread.cpp`), selected by
`Core/premake5.lua`'s `"Platform/" .. firstToUpper(os.target()) .. "/**.cpp"` glob.

Add a platform implementation by adding the file to both platform folders — not by threading
`#ifdef LUX_PLATFORM_WINDOWS` through shared code. Reserve `#ifdef` for a guarded include or a
one-line constant.

### The DX11/DX12 folders are intentional

`Source/Lux/Platform/DX11/` and `DX12/` are `removefiles`'d in `Core/premake5.lua` and their
`LUX_HAS_DX11` / `LUX_HAS_DX12` branches look dead. They are reserved scaffolding for a future
backend, which would come through NRI's D3D11/D3D12 support; the reserved `RHIDevice` branches and
guarded D3D includes are in `Renderer/RHI/RHIDevice.h`. **Do not sweep them as dead code.**

### Audio library types stay in Audio/Native

Engine and editor code talks to `AudioEngine`, `AudioEventInstance` and the other `Audio/` headers,
which name no audio-library type. Only `Core/Source/Lux/Audio/Native/` (and `tests/audio/native`)
include `Native/NativeInternal.h` or miniaudio. Native code includes miniaudio through `Native/Miniaudio.h`, never `<miniaudio.h>`
directly: the wrapper sets `MA_ENGINE_MAX_LISTENERS`, which changes miniaudio's struct sizes. A
feature that needs a new audio query gets an `AudioEngine` operation implemented in `Audio/Native/`,
the way `GetEventParameter` is, rather than editor code reaching miniaudio.

### Renderer vocabulary lives in `Renderer/RHI/RHITypes.h`

Name `ShaderStage`, `TextureDimension`, `TextureSubresourceRange`, `GPUQueue`, `ResourceState` and
`DrawIndexedIndirectCommand` from that header. Don't name backend types (`nri::*`, `Vk*`) outside
renderer implementation files. Note that `TextureSubresourceRange{}` covers every mip and layer.

GPU textures and buffers are created as `NRITexture::Create(RHITextureDesc)` /
`NRIBuffer::Create(RHIBufferDesc)` (`RHI/RHIResources.h`; image formats through
`Utils::NRIFormat`), and CPU-visible buffers (`CPUAccess::Write`/`Read`) are written through
`NRIBuffer::Map`/`Unmap`. Keep the owner as a member; its destructor frees through
the GPU deletion queue (`Rendering.md § NRI device`).

NRI descriptor sets come from a `DescriptorSetGroup` (`RHI/DescriptorSetGroup.h`), which holds one
set per frame in flight. Fill it once while building it, and replace the whole group when its
inputs change, never `Write` into a group a frame in flight may read. Shaders sample through
separate `texture*` and `sampler` bindings; combined `sampler2D` uniforms are rejected.

Record copies and clears with NRI between `RenderCommandBuffer::RT_BeginNRITransfer()` and
`RT_EndNRISegment()`, after their `RT_Require*`: the transfer closes an open NRI rendering scope and
commits the barriers. Write GPU-only buffers with `RT_WriteBuffer`, and record a resource's initial
data through `Renderer::RecordResourceUpload`'s `UploadContext`; never allocate staging memory by
hand (`StagingStream` recycles it after the GPU is done). Clear a storage image with
`Renderer::ClearImage` and a `StorageImageClear` built next to the image's other views, not with a
raw clear. Read textures back with `ReadbackTexture` (`Renderer/TextureReadback.h`). Submit only
through `RenderCommandBuffer::RT_Submit` (or `RHIQueueTimeline::Submit`). Pass the swapchain to
`RenderCommandBuffer::RT_Submit` when the command buffer draws to its back buffer so it can order
the work after acquiring the image.

### Configuration macros

`LUX_PLATFORM_WINDOWS` / `LUX_PLATFORM_LINUX`, `LUX_DEBUG` / `LUX_RELEASE` / `LUX_DIST`,
`LUX_TRACK_MEMORY` (Debug + Release), `LUX_HAS_VULKAN` (always), `LUX_ENABLE_DISCORD` (only with
`--discord`), `LUX_DISABLE_AFTERMATH` (only with `--no-aftermath`), `TRACY_ENABLE` (unless
`--no-tracy`).

### Prefer a static library when code can stand alone

`Core` is a `StaticLib`; `Editor` and `Lux-Runtime` are the consumers. `Core` must stay usable
without the editor — engine code never includes `Editor/Source/**`. Editor-facing base classes that
the engine genuinely owns (`EditorPanel`, `PanelManager`, `EditorCamera`, `SelectionManager`) live in
`Core/Source/Lux/Editor/`; the editor *application* and its panels live in `Editor/Source/`.

---

## Adding to this doc

When you find a helper that exists but isn't listed, a convention enforced by review but unwritten,
or two places in the tree that contradict each other — add the entry (and, for contradictions, the
resolution). Keep entries terse and link to the canonical header rather than enumerating every
function; function lists drift, headers don't.

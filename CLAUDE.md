# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Overview

LuxEngine is a C++20, Vulkan-only 3D game engine and editor. It is a solo project. The codebase compiles as a static library (`Core`), a C# scripting assembly (`ScriptCore`), an editor application (`Editor`), and a standalone runtime player (`Lux-Runtime`). Everything lives in the `Lux` C++ namespace. The active development branch for Linux support is `feature/linux`.

---

## Shared Context — read before substantive work

Detailed, source-grounded guidance lives in `.claude/docs/`. This file is the index; those are the
authority for their subject.

| Doc | Read before |
|---|---|
| `.claude/docs/Conventions.md` | writing or reviewing any C++ — style, and which helper already exists |
| `.claude/docs/Threading.md` | touching threads, `Renderer::Submit`, the JobSystem, asset loading, or events |
| `.claude/docs/Rendering.md` | anything in `Renderer/`, `Platform/Vulkan/`, or `Editor/Resources/Shaders/` |
| `.claude/docs/Building.md` | adding/removing files, changing premake, or diagnosing a build failure |
| `.claude/docs/Architecture-LuxEngine.md` | changing a system boundary, interface, ownership rule, or integration point |

The three facts most often gotten wrong by assuming this engine behaves like other Hazel-derived
codebases:

- **Shaders are GLSL-first**, not HLSL-only (`Editor/Resources/Shaders/*.glsl`).
- **The editor runs a real render thread by default on Windows** (single-threaded on Linux) — main
  and render are *not* the same thread.
- **Premake does not regenerate itself.** Adding a source file requires
  `scripts\Win-GenProjects.bat`, or you get an unresolved-external link error.

---

## Product Principle — Self-Contained, Small, Refined

People make games **inside** LuxEngine. They should not have to install a pile of other software for
an editor feature to work. Every feature is judged against this:

- **Built in first.** Implement it in the engine, or compile in a small vendored library with a
  permissive license (MIT / BSD / zlib / Apache-2.0) through `Dependencies.lua`.
- **Reuse what is already required.** The editor already depends on the .NET SDK (script builds),
  the bundled shader compiler (shaderc/glslang), and the vendored miniaudio. Building on those adds
  nothing for the user to install.
- **No new mandatory installs for game makers.** No required language servers, external IDEs,
  Node/Python runtimes, package managers, or online services. If an external tool is genuinely
  unavoidable, it is optional, auto-detected, degrades gracefully when missing, and the choice is
  put to the user before it is planned.
- **Small and refined over broad.** Prefer one well-made feature to several half-finished ones.
  Weigh binary size, startup time, and memory like any other cost, and say what a new dependency
  adds.

This applies to people *using* the editor. Tools needed only to build the engine from source
(Visual Studio, premake, the Vulkan SDK) are covered by `.claude/docs/Building.md`.

---

## Coding Workflow Skills

Two skills bracket a substantive coding session:

- **`/dev`** — preflight. Invoke once at the start to prime conventions, the threading model,
  renderer invariants, and the architecture index, so subsequent code respects them from the first
  line. `/dev <task>` primes and immediately executes.
- **`/cr`** — postflight. Invoke before committing to scan working-tree changes, auto-apply
  must-fix and should-fix issues, and report consider-tier nits. **Local only** — it does not
  commit, push, or open PRs.

**`/send-pr`** is the PR-time gate: same rule list, plus build verification, then it creates the PR.

**`/bug-reporting`** files a GitHub bug issue — source-verified root cause, duplicate check, proposed fix, repo bug template. It reports; it does not fix.

Three task skills sit around that loop:

- **`/plan-le`** — before multi-file or multi-session work. Produces a source-grounded, phased plan
  (pinned goal card, verified ledger, compacted web research on prior art, user decisions,
  engine-fit analysis, independently verifiable phases). Plans only; implementation then goes phase
  by phase through `/dev`.
- **`/profile`** — performance investigation. Rules out the presentation ceiling, decides CPU- vs
  GPU-bound, captures Tracy/RenderDoc, and reports before/after numbers on a fixed protocol.
- **`/shader-debug`** — shader triage: compile errors, edits with no effect (cache fallback, manual
  reload), black/garbage output, binding collisions, startup crashes, device-lost.

The shared rule list lives in `.claude/skills/send-pr/SKILL.md` and is used by `/dev`, `/cr` and `/send-pr`.

Two more skills cover feature work and questions:

- **`/new-feature`** — starting a roadmap feature. Reads the board item's sub-issues and makes each one a checkpoint (no "phases"), opens the branch and a draft PR whose body is the sub-issue checklist, and ticks one box per built, verified, pushed feature.
- **`/knowledge`** — any question about how the engine, editor, or runtime works. Queries the graphify graph first, then confirms in source and `.claude/docs/`.

**Spec Kit** (`specify` CLI, Claude integration, bash scripts) is also set up, as an alternative to
`/plan-le` for spec-driven features: `/speckit-specify` → `/speckit-clarify` → `/speckit-plan` →
`/speckit-tasks` → `/speckit-implement`. Its constitution, `.specify/memory/constitution.md`, sums
up this file and `.claude/docs/` and ranks below them. Feature specs land in `specs/NNN-name/` and
are point-in-time records, like `docs/*_PLAN.md`. The `speckit-*` skills are generated: refresh
them with `specify integration upgrade`, don't hand-edit them.

For documentation-only changes, commit and push directly to `dev`.

### Roadmap checkpoint completion

When you check off a verified, pushed sub-issue in a pull request, find the matching issue by number
on the [LuxEngine Project Roadmap](https://github.com/orgs/starbounded-dev/projects/3) and set its
**Status** to **Done** as part of the same checkpoint. If the issue has no card, add it to the board
first. Verify the updated status. Close the issue through the repository's normal PR merge workflow.

---

## README

Every pull request re-reads `README.md` against its diff and fixes what the change makes wrong, in
the same PR, without being asked: the "What works today" table, "Platforms", the SDK versions,
"Repository layout" and "Roadmap". Keep it short and in plain words: one line per feature, details
go to `docs/Editor/`. `python3 tools/check_readme.py` verifies versions, license and links, and the
"PR checklist" job runs it.

---

## Architecture Doc Maintenance

When implementation work changes an interface, adds an integration point, or modifies a dependency
between systems, you MUST update `.claude/docs/Architecture-LuxEngine.md` in the same change. It is
the single source of truth — there is no duplicate copy under `docs/`.

The same rule applies to the other shared docs when a change invalidates them: a new threading
primitive updates `Threading.md`, a new renderer invariant updates `Rendering.md`, a new build
toggle updates `Building.md`, a new canonical helper updates `Conventions.md`.

A stale architecture doc is worse than none, because it gets trusted.

**Planning documents:** plans and baselines in `docs/` (`*_PLAN.md`, `RENDERER_PERF_BASELINE.md`) are
point-in-time records, not current architecture. Do not treat them as authoritative, and do not update
them to match code changes. `docs/Editor/` is different: it documents the current editor, so keep it up
to date.

---

## Codex Compatibility

`AGENTS.md` is the Codex entry point. Codex-native skill adapters live under `.agents/skills/`,
while the complete shared workflows remain under `.claude/skills/` as the single source of truth.

When adding, renaming, or removing a skill under `.claude/skills/`, update the matching
`.agents/skills/<name>/SKILL.md` adapter in the same change. Keep Codex-specific content limited to
discovery metadata and tool/invocation translation, so the workflow itself does not fork.

---

## Build System

Premake5 is used to generate build files. Only the Windows binary is committed
(`vendor/bin/premake5.exe`); any file named `premake5` is gitignored, so a clean checkout has no
Linux binary. `scripts/Linux-Build.sh` downloads a pinned, checksum-verified build into
`vendor/bin/premake5` on first run — prefer that script over invoking premake directly.

**Generate Makefiles by hand (Linux, once the script has fetched premake):**
```bash
vendor/bin/premake5 gmake2 --cc=clang
```

**Premake options:**
- `--no-tracy` — exclude Tracy profiler (useful to reduce link times)
- `--no-aftermath` — exclude Nvidia Aftermath GPU crash tracker
- `--discord` — enable Discord Social SDK integration (requires `Core/vendor/discord_social_sdk/`)

**Build configs:** `debug`, `debug-as` (AddressSanitizer), `release`, `dist`

**Build everything (debug):**
```bash
make config=debug
```

**Build a single project:**
```bash
make config=debug Editor
make config=debug Core
make config=debug Lux-Runtime
```

**Convenience group targets:**
```bash
make config=debug Dependencies   # all third-party libs
make config=debug Core           # Core + ScriptCore
make config=debug Tools          # Editor
make config=debug Runtime        # Lux-Runtime
```

**Clean:**
```bash
make clean
```

**ScriptCore** (the C# assembly) is also built via dotnet independently. The Coral post-build step copies `Coral.Managed.dll` into `Editor/DotNet/` automatically after a Core build.

**Binaries** land in `bin/<config>-<os>-x86_64/<project>/`.

---

## Project Structure

```
Core/
  Source/Lux/          # Engine C++ source, organized by subsystem
  Platform/
    Linux/             # Linux-specific: FileSystem, RenderThread, Thread
    Windows/           # Windows-specific counterparts
  Source/Lux/Platform/Vulkan/   # Vulkan device bring-up, Tracy GPU context, shader compiler, Aftermath
  Source/lpch.h        # Precompiled header (include via lpch.h)
  vendor/              # All vendored C++ dependencies
ScriptCore/
  Source/Lux/          # C# scripting API (net10.0)
  ScriptCore.csproj
Editor/
  Source/              # Editor application (ImGui panels, EditorLayer)
Lux-Runtime/           # Standalone runtime player
Dependencies.lua       # Centralized dependency table (libs + include dirs)
premake5.lua           # Workspace definition
```

---

## Architecture

### Smart Pointers
- `Ref<T>` — intrusive reference-counted pointer. Engine objects (meshes, textures, shaders, scenes, etc.) almost universally use `Ref<T>`. Classes must inherit `RefCounted`. Use `Ref<T>::Create(...)`.
- `Scope<T>` — alias for `std::unique_ptr<T>`, used for non-shared ownership.

### ECS (Scene / Entity)
- `Scene` owns an `entt::registry`. `Entity` wraps an `entt::entity` + a `Scene*`.
- All component types are defined in `Core/Source/Lux/Scene/Components.h`.
- Scene serialization is YAML-based via `SceneSerializer`.
- Prefabs (`Prefab`) are serialized sub-hierarchies.

### Renderer
- `SceneRenderer` is the main high-level renderer. It owns and drives the `RenderGraph`.
- `RenderGraph` manages passes, scratch-resource reuse, and compile caching. Passes are skipped (zero cost) when their feature is off.
- The pipeline is deferred PBR with a G-buffer, clustered (froxel) light culling, and a separate forward pass for transparents.
- Renderer types (`Texture`, `Image`, `Pipeline`, buffers) are concrete classes over NRI objects (NVIDIA NRI, the `Core/vendor/NRI` fork); the shader object is `RHIShader` and the swapchain `RHISwapChain` (`Renderer/RHI/`). `Core/Source/Lux/Platform/Vulkan/` holds only the Vulkan pieces NRI does not provide: `VulkanDevice` (instance, device, queues), `VulkanGPUProfiler` (Tracy), `ShaderCompiler/`, and the Aftermath `Debug/` sources.
- `Renderer2D` provides a 2D batch renderer (quads, circles, lines, MSDF text).
- Shader hot-reload and SPIR-V reflection caching are handled by `VulkanShaderCompiler` / `VulkanShaderCache`.
- On Linux, HLSL shaders are compiled by shelling out to `dxc`. `HlslIncluder.cpp` is excluded from Linux builds.

### Asset Pipeline
- `AssetManager` is a static facade. Internally it delegates to `AssetManagerBase` (virtual interface).
- At runtime there are two concrete implementations: `EditorAssetManager` (editor, loads from source files) and `RuntimeAssetManager` (runtime, loads from binary asset packs).
- Every asset is identified by an `AssetHandle` (a `UUID`). Assets derive from `Asset`.
- Asset types are declared in `AssetTypes.h` and file extension mappings in `AssetExtensions.h`.

### Scripting (C# / Coral)
- `ScriptEngine` manages the .NET 10 runtime via Coral (`Core/vendor/Coral/`).
- `ScriptGlue` registers C++ internal calls that `ScriptCore` calls via `[MethodImpl(MethodImplOptions.InternalCall)]`.
- `ScriptCore` (C# assembly) lives in `ScriptCore/Source/Lux/` and provides the public API to game scripts.
- Built assemblies are deployed to `Editor/Resources/Scripts/`.

### Physics
- **3D**: Jolt Physics via `PhysicsSystem` / `PhysicsScene`. Jolt-specific wrappers in `Core/Source/Lux/Physics/JoltPhysics/`.
- **2D**: Box2D for 2D rigid bodies and colliders.
- Mesh colliders are cooked and cached by `MeshCookingFactory` / `MeshColliderCache`.

### Audio
- Playback via `AudioEngine`, `AudioEventInstance` and `AudioListener`, implemented with the vendored miniaudio (`Audio/Native/`). What plays is editor-authored **Sound** assets (`.lsound`, a node tree of clips and containers), grouped for loading into **Sound Banks** (`.lbank`) that scenes list; the project **mixer** (buses, effects, reverb, snapshots, VCAs) lives in `ProjectAudioSettings::Mixer`. Exported clips are read in place inside `AssetPack.lap` through a miniaudio VFS. Acoustics (occlusion, reverb) come from the built-in Soundwave kernel (`Core/vendor/soundwave/`, driven by `AudioAcoustics` / `SceneAudioAcoustics`), applied per voice through `AudioEventInstance::SetAcoustics`.
- The engine does not use FMOD. Projects that contain FMOD data must still load: FMOD GUIDs, Studio settings and bank manifests are read and reported, never played (background: `specs/002-fmod-replacement`).

### Threading
- Optional dedicated render thread (`RenderThread`, platform-impl in `Core/Platform/<OS>/`).
- Optional simulation thread (`SimulationThread`) — project setting, off by default; fork/join around the game update.
- Job system in `Core/Source/Lux/Core/JobSystem`.

### Profiling
- Tracy macros are wrapped in `Core/Source/Lux/Debug/Profiler.h` as `LUX_PROFILE_*`.
- Enabled by default in all configs except `dist` (or when `--no-tracy` is passed to premake).
- Nvidia Aftermath GPU crash dumps are in `Platform/Vulkan/Debug/` and excluded from `dist` builds.

### Configuration Macros
- `LUX_PLATFORM_WINDOWS` / `LUX_PLATFORM_LINUX`
- `LUX_DEBUG` / `LUX_RELEASE` / `LUX_DIST`
- `LUX_TRACK_MEMORY` (debug + release only)
- `LUX_HAS_VULKAN` (always defined)

### Adding a New Dependency
Edit `Dependencies.lua` — add an entry to the `Dependencies` table. Platform-specific lib names go in `Windows = { ... }` / `Linux = { ... }` sub-tables. The `ProcessDependencies()` / `IncludeDependencies()` helpers iterate it automatically; no manual `links {}` or `includedirs {}` needed in project files.

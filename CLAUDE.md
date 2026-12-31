# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Overview

LuxEngine is a C++20, Vulkan-only 3D game engine and editor. It is a solo project. The codebase compiles as a static library (`Core`), a C# scripting assembly (`ScriptCore`), an editor application (`Editor`), and a standalone runtime player (`Lux-Runtime`). Everything lives in the `Lux` C++ namespace.

---

## Working rules

These apply to every agent, in every session.

- **`dev` is the base.** Branches and pull requests start from and target `dev`. Nothing is merged or
  pushed to `dev` or `master` without the owner's yes, docs-only changes included.
- **Branch names** start with `fix/`, `feature/`, `feat/`, `perf/` or `test/` and never contain
  "claude" or any other tool name.
- **One branch and one worktree per session.** Check the current branch before every commit: the main
  checkout is shared and may hold the owner's uncommitted work, which you leave alone.
- **Commits:** `git add` explicit paths only. No co-author trailer, no "Generated with" footer. Commit
  and push finished work without asking; opening a non-draft PR, merging and tagging need a yes.
- **Verify on Windows.** Linux builds and Linux-only fixes are deferred until the owner says otherwise.
- **Editor and game windows:** one at a time, holding the lock `%TEMP%\lux-gpu-lock`; never on the
  owner's main project; not while the owner is playing a game. Unattended loop runs open windows only
  between 01:00 and 08:00 America/Toronto. If a check needs a window and you can't open one, say it
  was not checked. Never report it as done.
- **Test in proportion.** No long stress or memory loops unless asked.
- **New user-visible features** get a guide in `docs/Editor/` and in the in-editor manual.
- **Answer the owner in English**, even when they write French.

---

## Shared Context: read before substantive work

Detailed, source-grounded guidance lives in `.claude/docs/`. This file is the index; those are the
authority for their subject.

| Doc | Read before |
|---|---|
| `.claude/docs/Conventions.md` | writing or reviewing any C++: style, and which helper already exists |
| `.claude/docs/Threading.md` | touching threads, `Renderer::Submit`, the JobSystem, asset loading, or events |
| `.claude/docs/Rendering.md` | anything in `Renderer/`, `Platform/Vulkan/`, or `Editor/Resources/Shaders/` |
| `.claude/docs/Building.md` | building, adding/removing files, premake options, adding a dependency, or diagnosing a build failure |
| `.claude/docs/Architecture-LuxEngine.md` | changing a system boundary, interface, ownership rule, or integration point |

The facts most often gotten wrong by assuming this engine behaves like other Hazel-derived codebases:

- **Shaders are GLSL-first**, not HLSL-only (`Editor/Resources/Shaders/*.glsl`).
- **The editor runs a real render thread by default on Windows** (single-threaded on Linux): main
  and render are *not* the same thread.
- **Premake does not regenerate itself.** Adding a source file requires
  `scripts\Win-GenProjects.bat`, or you get an unresolved-external link error.
- **`(set, binding)` is a global namespace shared by every shader.** Reusing a slot silently corrupts
  another pass.

Layout: `Core/` (engine static library, vendored code in `Core/vendor/`), `ScriptCore/` (C# API),
`Editor/`, `Lux-Runtime/` (player), `Dependencies.lua` (the only place to add a dependency),
`tests/` (headless suites and `tests/run_local.py`), `tools/`, `docs/`.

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

**`/nightly-loop`** is the unattended improvement loop (find, fix, report) that scheduled tasks run.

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

## Daylight rendering

The opt-in atmospheric sun uses the scene's light packet, including probe and player views.
Keep `Sunlight.h`, `Atmosphere.glslh` and the directional angular diameter consistent. See
`docs/Editor/Surface-lighting.md` and run `python tests/rendering/run_surface_shading.py` after
changing the integration, GGX or tangent frames. Validate directional filters with
`python tests/rendering/run_shadow_shader.py`.

## Architecture Doc Maintenance

When implementation work changes an interface, adds an integration point, or modifies a dependency
between systems, you MUST update `.claude/docs/Architecture-LuxEngine.md` in the same change. It is
the single source of truth — there is no duplicate copy under `docs/`.

The same rule applies to the other shared docs when a change invalidates them: a new threading
primitive updates `Threading.md`, a new renderer invariant updates `Rendering.md`, a new build
toggle updates `Building.md`, a new canonical helper updates `Conventions.md`.

A stale architecture doc is worse than none, because it gets trusted.

This is not optional and not a follow-up: whoever changes the engine updates the files that describe
that part (these docs, and any skill that names what changed) **in the same PR**. Reviewers treat a
missing update as a finding, and `/nightly-loop find` checks for stale statements.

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

### Visibility MSAA checks

Keep the main and multisampled depth draws in sync. See .claude/docs/Rendering.md and run the guarded Debug Play test with --msaa 2 and --msaa 4 after coverage changes. Old projects default to single sampling.

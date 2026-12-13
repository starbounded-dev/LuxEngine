# Session state — 2026-11-21, branch dev

Ponytail mode (full) active. Repo skills `dev`/`cr`/`send-pr`/`new-feature` loaded.
Branch: `dev` (tracks origin/dev, ahead of master; already contains merged PRs #201 particles, #203 project-format, #208 sample-games S1–S4, #211 occlusion+tile-grid).
Machine: native Linux, working dir /home/sheazywi/git/luxengine. GH repo: starbounded-dev/luxengine.

## Tasks (issue tracker + repo docs)
1. #207 S4 — run_samples.py exists (PR #208); must PASS on Windows AND Linux from staged zip layout. Linux half: run it here.
2. #200 G1e — particles in exports: rebuild engine shader pack, Linux Dist export draws particles, one sample scene uses them (PARTICLES_PLAN Phase 6: campfire or dust).
3. M12 (§2.12 C2) — Linux all the way: render thread ON by default (today forced Single on Linux, races Wayland/Vulkan swapchain, NEXT_UP_BACKLOG item 5.5), watchdog on Linux + in Lux-Runtime (C5), every release gate (golden, samples, clean-machine export) run on Linux.
4. #202 C2b — manual Linux feature pass: run scripted gates here, tick boxes in issue comment, file bug per failure, link.

## Key files
- tests/samples/run_samples.py (S4 harness; reuses tests/runtime/run_standalone_export.py as rse)
- Core/Source/Lux/Debug/CrashWatchdog.{h,cpp} (+Protocol.h) — Windows-only today (SEH); LUX_NO_WATCHDOG env in EntryPoint/Application
- scripts/Linux-Build.sh, Linux-Run.sh, Linux-RunRuntime.sh, Stage-LinuxRuntimeLibraries.sh, packaging/linux/build-appimage.sh
- CI: .github/workflows/main.yml (test-linux job), docs/CI_LEDGER.md
- Particles: Core/Source/Lux/Particles/*, Particles.glsl, Editor/Resources/ShaderPack.lsp (rebuild via Editor.exe/Linux editor --build-shader-pack; tests/shaders/check_engine_pack.py)
- Samples: Editor/Samples/CoinRun + PixelHop; generators in tools/samples
- Docs: docs/PARTICLES_PLAN.md Phase 6, docs/SAMPLE_GAMES_PLAN.md, docs/HARDENING_PLAN.md, .claude/docs/* (Conventions, Threading, Rendering, Building, Architecture)

## Rules (dev preflight)
(set,binding) global across shaders — grep corpus first. Editor render thread: Multi default Windows, Single Linux — code must be correct under both. New file ⇒ regen projects. FrameRenderPacket for renderer-visible scene state. ImGui verified by walking every path. /cr before commit; /send-pr for PR; dev never commits.

## Findings (2026-11-21, verified in source)
- M12 parent = issue #48; sub-issue checkpoints: #112 C2 Linux x64 (policy→Multi, AppImage, gates), #113 C5 watchdog port, #202 C2b Linux pass. `new-feature` skill: one sub-issue = one commit/checkpoint, branch off dev, draft PR to dev, tick boxes per verified sub-issue. No co-author/Generated footers.
- Linux default policy: Editor/Source/LuxEditorApp.cpp:~173 `Get("Core.ThreadingPolicy","Single")` under LUX_PLATFORM_LINUX (env LUX_THREADING_POLICY overrides; golden_run --threading uses it). Threading.md rows Windows Multi / Linux Single "race unresolved". RHISwapChain.h already documents race-free threading (Create/OnResize/Destroy on main while render idle; BeginFrame/Present flag NeedsRecreate) → Multi on Linux likely safe; verify with golden --threading Multi X11+Wayland before declaring.
- CrashWatchdog.cpp: `#ifdef LUX_PLATFORM_WINDOWS` full impl; else no-ops. Watchdog/ = separate Lux-Watchdog.exe (premake "system:windows" filter only; Main.cpp 378 lines, DbgHelp dumps). Protocol: shared 1-page mapping named Local\LuxWatchdog-<pid> + crash/dumped events; fields Heartbeat/State/HangDetection/CrashThreadID/ExceptionCode/ExceptionPointers/AppName/Log/Report dirs; HangSeconds=30, DumpWaitMs=60000, ReportsKept=10. EntryPoint.h (player) already calls Start under LUX_CRASH_WATCHDOG → wiring exists, impl is the port.
- Build here: native Linux, GPU+X11 :1 present, 16 cores. Linux-Build.sh ran: submodules+premake+Vulkan SDK OK; FAILED dotnet build — system has dotnet-host 10.0.14 but SDK 9.0 (projects target net10.0). No passwordless sudo.
- gates on Linux needed: tests/samples/run_samples.py (S4), tests/runtime/run_standalone_export.py, tests/editor/run_*.py, tests/rendering/golden_run.py, tests/shaders/check_engine_pack.py; run_local.py = Windows wrapper.

## Next steps (order)
0. Unblock .NET 10 SDK: user runs `! sudo pacman -Sy dotnet-sdk-10.0 dotnet-targeting-pack-10.0 dotnet-runtime-10.0` (host 10.0.14 already installed). Then re-run Linux-Build.sh release && dist.
1. Branch feature/linux-all-the-way off dev; draft PR to dev with checklist #112/#113/#202.
2. #113 code: port CrashWatchdog (Linux mmap shared file / signal handlers / fork+exec Lux-Watchdog) + Watchdog/ Linux impl + premake linux filter + player wiring verify (watchdog exe next to player incl. export zip layout, Windows+Linux).
3. #112 code: LuxEditorApp policy default Multi on Linux (+ Threading.md, comments); AppImage check (packaging/linux/build-appimage.sh for editor+exports).
4. Run gates on Linux; G1e: rebuild shader pack via editor --build-shader-pack, add particles to sample scene (campfire CoinRun), verify exports draw them.
5. /cr before each commit; commit `<ID>: <summary>` per checkpoint, push, tick boxes; /send-pr at end; comment results into #202/#200/#207; bug-reporting skill for failures.

1. Read NEXT_UP_BACKLOG §5.5 (render-thread-on-Linux race) + CrashWatchdog.cpp + render policy site → decide minimal M12 engine edits.
2. Linux build; rebuild shader pack; particles in Linux export; add particle to a sample scene.
3. Run gates on Linux: run_samples.py, run_standalone_export.py, golden_run.py, tests/editor/* selftests.
4. Post results to #202/#200/#207 via gh; file bugs; /cr then /send-pr.

## Decisions so far
- "Last task on GitHub" = #207 (latest OPEN issue; #209/#210 closed) — same list the user gave.
- Do M12 engine work first (render thread + watchdog on Linux), then the gates.

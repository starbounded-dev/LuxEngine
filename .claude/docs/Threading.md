# LuxEngine — Threading & Concurrency Model

Putting code on the wrong thread here produces Vulkan validation errors, torn ECS reads, or a
corrupted render command queue. This doc lists every thread context, what is allowed on it, and how
to move between them.

---

## The single most important fact

**LuxEngine runs a real render thread by default, including in the editor.**

`ApplicationSpecification::CoreThreadingPolicy` defaults to `ThreadingPolicy::MultiThreaded`, and
`Editor/Source/LuxEditorApp.cpp` reads the user setting `Core.ThreadingPolicy` from `App.lsettings`
(in `FileSystem::GetPersistentStoragePath()`) with these defaults:

| Platform | Editor default | Why |
|---|---|---|
| Windows | **`Multi`** | Real `std::thread` render thread |
| Linux | **`Single`** | Render-thread races with Wayland/Vulkan swapchain management are unresolved |

The runtime (`Lux-Runtime`) also defaults to `Multi`, overridable per project.

The environment variable `LUX_THREADING_POLICY` (`Single` / `Multi`) overrides the editor/runtime setting
for one launch and is never saved; `tests/rendering/threading_ab.py` uses it to compare the two.

So on Windows, main and render are **different threads**, and cross-thread reasoning is required.
Do not assume "editor means single-threaded" — that is true of some other Hazel-derived engines and
is **false here**. The user can force `Single` from the Application Settings panel, so correct code
must work under both policies.

`ThreadingPolicy` also gates the `JobSystem`: `Single` initializes it with zero workers, which makes
every `Submit`/`ParallelFor` run inline. This disables the engine JobSystem as well as the render thread. Third-party internal pools,
such as Jolt's and miniaudio's device thread, have their own scheduling and are not controlled by that setting.

Jolt's pool has at most 3 workers (`PhysicsSystem::Init`). Measured on an 8-core, 16-thread CPU, more
workers made steps slower and used more CPU. Don't raise the cap without measuring step time and
process CPU; the simulation result is the same for any count.

---

## Quick reference

| Context | Allowed | Forbidden |
|---|---|---|
| **Main (application) thread** | ImGui, GLFW/OS window + input, scene/ECS mutation, asset registry mutation, filling the render command queue via `Renderer::Submit` | Direct NRI command-buffer recording; long blocking work (file I/O, network, subprocess, asset import) |
| **Render thread** | NRI command buffers, GPU submission, swapchain present, `RT_*` functions, resource release queue | ImGui *building* (see below), ECS access, `Application::Get()` state mutation |
| **JobSystem workers** | Data-parallel compute over disjoint indices (transform/cull fan-out) | ImGui, NRI, ECS mutation, anything order-dependent |
| **Asset worker** (`EditorAssetSystem` / `RuntimeAssetSystem`) | File I/O, decode, import; creating GPU resources *via* `Renderer::Submit` | Touching the asset registry directly; ImGui; direct NRI calls |
| **Jolt's internal pool** | Physics jobs Jolt schedules itself | Anything engine-side |
| **miniaudio device thread** (`--audio-backend=native` only) | Run the node graph: decoded voice data, the spatializer, each voice's `VoiceNode` (reads its two atomics) | ECS, Coral, assets, ImGui, engine locks. Voices are created, released and polled on the main thread (§ Native audio backend) |
| **VR head tracker** (`LuxOpticTracker`, "Head Tracker", only while a `VRSession` exists) | Blocking HID reads (100 ms timeout) and writing the latest pose under its mutex; logging | Everything else: no ECS, assets, ImGui, `Renderer::Submit` or NRI. It runs under **both** policies, because it never touches the engine |
| **spdlog flusher** (`spdlog::flush_every`, started by `Log::Init`) | Flushing the registered loggers once a second, so a custom sink's `flush_()` runs off the logging thread | Anything engine-side |
| **Editor build worker** (`RuntimeExport::RuntimeBuildJob`, "Runtime Build", only while a build runs) | The blocking MSBuild/make/dotnet subprocess for Lux-Runtime and script builds, on paths the main thread resolved in `Start`; file-existence checks; logging | `Project` (including `Project::GetActive()`), ImGui, ECS, assets, `Renderer::Submit`. It is a `Lux::Thread`, not a job, so it runs off the main thread under **both** policies. The main thread collects the result with `Poll()` at the top of `EditorLayer::OnImGuiRender` and resumes a waiting export there |
| **Pipeline warm-up** (`RHIDevice::WarmComputePipeline`, one `std::thread` per shader (compute or ray-generation), only while a pipeline compiles for the first time; started by the path tracer and by every ray-tracing `Ensure*` function through `RayTracingShadersReady`) | `nri::CreateComputePipeline` with the shader's SPIR-V and layout (NRI core creation is free-threaded), `DestroyPipeline` on the throwaway result, logging, and `FlushPipelineCache` (try-lock) | Everything else: no `ShaderLibrary`, no `Renderer::Submit`, no passes or descriptor sets. The main/render thread loads the shader and builds the pipeline layout first and polls the state each frame. It runs under **both** policies, like the build worker; `RHIDevice::Shutdown` joins it, so closing the editor mid-compile waits for the driver call to return |
| **Shader recompile worker** (`VulkanShaderCompiler::QueueRecompile`, one `std::thread`, in order, started on first use, joined by `Renderer::Shutdown` through `DrainRecompiles`) | `VulkanShaderCompiler::Reload` (preprocess, shaderc/DXC, SPIR-V cache, reflection) under `s_CompileMutex`, on a compiler object the queueing thread made | Everything else: the compiler owns a copy of the global macros, a job names its shader only by `WeakRef`, and a `RHIShader` is touched only when the finished result is swapped in. `ApplyRecompiles` (main, from `Renderer::UpdateDirtyShaders`) seals the jobs queued since the last call into a batch and, once all of a batch is done, submits one render-thread command that swaps it in; a job superseded by a newer one for the same shader is dropped. The synchronous paths (`Compile`, `TryRecompile`, `TryCompileGLSL`) take the same mutex |
| **Pipeline compile pool** (`RHIDevice::EnqueueBackgroundCompile`: up to `clamp(cores / 2, 2, 8)` threads started as work arrives, FIFO, joined by `RHIDevice::Shutdown` after it has run what is queued; used by `Pipeline::RT_Invalidate` after the first three frames and by `PipelineCompute` after a reload) | `nri::CreateGraphicsPipeline` over a heap `BuildData` that owns copies of the SPIR-V and the attribute and attachment arrays, `SetDebugName`, logging, and a `FlushPipelineCache` try-lock | Everything else: it holds no `Ref`, touches no pass or framebuffer. The render thread builds `BuildData`, launches the worker, and adopts the result in `GetNRIPipeline()` under `m_AsyncMutex`. The job shares its `AsyncBuild` with the owner (`State`: 0 compiling or queued, 1 finished, 2 abandoned), so a re-invalidation or `~Pipeline` never waits: an abandoned job that has not started does nothing, one that is running frees its own result. `PipelineCompute` does the same for a compute pipeline recreated by a shader reload. A shader's pipeline layout is destroyed only when `RHIDevice::TryLockPipelineCreationExclusive()` succeeds: while a build that reads it is in flight, the destroy is queued again for the next frame The exported game calls `RHIDevice::ForceAsyncPipelineCreation()` before creating its renderers, so its first launch uses the pool too, and `RuntimeLayer` presents black without advancing the scene until `PendingPipelineCount()` is 0. On Windows the game window stays hidden behind the splash thread's window (`RuntimeSplash`) until the first complete frame, so the player never sees that black. |
| **Simulation thread** | game update, when the project turns it on — see below | renderer submission, window calls |

Detection helpers: `Application::IsMainThread()` / `Application::GetMainThreadID()`, and
`RenderThread::IsCurrentThreadRT()`. Use them in `LUX_CORE_ASSERT` to pin a contract down.

---

## The frame loop

`Application::Run()` (`Core/Source/Lux/Core/Application.cpp`), per iteration:

1. `m_RenderThread.BlockUntilRenderComplete()` — wait for the previous frame's GPU submission.
2. `ProcessEvents()` — poll OS events **while both threads are idle**.
3. `RenderImGui()` + `m_ImGuiLayer->End()` — build the UI. Dear ImGui's GLFW backend performs native
   window operations that must run on the thread owning the window, so the UI is *built and
   snapshotted* here, on the main thread, while the render thread is idle. A snapshot is drawn one
   frame later, after the next `ProcessTextures()` may have destroyed an ImGui-owned texture it
   uses, so `ImGuiDrawDataSnapshot::Create` resolves every command's texture ID when it is taken.
4. `m_RenderThread.NextFrame()` then `Kick()` — hand the previous frame's queue to the render thread
   and start it.
5. `Renderer::BeginFrame()`, `Renderer::ExecuteBackgroundThreadSubmits()`, layer `OnUpdate`,
   `DiscordSocial::Update()`, `m_ImGuiLayer->SubmitDrawData()`, `Renderer::EndFrame()`.
6. `m_CurrentFrameIndex = (m_CurrentFrameIndex + 1) % Renderer::GetConfig().FramesInFlight`.

`Application::RenderStartupFrame` is the only other place a frame is produced: before `Run()`, from
inside a layer's `OnAttach`, for the startup splash. It is one iteration of the steps above minus the
layers (no `OnUpdate` / `OnImGuiRender`, OS events not dispatched to layers, the event queue left
alone), so the same render-thread handshake holds under both threading policies.

The loading card the editor shows meanwhile (`StartupWindow`, Windows) is painted by a thread of its
own that owns its window. The only thing it shares with the main thread is the status (step, progress,
time it began), behind a mutex. It calls nothing in the engine.

On the render thread the frame starts with `Renderer::RT_BeginFrame()` (inside the first submitted
lambda, before `m_Window->BeginFrame()`'s swapchain acquire) and ends with the `Present` lambda.
Three different indices exist, and they are not interchangeable:

| Index | Thread | What it is |
|---|---|---|
| `Renderer::GetCurrentFrameIndex()` | main | `Application`'s frame counter mod `FramesInFlight` (e.g. `Renderer2D` vertex buffers) |
| `Renderer::RT_GetCurrentFrameIndex()` | render | the render frame slot, `RT_GetFrameNumber() % FramesInFlight`; safe to reuse because `RT_BeginFrame` waited for the GPU |
| `RHISwapChain::GetCurrentBackBufferIndex()` | render | the acquired swapchain image; not sequential under MAILBOX |

Two consequences worth internalising:

- **ImGui is built on the main thread; only immutable GPU draw work crosses to the render thread.**
  Never call `ImGui::` from inside a `Renderer::Submit` lambda.
- **A submitted lambda runs after the *next* frame's steps 2–3.** Work queued in frame N executes
  only once frame N+1 reaches `Kick()`, so anything the main thread destroys during frame N+1's
  events/UI or `Layer::OnRenderThreadIdle` (a closed ImGui popup viewport, a deleted panel, a scene swap) is already gone when the
  lambda runs. Never capture a raw pointer to a main-thread-owned object that can die in between —
  capture a `Ref`/`shared_ptr` to keep it alive, or a `weak_ptr` and skip when expired (the ImGui
  platform-viewport tasks in `ImGuiLayer::End()` do the latter).
- **Material and render-pass inputs are render-thread state once the renderer is running.**
  `Material::Prepare` / `RenderPass::Prepare` read them on the render thread while main records the
  next frame, so a per-frame main-thread `Set`/`SetInput` races that read. It is harmless only while
  the value never changes; when it does (the environment cubes on Stop), the old `Ref` is released
  mid-read and the resource is double-freed. Apply per-frame bindings inside a `Renderer::Submit`
  lambda, as `SceneRenderer::BeginScene` and `SkyboxPass` do for the environment.
- **`ExecuteBackgroundThreadSubmits()` runs before layer updates**, so GPU resources a background
  asset load created already exist before any draw that might use them this frame.

---

### Profiling command replay

While Tracy is connected, the submission owner records static source locations and page offsets
in the same queue as the commands. Inline and background submissions cannot insert boundaries.
The render thread (or main in Single mode) opens each Replay zone at the recorded offset and
closes it at the next boundary or queue end. Empty groups at the same position coalesce.
A group includes all intervening commands, including nested work and payload destruction.
Only compare these CPU batches with other replay batches. GPU markers time a different interval.

## `Renderer::Submit` — three paths, picked automatically

`Renderer::Submit(lambda)` (`Renderer/Renderer.h`) is thread-aware, and the branch it takes matters:

```cpp
if (RenderCommandQueue::IsExecuting() || RenderThread::IsCurrentThreadRT()) → run inline
else if (Application::IsMainThread()) → allocate in the render command queue (lock-free)
else                                   → SubmitBackgroundThreadWork(...)  (deferred, thread-safe)
```

Queue execution is tracked with a thread-local scope, including Single mode and shutdown drains on
main. Nested work executes before the next command under both policies: a shader layout reload and
its dependent pipeline/pass rebuilds must finish together before a subsequent draw. The scope ends
when execution returns, so ordinary main-thread resource creation remains deferred.

Why each branch exists:

- **Main thread** is the *sole producer* of the submission queue, so it can fill it without a lock.
  This is the common case.
- **Already on the render thread** (e.g. GPU work triggered from ImGui rendering, which itself runs
  as a render command): running inline is required. Queuing from here would race the application
  thread filling the same single-producer queue and corrupt it.
- **A background thread** (asset worker creating GPU resources for a streamed texture or mesh) must
  not write the single-producer queue at all. The work goes to a thread-safe queue drained by
  `Renderer::ExecuteBackgroundThreadSubmits()` on the main thread, once per frame.

**Do not "optimise" this into a single unconditional queue write.** Each branch is load-bearing, and
the failure mode of getting it wrong is a corrupted command buffer, not a clean crash.

The queue (`Renderer/RenderCommandQueue.h`) has no fixed capacity: commands are stored in 4 MiB pages,
and a frame that fills one continues in the next (kept for later frames), so `Allocate` never fails
and a payload never moves. Each payload is aligned for its own callable (`alignof(FuncT)`). The
Profiler panel's "Render Commands" row shows the last frame's usage and the peak
(`Renderer::GetRenderCommandQueueStats`).

`Renderer::SubmitResourceFree` mirrors the same branching, but the release always lands on the
render thread, tagged with the render frame number current at that point in the command stream.
`Renderer::RT_BeginFrame()`, run first in every render-thread frame, closes the ending frame at the
graphics queue's latest timeline value (`RHIQueueTimeline`), waits for frame N − `FramesInFlight`
and retires the releases up to it, so a release never runs while a submission that could reference the resource is still on the
GPU. Staging memory (`StagingStream::Retire`) is recycled the same way, so retire a stream only once
the submission that reads it is recorded on the render thread or queued there.

`Renderer::RecordResourceUpload` may be called from any thread: the callback records into the shared
upload batch (its NRI command buffer, tracker and staging stream) under the batch lock, and
`FlushResourceUploads` submits it on the render thread before every command buffer submission. A
callback must not create a texture or start another upload: `NRITexture::Create` records the
texture's first transition through the same lock.

### The `RT_` prefix

A function named `RT_*` (`RT_GetCurrentFrameIndex`, `RT_GetMaterialDescriptorSet`,
`RT_BeginGPUPerfMarker`) may only run on the render thread — i.e. from inside a `Submit` lambda or
from render-thread code. Calling one from the main thread reads the wrong frame index at best.
Non-`RT_` counterparts exist where both are meaningful (`GetCurrentFrameIndex` vs
`RT_GetCurrentFrameIndex`); pick by which thread you are on, not by which compiles.

---

## Render thread

`Core/Source/Lux/Core/RenderThread.h`, platform implementations in
`Core/Platform/{Windows,Linux}/*RenderThread.cpp`.

A three-state handshake (`Idle` / `Busy` / `Kick`) with `Wait`, `WaitAndSet`, `Set`. The application
side drives it through `NextFrame()`, `Kick()`, `BlockUntilRenderComplete()`, and `Pump()`.

Under `ThreadingPolicy::SingleThreaded` no thread is spawned; the same calls collapse to synchronous
work on the caller. That is why `Pump()` exists — `Application` calls it to render a single frame
outside the main loop (e.g. during a resize).

`Renderer::WaitAndRender(RenderThread*)` is the render thread's body: it swaps the double-buffered
command queues (`Renderer::SwapQueues`) and executes the submission queue.

**Never `Kick()` while the render thread is `Busy`.** `Set(Kick)` overwrites `Busy`; the render thread
then sets `Idle` when it finishes and the kick is lost. Every kick must follow
`BlockUntilRenderComplete()`. `Terminate()` used to break this rule. When the previous frame was still
running at exit, the final submitted frame never ran on the render thread, and
`Renderer::Shutdown` replayed it on the main thread after the renderer was torn down. The result was an
intermittent exit AV in `CmdSetPipelineLayout` from the nulled `StorageImageClear` layout.
`Terminate()` now waits, pumps that last frame on the render thread, then kicks once more so the thread
sees `IsRunning() == false` and returns.

---

## JobSystem

**Workspace persistence:** `Editor/Source/Workspace/WorkspaceStore` owns a named `Lux::Thread`
("Workspace Save") even under `SingleThreaded`. Main captures ImGui/panel state and passes an owned
immutable YAML string; the writer coalesces revisions, acquires an OS file lock, checks for external
changes and atomically publishes the file. It never reads ImGui, panels, Project, scenes or assets.
The store flushes pending work and joins before its owner and logging are destroyed. A job is not
used because Single would execute disk I/O inline. Workspace capture/restore runs only on main;
the `ImGuiLayer` pre-frame callback must be cleared before the manager is shut down.

`Core/Source/Lux/Core/JobSystem.h`. A small fork-join pool for data-parallel engine work,
deliberately separate from the render thread (which owns GPU submission) and from Jolt's internal
physics pool.

Initialized in the `Application` constructor:

```cpp
uint32_t jobWorkers = 0;
if (policy == ThreadingPolicy::MultiThreaded)
    jobWorkers = max(1, hardware_concurrency() > 2 ? hardware_concurrency() - 2 : 1);
JobSystem::Init(jobWorkers);
```

Two cores are reserved for the main and render threads, leaving headroom for Jolt.

- `JobSystem::Submit(fn)` — fire-and-forget; runs inline when there are no workers.
- `JobSystem::ParallelFor(count, fn, minChunk)` — splits `[0, count)` across the workers **and the
  calling thread**, then blocks until every element is done. Runs fully inline when single-threaded
  or when `count <= minChunk`.

`fn` must be safe to run concurrently across disjoint indices — no shared writes without
synchronisation. The current production use is `Scene::SyncRenderScene`'s world-transform
computation (`Scene.cpp`), which writes only per-item output slots and each item's own entry in the
scene's transform snapshot cache. Parents' world matrices are resolved serially before the fan-out,
so the workers only read them.

The editor's `WaveformThumbnailer` (`Editor/Source/Panels/ContentBrowser/`) `Submit`s one job at a
time: it decodes one audio file with miniaudio into a `Ref`-owned result and sets an atomic `Done`,
touching nothing else; the main thread polls `Done` and does the rest. The job owns its result, so
`Clear()` or destroying the thumbnailer while it runs is safe.

Because `ParallelFor` also executes on the calling thread, it is **not** a place to block: a job that
waits on the main thread deadlocks.

A job body must not name a `thread_local` from the dispatching function. Lambdas never capture
`thread_local` (or `static`) variables, even with `[&]`, so on a worker that name resolves to *that
worker's* instance, which is usually empty. Bind a local reference first and capture that
(`auto& items = s_Scratch; [&items](size_t i) { ... }`). The bug only appears past `minChunk`, when
work first reaches a worker.

---

## Asset loading

`Asset/AssetSystem/EditorAssetSystem.h` (and its runtime counterpart) owns a single worker `Thread`
with a load queue (mutex + condvar) and a finished queue.

The contract:

- The worker does file I/O, decode, and import.
- It never touches the asset registry. Results are pushed onto `m_FinishedQueue`.
- The main thread calls `AssetManager::SyncWithAssetThread()` → `SyncLoadedAssets(...)` to drain the
  finished queue and commit into the registry.
- GPU resources created during a background load go through `Renderer::Submit`, which routes them via
  `SubmitBackgroundThreadWork` (see above).
- Sync drains that deferred work. `SyncWithAssetThread` (editor and runtime) takes the finished list
  first and then calls `Renderer::ExecuteBackgroundThreadSubmits()` on the main thread. The worker
  queues an asset's GPU work before it posts the asset, so this queues all of it ahead of any draw
  that can now see the asset. Without it, an asset synced mid-frame was drawn that frame and its
  mips or environment-map compute ran the frame after.

**Textures decode on the worker and realize on the main thread.** The editor worker loads through
`AssetImporter::TryLoadDataOffThread` (default: `TryLoadData`). A texture comes back from
`TextureSerializer::TryLoadDataOffThread` decoded (`Texture2D::CreateDecoded`) without its GPU image. The
main thread's `SyncWithAssetThread` calls `Texture2D::Realize()` on those, at most `k_PixelBudget` pixels
per frame (`EditorAssetManager::m_DeferredRealize`, keyed on `Application::GetFrameNumber()`; the rest
waits for the next frame), so a scene with dozens of large textures does not create them all in one frame.
`GetPendingAsyncLoadCount` includes the ones still waiting to be realized. A decoded texture is not
usable until realized: the draw path asks `EditorAssetManager::FetchTexture(handle, pending)`, which never
blocks on a load (it starts one and reports `pending`), and the caller retries next frame.

`AssetManager::GetAsset<T>(handle)` is synchronous and will load on the calling thread if needed.
`GetAssetAsync(handle)` returns an `AsyncAssetResult` immediately; pump it with
`SyncWithAssetThread()`.

**Never mutate the registry from a worker**, and never assume an async result is ready without
checking.

---

## Simulation thread — opt-in fork/join

Project setting `EnableSimulationThread` (off by default), honoured by `Lux-Runtime` and by editor Play when
`Scene::CanUpdateOnSimulationThread()` (not paused, not the first update, `MultiThreaded`, no VR or golden capture).

Per frame: the main thread builds the `FrameRenderPacket`s (`Scene::PrepareRender*`), then
`SimulationThread::Fork` runs `OnUpdateRuntime` on the simulation thread while the main thread submits them, and
joins before `OnUpdate` returns. Events, ImGui panels, scene swaps and packet building are therefore still serial.
Turned off, no thread is created and the loop is the previous one.

Rules while forked:

- The simulation thread owns the ECS. Submission reads only the packet. **Add new renderer state to the packet.**
- Code reachable from the update that writes something submission reads (materials, material tables, GPU objects)
  calls `SimulationThread::WaitForSubmission()` first. After it, `Renderer::Submit` records directly on that thread.
- The asset managers commit nothing while forked (`SyncWithAssetThread` returns), lock the loaded-asset map
  (`SimulationThread::LockAssets`), and a load from the simulation thread waits for submission.
- GLFW window calls are queued to the main thread (`Input::SetCursorMode`, `SetMousePosition`).
- Script bindings guard with `Application::IsGameThread()`, not `IsMainThread()`.

---

## Scene / ECS

`entt::registry` is **not** thread-safe. Scene mutation — creating/destroying entities, adding or
removing components — is main-thread only.

Deferred destruction exists for a reason: `Scene::SubmitToDestroyEntity` queues into
`m_PostUpdateQueue` rather than destroying immediately, because destroying an entity mid-iteration
invalidates views. Use it from inside any iteration.

Identify entities by `UUID` across frames, serialization, or scene copies. `entt::entity` handles are
not stable.

---

## Events

`Application` has a two-stage event queue guarded by `m_EventQueueMutex`:

- `QueueEvent(fn)` / `DispatchEvent<TEvent>(args...)` are safe to call from any thread.
- `ProcessEvents()` (top of the main loop) runs them on the main thread, in order, up to the first
  entry not yet sync'd. It runs them outside the lock, so a queued function may queue more; those
  run on the next call.
- `QueueEvent` entries are sync'd on arrival and run at the next `ProcessEvents()`.
  `DispatchEvent<T>` entries wait for `SyncEvents()`, which `Application::Run` calls once at the
  end of every frame, so they dispatch one frame later.

The header explains the deferral: an asset thread dispatching `AssetReloaded` must not have that
event processed until the asset thread has synced its assets back to the main thread. An unsync'd
entry blocks everything queued behind it, so a deferred dispatch must always be followed by a
`SyncEvents()`; the per-frame call guarantees that. Use
`DispatchEvent<T, /*DispatchImmediately=*/true>` only from the main thread.

**Editor tool requests** (`EditorToolHost`) are a separate, bounded queue: `Submit`/`Cancel` from any
thread, `ProcessQueue` on the main thread after the undo poll. A caller waits on the returned
`shared_future`; it must never wait for a result **on the main thread** before `ProcessQueue` has run,
or it deadlocks. Commands run outside the queue lock, so one may submit or cancel others.

---

## Audio notifications

No audio-library callback reaches engine state. The native backend detects a voice ending by
polling miniaudio's atomic end flag in `AudioEngine::Update`, and reports music beats and markers by
reading the clip cursor (`AudioEventInstance::DrainTimelineNotifications`), both on the main thread.
`Scene::OnUpdateRuntime` drains music timeline notifications and the audio scripting bridge drains
script notifications on the main thread before script OnUpdate. Engine-restart generation checks
protect main-thread calls from stale voices.

Accessibility observes the same notifications on the main thread. Weak source tracking,
subtitle/cue dispatch, preference I/O and mixer configuration all run on the main thread. It
completes source mutations before calling game listeners; ImGui consumes presentation snapshots on
the main thread.

---

## Shader compilation

The `(set, binding)` reflection registries in `VulkanShaderCompiler.cpp` are **process-global
statics**, guarded by `s_ShaderBuffersMutex`. Shader recompiles after the first frames run on one
background worker (see the table above); every `Reload` and `TryCompileGLSL` holds `s_CompileMutex`, so
the shared shaderc and DXC objects, the registry file and these registries see one compile at a time. If you add a new reflected resource kind, take that lock — the
consequences of not doing so are silent cross-shader binding corruption. See
`.claude/docs/Rendering.md`.

---

## Synchronisation primitives

- `std::atomic<T>` for single flags/counters. `Lux::AtomicFlag` / `Lux::Flag` (`Core/Base.h`) wrap the
  dirty-flag pattern (`SetDirty()` / `CheckAndResetIfDirty()`) — use them instead of hand-rolling.
  On x86_64, `std::atomic<T>` for a `T` wider than 16 bytes (e.g. `PipelineStatistics`, seven
  `uint64_t` fields, in `RenderCommandBuffer.h`) is not lock-free and falls back to libatomic's
  generic compare-and-swap loop — Linux executables must keep libatomic in the link or it fails with
  `undefined reference to '__atomic_load'/'__atomic_store'`. `links { "atomic" }` alone is **not**
  enough under LTO: LTO's initial as-needed scan runs before any `__atomic_*` reference is emitted,
  so the library is dropped. `Editor/premake5.lua` / `Lux-Runtime/premake5.lua`'s `filter
  "system:linux"` block therefore force it with
  `linkoptions { "-Wl,--no-as-needed,-latomic,--as-needed" }`. MSVC doesn't need the equivalent
  because it links the runtime support in statically.
- `std::mutex` + `std::scoped_lock` for compound state.
- `RenderCommandBuffer::LockQueue` / `UnlockQueue` serialize access to the `VkQueue`s: every
  submission (`RHIQueueTimeline::Submit`, which takes it itself), the waits added for the next one,
  `vkQueuePresentKHR` and `RHIDevice`'s self-test hold it, for the call only. Never hold it around
  `RHIQueueTimeline::Submit`.
- `Lux::Thread` (named, joinable) and `Lux::ThreadSignal` (`Core/Thread.h`) for engine-owned threads —
  named threads show up in Tracy and in the debugger, so prefer them over a bare `std::thread`.
- `LUX_PROFILE_THREAD("Name")` at the top of any new thread body.

Hold locks for the minimum time. If you are holding a lock across file I/O or a GPU submit,
restructure: copy out under the lock, do the slow work unlocked, re-acquire to write back.

---

## When you can't tell which thread you're on

Walk up the call graph until you hit one of:

- `Application::Run` / `OnUpdate` / `OnEvent` / `RenderImGui` → **main thread**
- inside a `Renderer::Submit` lambda, or any `RT_*` function → **render thread**
- `Renderer::WaitAndRender` / `RenderThreadFunc` → **render thread**
- `EditorAssetSystem::WorkerThread` → **asset worker**
- the lambda `RuntimeBuildJob::Start` dispatches (`BuildRuntimeExecutable`, `BuildScriptModule`) → **editor build worker**
- a `JobSystem::ParallelFor` / `Submit` callback → **a job worker or the calling thread**

Still unsure? Add `LUX_CORE_ASSERT(Application::IsMainThread(), "...")` (or
`RenderThread::IsCurrentThreadRT()`) and run a Debug build — it tells you on the first frame, and
costs nothing in Release.

## Acoustic geometry and portals

Acoustic geometry capture (`SceneAudioAcoustics::Sync`, `Scene::SyncAudioGeometry`) is main-thread
owned; Soundwave's preparation and reverb jobs receive only immutable snapshots (see below). C#
portal/motion setters edit component data on the main thread. Portal gizmos are captured as
immutable `FrameRenderPacket::AudioZoneLines`, so the render thread reads no portal components.
Everything ImGui and C# read (`AudioAcoustics` results, gains, reverb, and
`Scene::GetAudioSourceOcclusion()`) is published on main.

The temporary raycast comparison (`AudioOcclusion`, only with `CompareRaycast`) runs on the main
thread after the Soundwave update. Its Jolt narrow-phase queries run between physics steps
(stepping is also main-thread), so they need no locking beyond Jolt's own body locks, and nothing is
handed to job threads.

## Audio budgets and validation

`AudioSourcePlayback` and `AudioPerformance` are main-thread owned. Source updates and C# controls
only read/mutate the active scene there. A culled source's Soundwave state is pruned on the next
update. `AudioPerformance::Update` reads bus meters and counts at 4 Hz on the main thread; the
meters are written by the device callback and read through atomics. ImGui reads cached values and
never traverses the mixer itself. Explicit project validation loads scene, prefab, Sound and table
assets on the main thread. It runs only on demand or during export, never per frame, and passes no
ECS pointers to audio threads.

`Application` calls `AudioEngine::SetApplicationFocused` and `Update` on the main thread even
while minimized. GLFW/ImGui focus queries remain on that thread. Focus mute only changes the Core
master output group's mute; it never changes Studio bus state, event pause flags or scene state.
SDK mixer/streaming work and timeline callbacks continue while unfocused. No platform callback
directly invokes audio, scripts or ECS. Profile selection and bank rebuild/reload remain main-thread
operations; console suspend/resume integration is deferred.


### Soundwave preparation during migration Phase 2

SceneAudioAcoustics reads Scene/ECS and resolves assets on main. Captures hold MeshSource refs
(published, retained CPU positions/indices) and copied submesh ranges/transforms/material tags.
AudioAcoustics submits owned captures to JobSystem::Submit; workers build hierarchy/topology and
validate portals without ECS access or Renderer::Submit. Main only loads a release/acquire Done
flag and publishes the completed static/moving pair. It never waits or spins on a job. Coalescing
retains the latest dirty-layer captures, while a completed moving snapshot still publishes.
Failed capture revisions stay latched until the failing layer changes; unrelated movement keeps its latest queued capture without rebuilding the same bad data.
Scene teardown detaches its Ref to pending state; workers finish using their own refs. There is
no worker callback into Scene. JobSystem's existing inline policy follows the same path.

Per-source solves use one batch in flight: `AudioAcoustics::Update` selects due sources on main
and captures immutable snapshot Refs and values. GPU batches contain at most 64 sources;
round-robin scheduling defers the rest. With current flattened geometry, a worker prepares
opening nodes, direct measurement and geometric reflection candidates. The render thread records
four cached compute passes for endpoint/adjacency/reflection visibility and fixed-order source
reduction. GPU work runs on the compute queue (or the renderer's graphics fallback), then joins
the graphics frame timeline before frame-retired readback. Main polls without waiting and
submits a worker to validate and expand retained paths. The visibility-only backend remains
supported. A missing GPU, stale flatten or failed readback uses the full CPU solve; hard GPU
failures disable that stage for the session. `PollSolves` publishes on main and gain interpolation
stays there. The inline job policy uses the same state machine.
Vercidium Audio and its worker join are gone (2026-11-02); no acoustic code waits on another thread.

The listener reverb's rays run on the GPU when `SceneAudioAcoustics` injects an
`AudioAcousticKernel` (renderer present, `SoundwaveReverb` loaded). Main flattens the current
geometry on a worker (`Soundwave::Flatten`, once per geometry generation), then records the
dispatch through `Renderer::Submit` on the kernel's own `RenderCommandBuffer` (graphics queue),
including a copy of the rays into a `CPUAccess::Read` buffer. A render-thread lambda maps that
buffer only once `RT_GetFrameNumber() >= recorded + FramesInFlight` (RT_BeginFrame has waited for
the recording frame) and publishes through an atomic; main polls it and runs `FinishReverb`. No
thread waits on the GPU. Updates without a result are counted: 30 report `ReverbStalled` (frames
not rendering). Single-threaded Linux runs the same lambdas inline at render time.
The readback publishes either ready rays or failure through release/acquire atomics. Main does
not wait or retry a failed GPU request: it detaches the backend and submits the CPU reverb job.
Flattening has a 64 MiB upload budget and retains its previous output on failure; the engine
likewise switches to CPU reverb instead of resubmitting a failing flatten job each update.

Phase 3's listener reverb (`Soundwave::EvaluateReverb`) is one more AudioAcoustics JobSystem job:
it captures the published snapshot Refs plus copies of the exclusion list, material table,
settings and listener, runs at most one at a time at the `UpdateRateHz` cadence, and publishes
through the same release/acquire Done flag polled on main. No ECS access, no wait, and Clear
detaches it like the geometry job. Under the zero-worker policy it runs inline on main.

At application shutdown (not a scene transition), layers first stop their producers and detach
their scenes, then Application drains JobSystem before renderer teardown. After the remaining
audio/physics/font producers stop, it replays Renderer::ExecuteBackgroundThreadSubmits on main
before Renderer::Shutdown drains GPU release queues. Thus a worker holding the final MeshSource
ref cannot enqueue a GPU free after the renderer has retired its queues. Runtime scene Clear
still performs no join, and the acoustic update path adds no GPU/main-thread wait.

Soundwave Scene mesh templates retain immutable MeshSource CPU data and selected submesh
layouts on main. Only the adapter's serialized geometry jobs prepare/read their Prepared state
and local Grid until publication. Main never probes in-progress preparation state. A completed
snapshot retains mesh owners with Ref, so replacing captures or clearing a Scene cannot dangle
the borrowed local Grid pointers in InstancedGrid. Cache-only templates retire using atomic
reference counts; that does not wait for or read worker mutable data. A restarted Scene creates
fresh templates, while detached old jobs keep their own captured templates. The zero-worker
policy runs this same preparation inline. No GPU work or new runtime wait is added.

Linux `Debug-AS` builds and `tests/audio/run.py --config debug-as` instrument the actual
AudioAcoustics/JobSystem code and real-worker ownership tests with AddressSanitizer. The
runner checks memory-access instrumentation in the production object before executing the
tests, including detached mesh-owner and Clear/publication/coalescing cases under worker and
inline policies. This gate adds no production synchronization or alternate lifetime path.

SceneAudioVerification and RuntimeLayer's opt-in acoustic capture run on main after ordinary
Scene updates/render submissions. Pending geometry advances through normal frames; there is
no JobSystem/GPU wait, cross-thread Scene access or callback into destroyed Scene state.
GoldenCapture starts export after restoring/stopping Play and polls its existing main-thread
state machine; RuntimeBuildJob keeps its existing worker ownership. Player completion queues
WindowCloseEvent instead of tearing down render/scene owners in the reporting call.

## Native audio backend

The native backend (`Core/Source/Lux/Audio/Native/`, miniaudio) adds two threads:

- miniaudio's **device callback**, which runs the node graph. It reads only
  miniaudio state and each leaf's `VoiceNode` parameters, three relaxed `std::atomic<float>`s (target
  gain, low-pass and high-pass cutoff) written on the main thread; its ramp and filter state are
  touched only by that callback. It takes no engine lock and never reaches the ECS, Coral, assets or
  ImGui.
- **`AudioStreaming`**, a `Lux::Thread` started by `AudioEngine::Init` (`NativeAudioEngine.cpp`). It
  only runs `ma_resource_manager_process_next_job`, which blocks until streamed Sounds post a job
  (open, read the next page, seek, close) or a Sound Bank's asynchronous decodes do, and returns
  `MA_CANCELLED` for the quit job. Its file reads go through the pack VFS (`NativePackVFS.cpp`), which
  gives every open file its own handle and guards its name table with a mutex, so it shares nothing
  with the main thread's asset loading. `Shutdown`
  releases every voice first, because closing a stream waits for this thread to run the close job,
  then posts the quit job and joins it; the owner's destructor does the same if the process exits
  without `Shutdown`. It touches only miniaudio's resource manager.

Everything else is main-thread: every `AudioEngine`, `AudioEventInstance`
and `AudioListener` call; Sound tree resolution, random choices and sequence steps; decoding a clip,
synchronously on the main thread the first time it plays when no loaded Sound Bank decoded it first
(the clip cache, `NativeClipCache.cpp`, then frees it when no bank or voice holds it);
node attach and detach (`ma_sound_uninit`/`ma_node_uninit` wait for the callback to release the
voice); and end-of-playback, which `AudioEngine::Update` detects by polling miniaudio's atomic end
flag, then publishes to playback status and the script mailbox. So the native mailboxes
need no mutex and nothing is written from the audio thread. Both `ThreadingPolicy` values behave the
same: the device thread belongs to miniaudio, not to the render-thread policy.

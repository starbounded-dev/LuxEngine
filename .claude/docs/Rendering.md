# LuxEngine — Renderer Integrity

The renderer is where LuxEngine's correctness is hardest to see and easiest to break. A mistake here
does not usually produce a clean crash — it produces a validation error nobody reads, a black
screen on one GPU vendor, a slow leak of GPU memory, or a binding collision that silently corrupts a
*different* pass's data. This doc covers the invariants that are not obvious from reading a single
header.

Read this before touching anything under `Core/Source/Lux/Renderer/` or
`Core/Source/Lux/Platform/Vulkan/`.

---

## What is renderer-critical

- `Core/Source/Lux/Renderer/**` — especially `Renderer.{h,cpp}`, `SceneRenderer.{h,cpp}`,
  `RenderGraph.{h,cpp}`, `RenderCommandQueue`, `RenderCommandBuffer`, `Material`, `Pipeline`,
  `Shader`, `StorageBufferSet` / `UniformBufferSet`.
- `Core/Source/Lux/Platform/Vulkan/**` — `VulkanDevice`, `VulkanGPUProfiler`, `ShaderCompiler/**`,
  Aftermath `Debug/`.
- `Editor/Resources/Shaders/**` — the shader corpus itself.

Changes in these paths are reviewed at higher rigour than ordinary engine code; `/cr` promotes
findings here to must-fix.

---

## Architecture in three layers

| Layer | File | Role |
|---|---|---|
| `Renderer` | `Renderer/Renderer.h` | Static facade: command queue, frame index, default textures/samplers, shader library, pass/dispatch entry points, resource-release queues |
| `SceneRenderer` | `Renderer/SceneRenderer.h` | Owns and drives the `RenderGraph`; the whole deferred pipeline lives here |
| `Renderer2D` / `DebugRenderer` | `Renderer/Renderer2D.h`, `DebugRenderer.h` | Batched 2D (quads, circles, lines, MSDF text) and debug primitives |

Below that sits **NRI** (`Core/vendor/NRI`: GPU memory, descriptors, pipelines, command buffers,
all recording, submission and presentation), on the Vulkan device Lux creates (`§ NRI device`).
NVRHI, which Lux ran on before the migration (`docs/NRI_MIGRATION_PLAN.md`), is gone.
`LUX_HAS_VULKAN` is always defined; the `Platform/DX11` / `DX12` engine sources are
`removefiles`'d and the D3D branches in `RHI/RHIDevice.h` are reserved — that scaffolding is
intentional, not dead code.

Renderer types (`Texture2D`, `Image2D`, `Pipeline`, `Framebuffer`, the buffers) are concrete
classes over NRI objects; `GetHandle()` on images and textures is the NRI texture.
`Shader` is the one abstract type, implemented by `RHIShader`.
`Platform/Vulkan/` holds only what NRI does not provide: `VulkanDevice` (instance, device, queues,
validation callback), `VulkanGPUProfiler` (Tracy's GPU context), `ShaderCompiler/` (the SPIR-V
toolchain) and the Aftermath `Debug/` sources (`§ Raw Vulkan outside Platform/Vulkan/`). The shader
object is `Renderer/RHI/RHIShader`, descriptor sets `Renderer/DescriptorSetManager`, the swapchain
`Renderer/RHI/RHISwapChain`.

---

## Invariant 1 — `(set, binding)` is a GLOBAL namespace

Claimed outside the renderer passes: **set 1, bindings 30–48** — Soundwave's acoustic compute.
Bindings 30–38 hold geometry, listener reverb and the legacy visibility-only requests/results
(`Soundwave.glslh`, `SoundwaveReverb.glsl`, `SoundwaveVisibility.glsl`). Bindings 39–48 hold source
requests, opening nodes, scratch, results, adjacency, proposals, portals, reflection candidates,
reflection visibility and retained reflection indices (`SoundwaveOpeningLayout.glslh`).
The four `SoundwaveOpening*` passes are cached and rebound when geometry or capacity changes.
They record on a compute command buffer and join the graphics frame timeline for readback
retirement. Listener reverb and legacy visibility keep separate command buffers.
See `AudioAcousticKernel` and `Threading.md` § Acoustic geometry.

**This is the highest-consequence rule in the renderer.**

`VulkanShaderCompiler`'s reflection keeps *process-global* registries of uniform buffers and storage
buffers keyed by `(descriptorSet, binding)`:

```cpp
static std::unordered_map<uint32_t, std::unordered_map<uint32_t, ShaderResource::UniformBuffer>>  s_UniformBuffers;
static std::unordered_map<uint32_t, std::unordered_map<uint32_t, ShaderResource::StorageBuffer>>  s_StorageBuffers; // set -> binding -> buffer
```

Every shader in the engine shares these maps. The semantics:

- Two shaders declaring the **same-named** buffer at the same `(set, binding)` are **intentionally
  merged** — that is how shared renderer UBOs (`Camera`, `ScreenData`, `Scene`, `RendererData`,
  shadow data, …) work.
- Two shaders declaring a **different-named** buffer at the same `(set, binding)` is an **accidental
  collision that silently corrupts the other shader's binding**. The compiler logs
  `LUX_CORE_ERROR_TAG("Renderer", "Uniform buffer binding collision at (set=…, binding=…) …")` and
  keeps going.

So: **picking an unused `(set, binding)` for a new buffer is not a local decision.** Before adding
one, grep the shader corpus for the slot you intend to use.

```bash
grep -rn "set = 1, binding = 17" Editor/Resources/Shaders/
```

Two further details that matter when you touch reflection:

- HLSL constant buffers are named `type.ConstantBuffer.<Type>` by SPIRV-Cross, so the collision
  check normalises that prefix away before comparing. An HLSL shader legitimately sharing a GLSL
  renderer UBO would otherwise false-positive. Keep that normalisation if you extend the check.
- The registries are guarded by `s_ShaderBuffersMutex` so reflection stays correct if shaders are
  ever compiled off the main thread. Any new reflected resource kind must take that lock.

**A binding-collision error in the log is never cosmetic.** Treat it as a build break.

---

## Invariant 2 — pipelines, shaders, and descriptor layouts are cached, never per-frame

Creating a graphics/compute pipeline, compiling a shader, or baking a descriptor set layout inside a
per-frame code path is a correctness *and* performance bug. The engine has caches for all three; use
them.

- **Pipelines** are created in `SceneRenderer::Init()` and held in members (`m_...Pass`,
  `m_...Pipeline`). Register shader dependencies so hot reload rebuilds them:
  `Renderer::RegisterShaderDependency(shader, pipeline | computePipeline | material | renderPass | computePass)`.
- **Process-wide shared pipelines** go through `Renderer::GetOrCreateMipGenPipeline(shader)`. That
  accessor exists because mip generation was building hundreds of identical pipelines at load —
  don't reintroduce that pattern with a new local cache.
- **Descriptor sets** are managed by `DescriptorSetManager` (`Renderer/DescriptorSetManager.h`),
  which covers sets `StartSet = 0 … EndSet = 3`. `IsDynamic` (default true) makes it re-check
  resources for change; `Validate()` then `Bake()` is the commit path. Bind by **name** via
  `SetInput("Camera", …)`, not by raw slot.
- **A pass input that changes within a frame is set inside `Renderer::Submit`.** `SetInput` writes at once and
  the render thread reads the inputs in `Prepare` while the main thread records the next frame. Binding a
  placeholder and later the real image from the main thread therefore lets an in-flight frame bind the
  placeholder; the cloud shadow mask did, and sunlit frames flickered between shadowed ones.
- A shader permutation may start using a uniform that the previous reflection omitted. During
  pass initialization, `RenderPass::SetOptionalInput(name, UniformBufferSet)` retains that binding
  intent even while absent. `DescriptorSetManager::OnShaderReloaded` applies these defaults to the
  new reflection before restoring currently bound inputs and baking. Graph-capable geometry and
  masked passes retain SceneData/RendererData this way; enabling a graph must not leave a newly
  reflected uniform null. Register this intent once, never mutate the map during frame rendering.

- **The persistent pipeline cache.** `RHIDevice` owns one NRI `PipelineCache`, loaded at `Init` from
  `FileSystem::GetPersistentStoragePath()/PipelineCache/vk-<vendor>-<device>-<driver>.cache` and saved to
  disk by `NotePipelineCreated` after any pipeline that took 250 ms or more, and at `Shutdown`. Set
  `desc.cache = RHIDevice::GetPipelineCache()` on every new pipeline description (graphics and compute
  already do) and time it with `NotePipelineCreated`. Reason: the path tracer's ray-query compute
  pipelines take 15 to 35 s each to compile the first time a SPIR-V is seen (PathTrace 16.8 s, measured), and
  that compile runs synchronously, so the editor froze for about 50 s on the first path trace after any
  shader change. From the cache it is instant. A compile of 1 s or more logs `<shader> took N s to compile`.
  Delete the `PipelineCache` folder to measure a cold start. It does not make the first compile
  asynchronous; a first run after a shader change still blocks.

If you need a pipeline variant per frame, you actually need a **permutation** — see below.

**Never edit a pipeline's specification after `Pipeline::Create`.** The pipeline compiles later, on
the render thread, from that same specification (`Pipeline::Invalidate` goes through
`Renderer::Submit`), so a late write changes what gets built. After it is built the write has no
effect until something rebuilds the pipeline (a shader reload calls `Invalidate`), and then it
silently applies. Two depth states need two pipelines (`Renderer2D`'s `m_LinePass` and
`m_LineOnTopPass`). `LineWidth` is the exception: it is dynamic state, read as each draw is recorded.

---

## Invariant 3 — GPU resources are freed through the release queue

A resource still referenced by an in-flight command buffer must not be destroyed when the CPU drops
its last `Ref`. NRI command buffers keep nothing alive: textures, buffers, descriptor sets and
pipelines are NRI-owned, and their owners free them through this queue.

Use `Renderer::SubmitResourceFree(lambda)` (the lambda must be copyable). It is queued on the
render thread into the `GPUDeletionQueue` (`Renderer/RHI/`), tagged with the render frame number
current at that point in the command stream; it mirrors `Renderer::Submit`'s thread branching.
`Renderer::RT_BeginFrame()` runs first in every render frame (`Application::Run`'s `BeginFrame`
lambda, before the swapchain acquire): it closes the ending frame at the graphics queue's latest
timeline value (`RHIQueueTimeline`, so it also covers work queued after `Present`), advances the
frame number, waits for frame N − `FramesInFlight`, and retires the releases queued up to that
frame, oldest first, for at most 2 ms (`GPUDeletionQueue::RT_Retire(frame, budgetMs)`): a scene change queues
thousands of releases (1843 measured, 88 ms when run in one frame), so the rest retire over the next frames.
Shutdown waits for the device to idle and drains the rest.

The same wait is what makes per-frame slots safe: `RT_GetCurrentFrameIndex()` is
`RT_GetFrameNumber() % FramesInFlight`, so a slot (query slots, `UniformBufferSet`/
`StorageBufferSet::RT_Get`, `DescriptorSetManager` descriptor sets, `BindlessTextureTable` tables) is
reused only after the GPU has finished the frame that last used it. It is **not** the swapchain
image; use `RHISwapChain::GetCurrentBackBufferIndex()` for anything per-swapchain-image.
`FramesInFlight` is clamped to `RendererConfig::MaxFramesInFlight` (3), the capacity of the fixed
per-frame arrays.

Never call `delete`, an NRI destroy, or a Vulkan destroy directly from main-thread code that could
still be referenced this frame.

---

## The RenderGraph

`Renderer/RenderGraph.h`. A declarative pass graph with transient-resource aliasing, culling, and
validation. `SceneRenderer` owns one (`m_RenderGraph`) and rebuilds its description each frame.

### Structure

- `AddTransientTexture(TextureDesc)` → `ResourceHandle`. `Transient` and `AllowAlias` default true;
  aliasing reuses memory between resources with disjoint lifetimes.
- `AddExternalBuffer(BufferDesc{ Name, Set | Buffer })` → `ResourceHandle` for a storage buffer the
  graph orders passes around. Buffers are always external: never transient, never aliased. Buffer
  handles carry `BufferHandleBit`; texture handles stay equal to their index. Per-resource arrays in
  `CompileResult` hold textures first (slot == texture handle), then buffers
  (`GetResourceSlot(handle)`).
- `AddPass(PassDesc)` where `PassDesc` is `{ Name, Reads, Writes, Flags, Execute, DebugName,
  Accesses }`. `Accesses` lists `{ Resource, AccessKind, Range }`: `SampledRead`, `StorageRead`
  (UAV for a texture, SRV for a read-only buffer), `StorageWrite`, `StorageReadWrite`, `ColorWrite`,
  `ColorReadWrite`, `DepthWrite`, `DepthReadWrite`, `DepthReadOnly`, `CopySource`, `CopyDest`,
  `IndirectArgs`, `UniformRead`. `AddPass` adds every access to `Reads`/`Writes` by kind.
  `PassFlags`: `Graphics`, `Compute`, `Transfer`, `SideEffect`, `NeverCull`, `UntrackedResources`
  (now unused by `SceneRenderer`: the cluster passes declare their buffers).
- `Compile()` → `CompileResult` with execution order, culled passes, resource lifetimes, alias
  groups, typed `Diagnostic`s, and per-pass **entry requirements** (the state of every resource the
  pass uses in a single state).
- `Execute(compileResult, commandBuffer)` runs the surviving passes' callbacks. It first requires
  each pass's entry requirements in one batch (`§ Resource states`); a resource the pass uses in
  several states (an in-place mip chain) is left to its dispatches.

`DebugName` is an always-set pointer to the pass's string literal, kept **last** in the struct so the
positional aggregate initializers in the validation self-tests still map to
`Name`/`Reads`/`Writes`/`Flags`. If you add a field, add it after `DebugName` or fix the self-tests.

### Compile caching — do not compile per frame

`SceneRenderer` caches the compile:

```cpp
const uint64_t structureHash = m_RenderGraph.ComputeStructureHash();
if (!m_RenderGraphResultValid || structureHash != m_RenderGraphStructureHash)
{
    m_CachedRenderGraphResult = m_RenderGraph.Compile();
    m_RenderGraphStructureHash = structureHash;
}
…
m_RenderGraph.Execute(renderGraphResult);
```

`ComputeStructureHash()` folds **every field `Compile()`/`Execute()` depend on** — pass topology
(including `Accesses`), texture metadata and buffer presence. Equal hashes therefore imply an equivalent `CompileResult`.

**If you add a field to `PassDesc` or `TextureDesc` that affects compilation, you must fold it into
`ComputeStructureHash()`.** Forgetting to is the classic RenderGraph bug: the graph silently reuses a
stale compile, and the new resource is never allocated or the new pass never runs. It will look
like "my pass does nothing" — not like a hash bug.

### Diagnostics

`DiagnosticCode` covers `ReadBeforeWrite`, `UnwrittenExternalRead`, `DeadWrite`,
`ReadWriteSameResource`, `DuplicatePassName`, `DuplicateTextureName`, `InvalidPassFlags`,
`EmptyExecutablePass`, `AliasLifetimeConflict`, `AliasIncompatibleResource`, `NullBuffer`,
`UndeclaredAccess`, and more. `UndeclaredAccess` (Info) is found while executing, in Debug: a pass
required a graph resource it did not declare — the case that can turn
into a use-after-alias. `GetRuntimeDiagnostics()` returns them; the snapshot lists them per pass. They surface
in the Renderer Debugger panel via `SceneRenderer::RenderGraphDebugSnapshot`.

A resource in both `Reads` and `Writes` is a load-and-store (drawing on top of an attachment,
in-place compute) and is the normal way to declare it. `ReadWriteSameResource` is therefore `Info`,
not a warning; only warnings and errors reach the log.

`RenderGraph::RunValidationSelfTests(&failures)` exists — run it when changing compile/alias logic.

### Adding a pass

1. Write the shader in `Editor/Resources/Shaders/` (see the shader section below).
2. Create the `RenderPass` / `ComputePass`, its pipeline, and its `Material` in
   `SceneRenderer::Init()`. Store them in members.
3. Register shader dependencies (`Renderer::RegisterShaderDependency`).
4. Declare transient targets with `AddTransientTexture`.
5. Add the pass in the graph-building block of `SceneRenderer.cpp` (search for
   `addPass("Composite"` to find it) with **accurate** `Reads` / `Writes` — the graph culls and
   aliases based on them, so a lie here produces a use-after-alias, not a warning. `addPass`
   derives the textures' access kinds (graphics: written = attachments, color/depth by format,
   read + write = load and store; compute: written = storage write; read-only = sampled) and
   takes the storage buffers the pass uses as its last argument, e.g.
   `{ { visibleObjectIndexes, AccessKind::StorageRead } }`; register a buffer with `addBuffer`.
6. Gate optional passes on their feature flag so they are skipped at zero cost when off.

Existing pass order, for orientation: shadow mesh culling (cull groups only) → shadow maps → early mesh
culling (cull groups only) → PreDepth →
far HZB → mesh culling → cluster build →
cluster light culling (each workgroup transforms the lights once per 64-light chunk into shared memory;
the counters are read back a few frames late into `Statistics::ClusterPoint/SpotIndicesRequested` and
`...LightsDropped`, warned once when the lists overflow and shown in the Renderer Debugger) → skybox → selected geometry → GBuffer → grass → near HZB → SSR pre-integration → GTAO (+ denoise) → AO composite → RT shadows → cloud shadows (only with clouds) →
deferred lighting → area lights → RT caustics → RTGI → pre-convolution → SSR (+ composite) → volumetric
clouds (only with a cloud) → transparent forward → particles → RT reflections → height fog → (path trace, replacing the image when on) → wireframe →
jump flood → auto exposure → bloom → composite → SMAA → DOF. Aerial perspective exists only inside the cloud composite (below); the physical sky is a cubemap drawn by the skybox.

**Sunlight under clouds.** `CloudShadow.glsl` writes the direct beam's transmittance (r) and the total through the
cloud (g: Eddington two-stream, Meador & Weaver 1980, g = 0.85; absorbing layers scaled by Sagan & Pollack 1967).
Deferred lighting multiplies the sun by r and adds g - r as diffuse light from above (skipped with RTGI, which gathers
the clouded sky itself). Opaque surfaces only: transparent surfaces and water get the beam alone.

**Volumetric clouds** (`Renderer/Clouds/`, `docs/VOLUMETRIC_CLOUDS_PLAN.md`): `SceneRenderer` owns a `CloudRenderer`
only while the frame has a placed cloud or an enabled environment layer; with neither there is no pass and no memory.
Placed clouds start as ellipsoids, blended, noise-warped and covered in billows as they are baked into a 64³-per-cloud shape atlas (`CloudShapeBake.glsl`, rebuilt only when
the shape changes) and eroded by a tiling 64³ noise volume (`CloudDensity.glslh`). The environment layers are up to
three procedural bands over a curved ground (`CloudLayer.glslh`), lit by a short march toward the sun and hazed into
the sky by distance. The layers break up the tiling noise without changing the clouds' shape: two weather
patterns for coverage, a gentle shift by the coarse one (the fine one distorts outlines), and a triangle grid
whose corners read the shape noise at random shifts, seeded per layer. Two quality settings bound the work by horizontal
distance from the camera: the draw distance fades clouds out, and past the detail distance the fine noise is replaced by
its mean. The sun march takes three samples instead of five past the detail distance or 10.8 km.
Near the camera the layers read their optical depth toward the sun and straight up from a light cache
(`CloudLightCache.glsl`, a 192x192x72 RG16F volume wrapping every 24 km, eight rows refreshed per frame; all of it
when the sun or the layers change); it holds lighting inputs only, never pixels of earlier frames. `VolumeMaterial.glslh` holds the medium. Passes: light volume (optical depth to the sun, per
cloud), "Cloud Shadows" (ground mask read by deferred lighting, transparent surfaces look it up per
pixel), third-resolution
march (no temporal history unless "Rebuild over 4 Frames" is on, below), spatial denoise (wider on distant clouds), depth-aware composite. Octaves stand in for multiple scattering. Their factors, the sky light inside placed clouds (0.7) and layers (0.7 at a low sun to 1.2) and the layers' longer sun march at a low sun are fitted to the path tracer (`tests/rendering/run_cloud_compare.py`), so a placed cloud under perfectly uniform light does not disappear in raster. A placed cloud with
Fluid Simulation on has its atlas slab replaced by `CloudFluidSim` (`CloudFluid.glsl`): a 64³ Navier-Stokes solve
with buoyancy and condensation, a few steps per frame after an edit, then frozen. While the
environment clouds are on, the composite also hazes opaque surfaces toward the sky by distance (45 km, thinning above 3 km altitude). Raster shades the sky light in the sky layers by the cloud overhead
("Sky Light Shading"), reddens the sun on the clouds as it gets low and fades it out below the horizon (high layers last), gives thick clouds a slow 1 / depth tail
of sunlight, lights the bases from the horizon as well as the ground, and adds a back-scattering lobe to the clouds' phase function
(`CloudPhase`), which the path tracer does not. The light volume is R16F and the fluid state half floats.
Set 1 bindings 240-258 are theirs.
"Rebuild over 4 Frames" (`CloudReconstruction`, off by default) is the one temporal path: the march traces one
corner of each 2x2 tile of a half-resolution image per frame and `CloudReconstruct.glsl` reprojects the rest from
the last frame by cloud distance, clamped to this frame's neighbouring rays at a like scene depth. Wind is not
reprojected. Bindings 266-270 are its.
For reflections and bounce light ("Clouds in Reflections", on by default) the "Cloud Sky Map" pass runs the march
shader over a 1024x512 latitude-longitude map from the camera, one eighth of the rows each frame, read with a cubic B-spline (`CloudSkyMap.glslh`, set 1 binding 262,
black when there is nothing). Deferred lighting and the transparent pass swap the clear sky along the reflection for it on smooth surfaces
(glass also sees it when its refracted ray leaves the screen);
`RTReflections` and `RTGITrace` see it through `Environment()` (`LUX_CLOUD_SKY_MAP`, never the path tracer).
SSR takes the same clouded sky out where a screen hit replaces it; ReSTIR GI and radiance cascades still see
the clear sky.
`Lux/Editor/CloudEditorUI.h` is the cloud panel, shared by the editor ("Clouds") and the F6 overlay in Play and in
Debug/Release players (Dist has no ImGui). Its "Shaders" tab writes `CloudRenderSettings::Raw`, which
`CloudRenderer::Update` lays over the packed buffers; never saved.
The path tracer is the reference: with a cloud it switches to `PathTraceClouds.glsl` (`LUX_CLOUDS`, delta tracking in
`PathTraceCloudTracking.glslh`, ratio-tracked shadows, its own scatter limit in `Medium.w`) and turns off Fast mode, Ray
Reconstruction, ReSTIR DI, ray sorting and SER. Wind is frozen while path tracing unless the panel says otherwise.
The sky layers are traced too, with the raster distance haze and range (`CloudHaze.glslh`), and a scene with no solid geometry still traces (an empty TLAS,
`RayTracingScene::HasTLAS`). The first compile takes minutes; raster is shown meanwhile. Scenes with cutouts use `PathTraceCloudsCutout.glsl`,
which compiles far longer, since cutout support is most of a kernel's compile.
With sky layers the viewport uses a low scatter limit (`Clouds.PathTracePreview`, darker clouds); golden captures turn it off.

**Upscaling runs outside the graph.** `SceneRenderer::ResolveToOutput` (`Upscale-EASU` + `Upscale-RCAS`, FSR 1) is called
by the host *after* its 2D overlays, which draw into the render-size composite framebuffer, and before presenting.
`GetFinalPassImage` returns the upscaled image only until the next `BeginScene`; a host that never calls it gets the
render-size image. Supersampling (scale above 1) needs no pass: the presenter's linear sampler averages the image.

**Bloom is an FFT convolution with a lens-glare kernel.** One compute pass, "Bloom"
(`SceneRenderer::BloomCompute`, `PostProcessing/BloomFFT.glsl`, one shader with a mode per dispatch),
replaces the old mip chain: the bright pass area-averages and soft-thresholds the scene into half of a
fixed 512×512 grid along its longer side (the other half is zero padding, so the circular convolution
never wraps), a 512-point shared-memory FFT runs over rows then columns, the spectrum is multiplied by
the kernel spectrum divided by its DC term (the glare redistributes energy, it does not add any), the
inverse FFT runs back, and the source region is bilinearly resolved into `m_BloomTexture` (RGBA16F, at
`BloomSettings::ResolutionScale`), which the composite adds with `BloomIntensity` and the dirt texture.
R and G share one RGBA32F grid as two complex numbers, B has an RG32F one; with the kernel's pair that
is ~12 MB, independent of the viewport. The kernel (core, power-law halo, streak lines, the red channel
wider than the blue) is built from `BloomSettings` — `StreakCount` (≤ `MaxStreakCount`, 8, which is
`MAX_STREAK_LINES` in the shader), `StreakLength`, `StreakIntensity`, `StreakRotation`,
`HaloIntensity`, `ChromaticSpread` — and its spectrum is rebuilt only when they change
(`m_BloomFFTKernelKey`). Bloom settings are renderer-owned project settings:
`GetEffectivePostProcessSettings` overlays them onto the scene's `PostProcessSettings`. Cost on the
RTX 4070 Ti, Benchmark: ~0.11 ms at 1280×720, ~0.13 ms at 1920×1080 (the grid size, not the
viewport, sets it). Everything is per frame; there is no history.

**AO is indirect-only.** The AO composite resolves GTAO into its own `RED8UN` image, and deferred
lighting multiplies it into the IBL term only (with material AO, which also drives specular
occlusion). Direct light already has shadow-map visibility, so AO must never multiply the lit scene
color. `SceneRenderer::BeginScene` binds `u_AmbientOcclusion` every frame, inside its render-thread
submit: the resolved image when GTAO is on, the white texture when it is off.

**GTAO has two estimators and up to three noise passes, all per frame.** `CBGTAOData` (push constants,
mirrored by `GTAOConstants` in `GTAO.hlsl`; 88 bytes, asserted) carries:
- **`VisibilityBitmask`**: switches XeGTAO's horizon integral for a 32-sector visibility bitmask
  (Therrien et al. 2023). Each sample occludes only the sectors between its front surface and a point
  `Thickness` metres behind it, so thin objects stop darkening everything under their horizon. Sectors
  are spaced in `sin` of the angle from the normal, so each covers equal cosine-weighted area and the
  result stays comparable to GTAO's integral. This mode does not bend normals.
- **`NoisePassCount`** (1–3): re-runs the slices with the noise shifted along R2 and averages them. This
  is spatial supersampling, not accumulation.
- **`NoiseIndex`** is always 0. XeGTAO rotates its noise per frame only for a TAA to resolve; fed the
  frame-in-flight slot it made the AO noise cycle every 3 frames (shimmer, and golden captures that
  depended on the frame's phase).

Sky pixels (reverse-Z device depth 0) exit early. The options are
`SceneRendererOptions::GTAOVisibilityBitmask` / `GTAOThickness` / `GTAONoisePasses`. The AO quality
tier sets the noise passes (Ultra 2, Cinematic 3); the bitmask is opt-in.

**The sky and the directional beam can share one source.** `SkyLightComponent::AtmosphericSunlight`
is opt-in. A dynamic sky following a directional light with no moon uses the 12-step extinction in
`Sunlight.h` once per frame packet. Keep it in sync with `Atmosphere.glslh` via
`python tests/rendering/run_surface_shading.py`. Only the beam gets that attenuation. The sky maps
contain their own scattering at 16.76 incident units. Scale them at consumption and omit artificial
airglow in linked maps. The mode belongs in the sky cache key. Intensity does not. The sun diameter
in degrees controls the raster disc, the half-vector slope in `RendererData.SunSlopeSquared`, PCSS
and full RT shadow radius (half the diameter). The standard BRDF lookup scales F0 directly. For
stretched instances use `LuxWorldTangentFrame` in all geometry, depth and shadow variants.

**Direct lighting is physical.** Every analytic light goes through `LuxEvaluateDirectBRDF`
(`PBR.glslh`): Frostbite diffuse with Lambert's 1/π, GGX with height-correlated Smith visibility,
Turquin multiscatter compensation. Point and spot lights fall off as inverse-square, windowed to zero
at their range (`LuxPunctualLightAttenuation`). Intensities therefore mean what `PhysicalLight.h`
says: a directional light's radiance × multiplier is illuminance, a point or spot light's is
intensity. Point lights' `Falloff` and `MinRadius` are no longer read (still serialized). Spot
`Falloff` is the emitter diameter in metres for PCSS: the editor labels it "Light Size", and the GPU
`SpotLight` calls it `LightSize`.

**Shadow maps are sampled through `r_ShadowSampler`** (`(set 3, binding 8)`,
`Renderer::GetShadowSampler()`): a linear depth-comparison sampler, so each hard or PCF tap is a
hardware 2x2 PCF (`sampler2DShadow` / `sampler2DArrayShadow`, reference ≤ stored, standard-Z shadow
maps). PCSS blocker searches still read raw depth. `DescriptorSetManager` defaults the name to it.

**PCSS taps come from a CPU-built kernel.** `RendererData.ShadowKernel` holds `ShadowKernelSize` (32,
`SHADOW_KERNEL_SIZE` in `Buffers.glslh`; change both) unit-disk offsets: `xy` a Vogel disk over
`ShadowFilterSampleCount`, `zw` one over `ShadowBlockerSampleCount`
(`SceneRenderer::UpdateShadowKernel`). The counts are `SceneRendererOptions::ShadowBlockerSamples` /
`ShadowFilterSamples`, set by the shadow quality tier and saved with the project. A fully occluded sample set can skip filtering as an approximation.
Directional taps use a centre ray plus point-fetched depths. The orthographic receiver gradient
accounts for inverted texture Y, the world size of a texel and the cascade depth range. The filter
bias covers the bilinear footprint only. Compute position derivatives before discards. Opaque and
transparent receivers share `DirectionalShadowVisibility` and blend only active cascades using
increasing positive distances. Keep the zero-width transition defined.

**Spot and point PCSS work in linear depth.** A spot tile or point face is `P * V` with a
perspective, [0, 1]-depth `P`. So the receiver's linear depth is its `clip.w`, and a stored depth `d`
linearizes as `B / (d + A)`, with `A` and `B` read from rows 2 and 3 of the tile matrix
(`GetSpotShadowProjection`); no near/far data is uploaded. The blocker search covers the emitter's
projection at the near plane, and the filter radius is the penumbra half-width at the receiver,
`lightRadius · (receiver − blocker) / blocker`. Both are converted to tile UV with `0.5 · P[0][0] /
depth`. The search is capped at 0.05 tile UV, the margin point-light faces keep, so taps never read
a neighbouring tile.

**Area lights are a separate pass.** `AreaLightComponent` (rect or disk emitting along the entity's
-Z, or a sphere or tube emitting all around; Unitless = luminance or Lumens via
`PhysicalLight::AreaIntensity`) reaches the renderer through `LightEnvironment::AreaLights`;
`SceneRenderer` uploads the nearest `LightEnvironment::MaxAreaLights` (32, `MAX_AREA_LIGHTS` in
`LTC.glslh`; change both) to `AreaLightData` at `(1, 18)` every frame, the count included when it is
zero, because the transparent pass reads it every frame. The "Area Lights" pass
(`DeferredLighting_Area.glsl`) adds them over deferred lighting with Linearly Transformed Cosines and
is only in the graph on frames with area lights, so the deferred lighting shader never carries the
LTC code; `LuxPBR_Transparent.glsl` evaluates the same `LuxEvaluateAreaLights`. The LTC tables are
`Renderer::GetLTCMatrixTexture` / `GetLTCAmplitudeTexture` at `(3, 6)` / `(3, 7)`, built from
`Core/vendor/ltc/LTCTables.h` (BSD-2-Clause, `selfshadow/ltc_code`). A disk is integrated as an
area-matched 12-gon; a sphere as a disk facing the shaded point, and a tube as a rectangle facing it
around its axis, lengthened by πr/4 per end to keep the capsule's silhouette area
(`LTC_FacingShape`).

**Area lights shadow through the spot atlas** (`AreaLightComponent::CastsShadows`, off by default).
`GetAreaLightShadowTileCount` sets the tiles, in the order `LTC_AreaLightShadow` reads them. A rect or
disk takes one tile per lit side (`ComputeAreaLightShadowFrustum`, public in `SceneRenderer.h` so the
editor draws the same frustum; a two-sided light's second tile is that frustum mirrored through the
emitter's plane, `HalfUp` negated): a perspective cone of 120° across
the shape's short side, the long side's FOV following from the aspect (capped at 3.274, i.e. 160°), with
the apex pulled back behind the emitter by `halfShort / tan(60°)` so the whole surface is inside the
cone (HDRP's area-light frustum). The near plane sits 1 cm in front of the emitter, so a fixture behind
or flush with the light never shadows it; receivers outside the cone fade to unshadowed at the tile
edge. A sphere or tube takes six cube faces from its centre, as a point light does (face by
`PointShadowFace`, same ≈96° faces), with the near plane at 1.05 × its radius so its own bulb or glass
never shadows it. Lights are taken in score order while their tiles fit; one that does not fit is
skipped and a smaller one after it may still get tiles. The first frame a shadowed area light gets no
tile logs one warning per renderer (`m_AreaShadowBudgetWarned`). `AreaLight` (80 bytes) carries `ShadowIndex`, `AtlasScale`, `ShadowFlags` (the scene requests
`AreaLightShadowCasts`, the renderer clears it for a light it gives no tile) and `ShadowEmitterDepth`.
The area UBO is therefore uploaded after the atlas selection, like the point lights. `LuxEvaluateAreaLights`
takes the atlas and multiplies diffuse and specular by one visibility (`LTC_AreaLightShadow`: hardware 2x2
PCF, a 1.5-texel normal offset as the cascades use, and a receiver-plane depth bias: `LTC_AreaLightShadow` fits the receiver's
1/w plane in tile UV into `g_SpotPlane` and every tap compares against `SpotReceiverDepth`, because a constant bias lets a wall seen at a
slant by the 120 degree cone shadow itself, which showed as a hard line where the cone ends); the "Area Lights" pass binds `PassInputShadowMaps`
and reads the shadow outputs. `SoftShadows` (default on) follows `ShadowFilterMode` like spot lights:
Tuned PCF unless the filter is PCSS, which runs `RawPCSS_AreaLight` (`LTC.glslh`). It is the spot PCSS
with the emitter `ShadowEmitterDepth` in front of the apex (search `r·(zr − near) / ((zr − d0)·near)`,
penumbra `r·(zr − zb) / (zb − d0)`) and a two-axis radius, so its kernels are ellipses.
`LTC_AreaLightTileRadius` measures the radius along the tile's own axes (rows 0 and 1 of its matrix): a
rect's or disk's half-axes projected, a tube's half-length projected plus its radius (so its penumbra
stretches along its axis), a sphere's radius. Rect and disk tiles cap the search at
`AREA_PCSS_MAX_SEARCH_UV` (0.15), wider than the spot cap, because they have no cube seam; sphere and
tube faces keep `SPOT_PCSS_MAX_SEARCH_UV` and an emitter depth of 0. Spot and point PCSS are separate
functions and unchanged. The shadow is read from the light as placed, before a sphere or tube is
replaced by the shape facing the shaded point for the LTC integral.

**Point lights shadow through the spot atlas.** A shadowed point light takes six consecutive atlas
tiles, one per cube face (+X, −X, +Y, −Y, +Z, −Z); `PointLight::ShadowIndex` is the first tile and
`AtlasScale` the tile size. Each face renders at 2·atan(1/0.9) ≈ 96°, so the face the shader picks
by the major axis (`PointShadowFace`) always lands in [0.05, 0.95] of its tile and filter taps
never cross a seam. The atlas holds `MaxShadowAtlasTiles` (64, `SHADOW_ATLAS_MAX_TILES` in
`Buffers.glslh`; change both) in up to an 8x8 grid: up to 16 spot lights first, then up to
`MaxPointShadows` (8) point lights scored by intensity and distance, then up to `MaxAreaShadows` (8)
area lights from the tiles left over (the spot and point caps alone can fill all 64, so area lights
lose their shadows first). Every tile shares the spot shadow pass, its per-tile frustum culling and
its static/dynamic cache, and every selected tile makes the grid larger, which shrinks all tiles. The
point- and area-light buffers are uploaded after this selection, because the selection writes their
tile fields. The selection also fills `SceneRenderer::GetShadowAtlasDebugInfo()` (main thread): each
tile's light type, index and face, the grid, and how many shadowed lights of each type asked for a tile.
The Renderer Debugger's Shadows tab draws it over the atlas image (`ImGuiEx::ImageMode::Depth`, which
stretches the [0.95, 1] end of perspective depth).

**Orthographic cameras are handled in every depth- and view-dependent shader.** `UBCamera` ends
with `IsOrthographic` (set when `Projection[3][3] == 1`); the GLSL `Camera` block in `Buffers.glslh`,
its inline copy in `ClusterBuild.glsl` and the HLSL `Camera` in `Include/HLSL/Buffers.hlslh` all
declare it, so edit the three together. For an orthographic camera `DepthUnpackConsts` is affine and
`NDCToView` is not multiplied by depth. `NDCToViewMul`/`NDCToViewAdd` are XeGTAO's: a [0, 1]
screen position (row 0 at the top) maps to view-space x right, y **up**, i.e.
`Mul = (2·tanX, −2·tanY)`, `Add = (−tanX, tanY)`. GTAO's slice stepping assumes that convention, and
SSR works in the renderer's view space with G-buffer normals as they are (no y flip), reprojecting
with `v = 0.5 − 0.5·ndc.y`. Linearize depth with `LinearizeDeviceDepth` and get the view
vector with `GetViewDirection` (both `Buffers.glslh`) rather than `u_Scene.CameraPosition -
position`. Cluster AABBs use parallel rays, and the cluster near plane is clamped to 0.01 because
an orthographic near plane can be zero or negative.

**The sky light's `Rotation`** (degrees about +Y) reaches the renderer through the frame packet
(`EnvironmentRotation`) into `SceneData.EnvironmentMapRotation`. Deferred and forward IBL add it to
any per-material rotation, and the skybox rotates by the same amount (`u_Uniforms.Rotation`), so
the sky and its lighting stay aligned. `LuxEvaluateImageBasedLighting` rotates the irradiance lookup
as well as the reflection lookup.

**The editor floor grid** (`Grid.glsl`, `SceneRenderer::GridPass`) draws a camera-centred square
on y = 0 over the composited image. Lines keep a constant pixel width and fade to their average
coverage below a pixel, the cell size steps by powers of ten with a crossfade, and the X and Z axes
have their own colours. Colours, widths, cell size and fade distance are
`SceneRenderer::GridSettings` (`SetGridSettings`, main thread). The editor keeps them as
`Editor.Grid.*` preferences (Application Settings → Viewport → Grid).

**The sun's direction.** A directional light shines along its entity's forward (-Z), as authored in
every sample scene (a sun pitched down lights from above). `Scene::CollectLightEnvironment` hands the
renderer the opposite, the direction **toward** the light: shading's `L` (`NdotL = dot(N, Direction)`)
and the side each shadow cascade puts its eye on (`CalculateCascades`: `lookAt(center + L * radius)`).
Until 2026-10-26 the scene passed the forward itself, so a sun pitched down sat below the horizon for
shading (no direct light in any sample scene) and its cascades were rendered from the far side
(everything with geometry behind it read as shadowed); a test that keeps both conventions honest is a
box floating over flat ground, whose shadow must land under it.

**Shadow caster volume (pancaking).** The directional shadow pipelines clamp depth
(`PipelineSpecification::DepthClamp`), and each cascade's caster frustum
(`m_ShadowCascadeFrustums`, which feeds the CPU caster mask and `ShadowCulling.glsl`) has its near
plane removed: the caster volume is the cascade extruded toward the light, and a caster in front of
the near plane flattens onto it. A tall object outside the view and far sunward of the cascade still
shadows it (golden scene `LowSun`: 60 m pillars 90-130 m behind the camera, 10-degree sun). Measured
on Benchmark: no GPU or CPU cost against a bounded reach (frame-time medians there are bimodal between
runs; compare GPU and per-thread times).

**Directional shadows use a normal-offset bias** in deferred lighting: the receiver moves along its
normal by 1.5 texels of its cascade (texel size from the cascade's orthographic matrix,
`2 / (|row 0| × resolution)`), scaled up at grazing angles. Forward passes compute cascade
coordinates in the vertex stage and keep the depth bias only.

---

## Shaders

**Mesh vertices reach the GPU as `PackedVertex` (28 bytes, `Renderer/Mesh.h`).** Position (float3), the
tangent frame as a unit quaternion in four snorm16 values ("QTangent", the binormal's handedness in
the sign of `w`) and the UV (float2). `MeshSource` packs it when it creates the vertex buffer. The
editor retains the full 56-byte `Vertex` for authoring and serialization. Shader-capable ray-query
players retain the packed vertices and skin influences for their BLAS builds. Other players retain
positions and indices for physics and acoustics. The mesh layout in `SceneRenderer` is `a_Position` Float3, `a_QTangent` `Short4N`
(RGBA16_SNORM), `a_TexCoord` Float2 at locations 0–2; every shader on it declares exactly those, and
the ones that need the frame call `QTangent_ToTBN` (`Include/GLSL/QTangent.glslh`, columns tangent,
binormal, normal). The mesh-shader prepass reads the buffer raw at `MESH_VERTEX_STRIDE` 7 floats (UV at
5–6). The encoder orthonormalizes the frame (Gram-Schmidt on the tangent, binormal ±cross(N, T)), so a
mesh whose imported tangents were skewed shades with the corrected frame. The design follows Lucky
Engine's `PackedVertex`. Edit `PackedVertex`, the layout, `QTangent.glslh` and the meshlet stride
together.

**LuxEngine is GLSL-first.** The corpus is ~68 `.glsl` + 15 `.glslh` includes, with a small number of
`.hlsl` / `.hlslh` / `.slh` files. This is the opposite of some Hazel-derived engines — do not assume
HLSL-only.

- Sources: `Editor/Resources/Shaders/`, shared includes under `Include/`, post-process under
  `PostProcessing/`.
- Preprocessing/includes: `Platform/Vulkan/ShaderCompiler/ShaderPreprocessing/` — `GlslIncluder`,
  `HlslIncluder`, `ShaderPreprocessor`. `HlslIncluder.cpp` calls `DxcCreateInstance` and is excluded
  from Linux builds.
- Compilation + reflection: `VulkanShaderCompiler` (SPIRV-Cross for reflection).
- Binary cache: `VulkanShaderCache`, registry at `Resources/Cache/Shader/ShaderRegistry.cache`
  (YAML, `ShaderRegistry` sequence). `HasChanged(shader)` returns which stages need recompiling.
  A stage's hash is taken over its **preprocessed** source, so the global macro values it uses
  are part of it: a binary cached with `__HZ_AO_METHOD=0` is not reused by a session that wants
  GTAO. Hash the raw text instead and a session that ends with a feature off leaves the next one
  rendering without it, with no error (found 2026-11-09: AO missing after a Low quality run).
- Permutations: `ShaderPermutationCache` keys on `{ ShaderName, sorted macro pairs }`. Macros come
  from `Renderer::SetMacroInShader` / `SetGlobalMacroInShaders`, with
  `AcknowledgeParsedGlobalMacros` recording what a shader actually declared.

Runtime entry points: `Renderer::ReloadShaders(forceCompile)`, `UpdateDirtyShaders()`,
`WarmUpShaderPipelines()`, `GetShaderPermutationCacheSize()`.

**Cube maps are written as `image2DArray`, never `imageCube`.** A storage view of a cube is a 2D
array (NRI has no storage cube view, as D3D12 has none), and Vulkan requires the shader image to
match the view type. The face is the array layer, so `imageStore(img, ivec3(x, y, face), ...)` is
unchanged; `imageSize` returns an `ivec3`, so take `.xy`. Sampled cubes stay `textureCube`.
A compute pass that writes a cube face maps each invocation to its texel **centre**,
`(gl_GlobalInvocationID.xy + 0.5) / size` (`GetCubeMapTexCoord`, `EnvironmentMapping.glslh`). The corner
is half a texel off, which on the small mips rough surfaces read aims a 1x1 face at a cube corner.

**Lookup tables are read at an explicit mip 0 and created without mips.** The BRDF LUT is indexed
by `(NdotV, roughness)`, not a screen UV, so derivative-based LOD picks arbitrary mips wherever
neighbouring pixels differ (silhouettes, normal-mapped detail) and bands there. Use
`SampleLinearLOD(lut, uv, 0.0)`, and `GenerateMips = false` on the texture. Any new LUT (LTC area
lights, for example) follows the same rule.

**sRGB colour mips are averaged in linear space.** `Texture2D::GenerateMips` on an `SRGBA` texture
(sRGB images cannot be storage images) copies mip 0 into an RGBA8 scratch image, builds the chain
with `LinearSampleSRGB.glsl` (decode, 2x2 average, encode), and copies it back.
`Texture2D::CreateFromSRGB` copies only mip 0 and regenerates this way, because the RGBA source's
chain was averaged on the encoded bytes, which darkens it. Mip sizes are `max(size >> mip, 1)` and
dispatches round up. A truncated `size / 8` leaves the edge texels of odd-sized levels unwritten.

**When a shader stops working after an edit, suspect the cache first.** Delete
`Resources/Cache/Shader/` and relaunch before debugging the shader itself. A stale registry entry
looks exactly like a broken shader.

**Uniform/storage buffer layout rules:** respect std140/std430 alignment. A `vec3` is 16-byte
aligned; a mismatch between the C++ `UB*` struct in `SceneRenderer.h` and the GLSL block is not a
compile error in either language — it is garbage in the shader. When you edit a `UBCamera`,
`UBScene`, `UBShadow`, `UBRendererData`, `UBScreenData`, `UBAtmosphere`, `CBGTAOData`, … struct,
edit the matching GLSL block in the same change.

---

## Screen-space Y convention — the viewport is flipped

Lux's viewports use NRI's default top-left origin (`originBottomLeft = false`), which NRI records
as a **negative-height** `VkViewport`, i.e. D3D convention: NDC `y = +1` is pixel row 0
(`gl_FragCoord.y = 0`, top of the image). The projection matrices are plain GLM (no Y flip), so the
rasterized image is upright. (NVRHI recorded the same viewport, so the convention predates NRI.)

Any code that converts a **pixel/UV coordinate to NDC by hand** must therefore use
`ndc.y = 1 - uv.y * 2`, not `uv * 2 - 1`. Getting this wrong mirrors the mapping vertically and
does not look like a flip — it looks like data from the wrong screen region (the clustered light
grid did exactly this: `ClusterBuild.glsl` built rows bottom-up while `SetupClusterLights` looked
them up top-down via `gl_FragCoord`, so far geometry near the top of the screen lost its lights).
Fullscreen passes that pass the quad's `a_Position.xy` straight through as clip position are
unaffected.

---

## Golden image capture

A renderer-critical change is checked against reference images, not by eye. The editor has an
environment-driven capture (`Editor/Source/Tools/GoldenCapture.{h,cpp}`, inert unless
`LUX_GOLDEN_DIR` is set). It opens one scene and pins everything that would otherwise change
between runs:

- render size (`LUX_GOLDEN_SIZE`, default 1280x720)
- camera: the scene's primary camera pose, re-applied every frame
- native resolution, because dynamic resolution follows GPU time
- no grid, colliders or editor overlays
- uncapped present mode

For a Scene View resize test, set `LUX_GOLDEN_PANEL_CYCLES` to the number of shrink/expand
pairs. During warm-up the capture drives an undocked ImGui panel and queues left-button events.
Each leg drags for 20 frames then holds for 40. Only the release should change the output size.
`LUX_GOLDEN_VARY_PANEL_SIZES=1` sweeps the smaller endpoints while keeping the large endpoint
fixed. The `[PanelCycle]` log records device usage and budget in bytes, target and texture
estimates, and path tracer samples. Use a private `LUX_USER_DATA_DIR` for this layout test.
With `PathTracer=1`, a settled leg with no completed sample fails the capture.

`MoveHalfway=1` captures moving entities at the far end of the motion loop. Pair it with
`MoveStop=6` to check the same pose after the static cache takes over. Non-Dist perf reports
include `meshListsPerFrame`, averages from SceneRenderer's mesh lists excluding shadow and
full-screen passes.

It waits until `LUX_GOLDEN_FRAME` frames have passed **and** asset streaming has been idle for
`LUX_GOLDEN_IDLE_FRAMES`. It then reads back `SceneRenderer::GetFinalPassImage()` inside a
`Renderer::Submit` lambda and writes `<name>.lximg` (a 32-byte header plus raw texels). After that
it renders `LUX_GOLDEN_PERF_WARMUP` frames (30) untimed, since the readback blocks the queue, then
averages `<name>.perf.json` over `LUX_GOLDEN_PERF_FRAMES`, writes `<name>.status`, and closes the
editor. A timed frame where asset streaming restarted is dropped and counted (`lostReadinessFrames`);
after four times the wanted frames the run ends anyway with `complete: false`. Besides the means,
`perf.json` records `frameStats`/`gpuStats` (mean, median, p95, p99, min, max, stddev), each pass's
`frames` (how often it ran), and how the numbers were taken: `build`, `gpu`, `vsync`, `readyAfterFrames`,
`idleFramesRequired`, `warmupFrames`. `golden_run.py` prints medians and warnings per run, and `--compare`
prints the GPU median per capture, flagging pairs taken on a different GPU, build or resolution, or
incomplete. Thumbnail rendering in the Content Browser is paused for the whole capture
(`ContentBrowserPanel::SetThumbnailWorkPaused`). `LUX_GOLDEN_OPTIONS` (e.g. `SSR=0,Bloom=0`) overrides individual renderer options.
`Quality=T` (0 Low to 4 Cinematic) puts every quality category at tier T with
`SceneRenderer::ApplyQualityPreset`, before the other options, so they still override it.
`Select=<entity name>` selects that entity once, so the capture shows its selection outline.
`MoveEntities=N` moves the first N static-mesh entities (by UUID) around a 16-frame loop every frame
and captures only on a frame at the loop's start, so the image must match the unmoved capture while
the perf frames exercise the changed-mesh path. `MoveStop=K` (with `MoveEntities`) stops them at the
loop's start once the capture could happen and captures K frames later, inside the renderer's
settle window (`StaticShadowCasterStableFrames`), so a caster that just stopped must still cast its
shadow (golden variant `settling`). Besides the passes, `perf.json` lists three CPU stages recorded
with `SceneRenderer::RecordStageCPUProfile`: `RenderSceneSync` (the mirror sync,
carried in `FrameRenderPacket::MeshSyncMs`), `SubmitRenderScene` and `FlushDrawList`. Stages enclose
pass zones, so they are not added to `sceneRendererCpuMs`.

Drive it with the scripts, not by hand:

```bash
python3 tests/rendering/golden_run.py --label before --features          # capture (Release by default)
python3 tests/rendering/golden_run.py --label after --features
python3 tests/rendering/golden_run.py --compare before after              # per-capture PASS/FAIL + diff PNGs
python3 tests/rendering/golden_compare.py a.lximg --to-png a.png          # look at one capture
python3 tests/rendering/threading_ab.py                                   # build, then Single vs Multi
```

- **Play/audio verification:** `--play` (or `scripts/Lux-GoldenRun.ps1 -Play`) uses the normal
  editor Play/Stop lifecycle. It additionally requires a ready Soundwave snapshot, completed source
  solves, nonempty render geometry and at least one live audio source. Before capture,
  it compares the smoothed gain with Scene's applied value (`CheckedSources` in the report). It rechecks once at completion, retaining the running Scene through
  verification/StopPlay, so later movement or preparation failures cannot pass using initial readiness. `<name>.audio.yaml` records the UUID/name, gains, path counts and geometry
  counts (logical/stored/inert triangles and mesh instances); the runner requires a fresh nonempty artifact. This verifies the current CPU reference
  path only. Moving gameplay is not an image-determinism baseline; normal image captures stay in
  Edit mode. Play must not poll/wait on a worker/GPU to make a capture ready; normal frames advance.
  With the authored Compare Engine Ray option, audio evidence also records oracle/direct float
  bits, endpoints, work/path limits and the strongest opening route; a missing oracle fails capture.
  `tests/audio/run_scene_acoustics.py` uses this path for isolated Sponza corner, off-axis
  doorway, closed-portal and direct-only controls. It copies generated model/material inputs and
  verifies originals are unchanged. Capture fixture projects are excluded from recent-project
  history. Its short Debug captures establish correctness, not frame-budget performance.
- **Scenes:** `Benchmark` by default; `--scenes Benchmark,RenderFeatures` adds the render-features
  scene (area-light slots over glossy strips, glass in front of a grid wall, bright emitters), which
  `python3 scripts/GenerateBenchmarkScenes.py --scene features` regenerates without touching Benchmark.
- **Captures live in `bin/golden/<label>/`** and are never committed.
- **Validation counts only exist in Debug captures** (`--config debug`, plus `--sync-validation`
  for synchronization validation). `summary.json` and `validation.txt` list them, and a comparison
  fails on any validation ID the reference set did not have.
- **Check determinism first.** Two captures of the same build must compare clean before a
  comparison across builds means anything. If they don't, find what still varies (automatic
  exposure is warned about, for example) and pin it in the capture. Never loosen the tolerance to
  hide it. Two captures can each be stable and still differ from each other. That pattern usually
  means an ordering decided by heap addresses. The transparent pass draws in the order of its sort
  keys, without a depth sort. Until 2026-10-16 its material key was the `Material` pointer, so
  Benchmark's two glass materials swapped blend order between runs. A sort key that changes what is
  drawn must come from a stable ID such as an asset handle.
- **A TIMEOUT with the editor sitting on its startup scene means it never saw `LUX_GOLDEN_DIR`.**
  The capture and `LUX_THREADING_POLICY` read the process environment through
  `FileSystem::HasEnvironmentVariable`. On Windows that helper used to read only the persistent user
  variables in `HKCU\Environment`, so until 2026-10-16 every scripted capture there timed out and
  `--threading` was ignored. A working run logs `[GoldenCapture] scene '…'` right after startup.
- **Perf numbers come from script-launched windows, so they are unfocused.** Compare them only with
  other script-launched runs (see "Present mode" below). `<name>.perf.json` averages the whole
  main-loop iteration (`frameMs`), GPU, main- and render-thread work, and every pass.
- **`--threading single|multi` forces the editor's threading policy** for those launches through
  `LUX_THREADING_POLICY`, without touching the user's setting. `threading_ab.py` builds (Windows:
  `Win-GenProjects.py --last`, then MSBuild), captures both policies alternately (`--runs`, default
  3), and prints per-scene medians plus an image comparison between the two.

---

## Resource states

Every GPU access needs its resource in the right state (layout + access). NVRHI's automatic
barriers are off for every `RenderCommandBuffer`, and the renderer's `ResourceStateTracker`
(`Renderer/RHI/`) places the barriers: it works out each transition (before and after state, per
run of subresources) and `NRIBarrierEmitter` records them as NRI barriers, batched until the
tracker commits. Each state's access, layout and stages are NVRHI's Vulkan ones, except that the
copy states wait on all commands (NRI's `COPY` stage covers copies only, not clears and fills).

The model:

- **Resting states.** Every resource has one, the state it is in whenever no command buffer is
  open, fixed when it is created: the desc's `keepInitialState` initial state (`ImageUsage::Texture`
  → `ShaderResource`, `Attachment` → `RenderTarget`/`DepthWrite`, `Storage` → `UnorderedAccess`,
  vertex/index buffers → `VertexBuffer`/`IndexBuffer`, GPU-only storage → `UnorderedAccess`,
  swapchain images → `Present`). A texture is created undefined. `NRITexture::Create` records its
  first transition in the upload batch (`UploadContext::InitializeTexture`), which is submitted
  before any command buffer that could use it. A swapchain image's first transition runs on
  graphics in the same submission that waits for its first acquire. The tracker names a resource
  by its tracked description (`NRITexture`/`NRIBuffer::GetTracked`, `ImageInfo::Tracked`,
  `RHISwapChain::GetCurrentTrackedBackBuffer`), whose handle is the NRI texture or buffer.
  CPU-visible buffers are untracked. Each `RenderCommandBuffer` owns a tracker; resources enter it at
  their resting state and `RT_End` returns them there.
- **Where requirements come from.** NRI passes, draws and dispatches require what they bind:
  `RT_BeginNRIRenderPass` the attachments (`RenderTarget`, `DepthWrite`) and the pass's sets,
  `RT_BeginNRIDraw` the draw's set 0 and its vertex, index and indirect buffers, and
  `RT_BeginNRIDispatch` the dispatch's sets. A set's resources are its `DescriptorSetUses`, recorded
  by its owner while it writes the set (SRV → `ShaderResource`, UAV → `UnorderedAccess`, constant
  buffers), with the subresources NVRHI's binding sets required. Change detection is NVRHI's: a
  binding is re-required when it changes, after a copy/clear/write, when the bind point switches
  between graphics and compute, and always for sets with storage uses (which is what places UAV
  barriers between dispatches). Code that touches a resource outside a pass, draw or dispatch
  requires it first: `RT_RequireTextureState`/`RT_RequireBufferState` for copies, clears and
  writes, and `RT_TransitionTextureState`/`RT_TransitionBufferState` + `RT_CommitBarriers` for
  transitions the code always needed (mip chains, compute → indirect).
- **Readbacks** (`ReadbackTexture`, `Renderer/TextureReadback.h`: `Image2D`/`TextureCube::
  CopyToHostBuffer`) require the texture as `CopySource`, record `CmdReadbackTextureToBuffer` into a
  HOST_READBACK buffer, add a global barrier into host reads (the tracker has no host state, and a
  fence wait alone does not make device writes visible to the host), submit, and wait with
  `RenderCommandBuffer::RT_WaitForCompletion` (an NRI fence signalled after the submission). Rows
  come back tightly packed.
- **Bindless descriptor tables** are untracked, as in NVRHI (their group records no uses); material
  textures are in their resting `ShaderResource` state whenever a command buffer starts or ends.

**Never write a barrier by hand — ask the command buffer's tracker.** Copies and clears record
through NRI after their requirements, inside `RT_BeginNRITransfer` (`§ NRI device`), which commits
them. The one exception is the readbacks' barrier into host reads, a state the tracker does not
have. NRI validation (Debug) checks every barrier's access against the resource's usage.

---

## NRI device

Lux creates the `VkDevice` (`VulkanDevice`), and `RHIDevice::Init`
(`Renderer/RHI/RHIDevice.h`) wraps it with `nriCreateDeviceFromVKDevice`, so Aftermath and the Tracy
context see the same device NRI drives.

- **NRI reads feature support from the physical device, not from what Lux enabled** (Vulkan has no
  query for enabled features). Extension-backed features are safe: NRI only queries an extension's
  feature struct when the extension is in the list Lux passes. Core features are not: NRI uses
  Vulkan 1.3 `synchronization2` and 1.4 `maintenance5`/`maintenance6`/push descriptors on its own
  whenever the GPU has them. So `VulkanDevice::createDevice` enables every core feature NRI
  can use implicitly (and the 1.1/1.2 bits the descriptor work will need) whenever supported, and
  the KHR extensions on 1.3 devices. **Do not use an NRI `DeviceDesc` feature that
  `VulkanDevice` does not enable**; add it there first.
- **Depth-clamped shadows.** Device creation enables the queried core `depthClamp` feature.
  Directional-shadow pancaking requests this raster state; NRI cannot enable a feature on the
  Vulkan device Lux already created. The SPIR-V input parser also permits a final operand-free
  instruction without indexing past its vector (including with Debug checked containers).
- **Extensions NRI expects in pairs.** NRI creates its own devices with some extensions together
  and loads their functions as if they always were: with `VK_KHR_ray_tracing_pipeline` it loads
  `vkCmdTraceRaysIndirect2KHR` from `VK_KHR_ray_tracing_maintenance1`, and `nriCreateDeviceFromVKDevice`
  fails when that is missing. `VulkanDevice` enables maintenance1 (and its features) with the
  ray-tracing extensions, and leaves the pipeline extension off on a device without it. That device
  can still use the ray-query path. Mesh-shader statistics need `meshShaderQueries` (enabled when supported;
  fork patch LUX-2). Check `DeviceVK::ResolveDispatchTable` before enabling a new extension.
- **Surface extensions.** The fork loads a platform's surface function only when its instance
  extension is enabled, and NRI's swapchain calls the `get_surface_capabilities2` queries without
  checking that they loaded. `VulkanDevice` therefore requires
  `VK_KHR_get_surface_capabilities2` with a window, and `VK_KHR_xlib_surface` on X11, where GLFW
  enables only `VK_KHR_xcb_surface`.
- **One queue lock.** Every NRI `QueueSubmit` and `QueuePresent` holds
  `RenderCommandBuffer::LockQueue`, which also orders them against the cross-queue waits added for
  the next submission.
- **Swapchain** (`Renderer/RHI/RHISwapChain`, NRI migration Phase 14). Each window's swapchain (the
  main window, every ImGui platform window, the runtime player) is an NRI `SwapChain`, which owns
  the surface. `GetNRIWindow` (`Core/Platform/<OS>/<OS>NativeWindow.cpp`) gives NRI the HWND, or
  the Wayland or X11 handles, and only those files include the window-system headers.
  - **Size and format:** the window's framebuffer size, skipped at 0x0. NRI snaps it to the
    surface's extent. The format is NRI's `BT709_G22_8BIT`: 8-bit UNORM in the sRGB color space,
    RGBA before BGRA, so anything drawn to the back buffer takes its format from
    `GetNRIColorFormat`.
  - **Semaphores:** a ring of acquire semaphores, `max(images, maxFramesInFlight + 1)` long, so
    one is reused only after the frame that waited for it completed; one present semaphore per
    image. The first graphics submission targeting a freshly acquired image waits on the acquire
    semaphore. On the first acquire of each image, this submission also prepends a pre-recorded
    transition from undefined to `Present`. The swapchain owns that transition separately from
    the shared upload batch.
  - **Out of date:** NRI returns `OUT_OF_DATE` from an acquire or present without logging it (fork
    patch LUX-3), and the swapchain flags `NeedsRecreate`. `Window::ProcessEvents` rebuilds the
    main window's; `ImGuiLayer::End` rebuilds a platform window's. NRI reports a suboptimal
    swapchain as success, so a resize is caught by the size callbacks.
  - **Presenting queue:** NRI presents from the queue that created the swapchain, the graphics
    queue, so with a window `FindQueueFamilies` picks a graphics family that can present.
- **Errors.** NRI messages go to the log as `[NRI] …` under the `Renderer` tag. An NRI error breaks
  into the debugger in Debug, like a failed assert, and only logs otherwise. NRI validation is on in
  Debug.
- **NRI owns GPU memory** (Phase 8). Every texture and buffer is an `NRITexture` / `NRIBuffer`
  (`Renderer/RHI/RHIResources.h`): an NRI committed resource described by an `RHITextureDesc` /
  `RHIBufferDesc` (Phase 15): NRI formats (`Utils::NRIFormat` for image formats), usage flags and
  a resting state. Attachments are EXCLUSIVE (DCC), other textures CONCURRENT, as NRI validation
  requires; a buffer's memory comes from `Access` (Write → HOST_UPLOAD, Read → HOST_READBACK, else
  DEVICE). Rules:
  - **Create GPU resources only with `NRITexture::Create` / `NRIBuffer::Create`.**
  - **CPU writes go through `NRIBuffer::Map`/`Unmap`** (CPU-visible buffers only).
    GPU-side writes are NRI copies from staging memory (`§ Batched resource uploads`). `Map` never waits for
    the GPU, unlike NVRHI's `mapBuffer`, which waited for copies that used the buffer. A readback
    buffer must be mapped only after the fence of the copy into it.
  - **Destruction is the owner's job**: destroying or reassigning an `NRITexture`/`NRIBuffer` frees
    the NRI resource and its views through `Renderer::SubmitResourceFree`. A raw `nri::Texture*`
    or `nri::Buffer*` keeps nothing alive, so nothing may use one after its owner is gone.
- **Descriptors** (NRI migration Phases 9 and 12):
  - **Pipeline layouts**: one per `RHIShader`, built from its reflection when its input
    declarations are (`CreateDescriptors` → `GetNRIPipelineLayout`):
    - register space = set number;
    - one NRI set per non-empty set (`GetNRISetIndex(set)`, `k_NoNRISet` for an empty one);
    - all stages;
    - set 4 is the shared bindless range;
    - push constants are root constant 0.

    A material's set can be bound in a pipeline's layout when `RHIShader::IsNRISetCompatible`:
    the same ranges (and, for set 0, the same root constants).
  - **Descriptor sets**: a `DescriptorSetGroup` (`RHI/DescriptorSetGroup.h`) is a pool holding
    one set per frame in flight, and what each set accesses (`DescriptorSetUses`, for the barrier
    tracker). It is written while it is built and **never rewritten**.
    `DescriptorSetManager::BakeSet` replaces the set's group on every bake, and the old group is
    freed through the GPU deletion queue. `InvalidateAndUpdate` rebakes a set when an input's NRI
    resource (buffer, texture or sampler descriptor) differs from the one it was baked with.
    Each `BindlessTextureTable` keeps one group and writes a frame's set only while no frame in
    flight reads it (`RT_GetDescriptorSet`).
  - **Views**: `NRITexture::GetNRITextureView(key)` and `NRIBuffer::GetNRIBufferView` are an
    on-demand cache keyed per resource, like NVRHI's own view cache. They are destroyed with the
    resource. A `Sampler` owns its NRI descriptor (`GetRHIDescriptor`).
  - **No combined image samplers.** NRI has none, so shaders declare `texture2D` plus a `sampler`
    and combine them at the sample (`sampler2D(u_Tex, r_Sampler)`). Reflection logs an error for a
    combined `sampler2D` uniform.
- **Command buffers and submission** (NRI migration Phase 13). A `RenderCommandBuffer` records into
  NRI command buffers from its `CommandBufferPool` (`Renderer/RHI/`): one per frame-in-flight slot
  to start with, each with its own allocator, reused once the GPU has finished its last submission
  and grown, like NVRHI's command lists, when all are in flight. `RHIQueueTimeline` submits under
  `RenderCommandBuffer::LockQueue` and keeps one NRI timeline fence per queue: a submission's value
  is what `GetLastExecutionInstance` returns, what `Renderer::QueueWaitForCommandList` makes another
  queue wait for (added waits go with that queue's next command buffer submission, not with the
  upload batch flushed ahead of it), what `RT_WaitForCompletion` blocks on, and what frame pacing
  (`Renderer::RT_BeginFrame`, `RHISwapChain::Present`) waits for. A binary semaphore wait is
  passed with the submission that needs it. `RenderCommandBuffer::RT_Submit` submits back-buffer
  work through `RHISwapChain::RT_Submit`, which supplies the acquire wait and any initial image
  transition. If a frame did not submit back-buffer work, the present submission handles both and
  signals the present semaphore. A queue the device does not have (no dedicated compute family)
  records on graphics.
  Device selection requires the primary graphics family to support compute and presentation
  (presentation is omitted for headless devices). Dedicated compute/transfer families are
  optional and remain absent in NRI when unavailable; they are never aliases of graphics.
  Candidate-device queue discovery is local and publishes only the selected device's indices.
- **Recording.** Every draw, dispatch, barrier, copy, clear, upload, readback, query and marker is
  recorded with NRI (NRI migration Phases 9-13).
  - **Segments.** `RenderCommandBuffer::RT_BeginNRISegment` / `RT_EndNRISegment` hand out the open
    command buffer for raw NRI recording. A segment starts with the pending barriers committed.
  - **The NRI objects.**
    - Every `Pipeline` has an NRI pipeline (`GetNRIPipeline`), built from its specification for the
      target framebuffer's attachment formats and sample count; a shader with a mesh stage makes a
      mesh-shader pipeline. `PipelineCompute` has a compute one.
    - Every framebuffer has NRI attachment views (`GetNRIColorAttachment`/`GetNRIDepthAttachment`,
      rebuilt by `RT_Invalidate`); there is no NVRHI framebuffer, and a sampler is only its NRI
      descriptor.
    - Meshes have meshlet sets (`MeshSource::RT_GetOrCreateMeshletSet`).
  - **Passes.** `Renderer::BeginRenderPass` (and the meshlet pre-depth pass) open an **NRI render
    pass** (`RenderCommandBuffer::RT_BeginNRIRenderPass`):
    - its clears become load ops;
    - the pipeline, layout, viewport, line width, shading rate and the pass's sets are bound once
      per rendering scope;
    - the draws (`Renderer::RT_DrawIndexed` / `RT_DrawMeshTasks`, through `RT_BeginNRIDraw`) bind
      only set 0, the vertex and index buffers and the root constants, and repeats are skipped.
    - **variant pipelines switch inside the pass, without splitting it.**
      `Renderer::SwitchRenderPassPipeline` (`RT_SwitchRenderPassPipeline`, through
      `RenderCommandBuffer::RT_SwitchNRIRenderPassPipeline`) replaces the open pass's pipeline,
      layout and sets with a pass's sets and either its own pipeline or a variant built on the same
      shader. The attachments, viewport and scissor stay. The new sets are required at the switch,
      and any barrier they need is committed by the next draw. A variant must render to the open
      pass's attachment formats, which is all a dynamic-rendering pipeline depends on, so one
      variant serves every pass of that format.
  - **Dispatches.** `Renderer::DispatchCompute` binds the pass's sets and the material's at set 0
    through `RT_BeginNRIDispatch`, inside a segment.
  - **Copies and clears** (NRI Phase 13) record inside `RT_BeginNRITransfer`, which closes an open
    rendering scope and opens a segment: `Renderer::CopyImage` and `Texture2D::CreateFromSRGB` are
    `CmdCopyTexture` (`CopySource` → `CopyDest`), and buffer zero-fills are `CmdZeroBuffer`
    (`CopyDest`). `Renderer::ClearImage` clears one mip of a storage image through a
    `StorageImageClear`: NRI clears storage only through a view held by a bound descriptor set
    (`CmdClearStorage`), so the clear owns a one-set group with that view, built once, and binds
    it with a shared one-set compute layout (`StorageImageClear::Init`). The image is cleared in
    `UnorderedAccess`. A clear keeps the texture it was built for: owners rebuild it with the
    image's other views (resize, re-aliasing). Non-storage images have no clear; attachments clear
    through their pass's load ops.
  - **Rendering scopes split for work that cannot record inside them.** These close the scope
    first: dispatches, copies and clears (`RT_BeginNRITransfer`), and `RT_CommitBarriers` with
    barriers pending. The next draw reopens it, with the attachments loaded and the pass state
    rebound. That is NVRHI's implicit render-pass splitting made explicit. Barriers a draw needs are
    committed between two scopes (`ResourceStateTracker::HasPendingBarriers`). Debug markers
    (`CmdBeginAnnotation`) and timer queries (timestamps) are legal inside a scope and do not close
    it. In Debug, every split is reported once per pass and reason (`NRI render pass
    '<pass>' (<command buffer>) is split by <reason> inside it`): the inside-rendering audit. Each
    split stores and reloads the attachments, so a reported command belongs before the pass or
    after it.
  - **Skipped work.** A pass, draw or dispatch NRI cannot record is skipped, logged once per
    pipeline or shader as `'<pass>' is not rendered: <reason>`; a pass that does not open skips its
    draws. Read-only depth, 3D attachments, triangle fans and stencil are among the reasons (Lux
    uses none of them).
  - **The line-width exception.** NRI has no line-width state. The fork's LUX-1 patch makes it
    dynamic on line pipelines, and `RenderCommandBuffer::RT_OpenNRIRendering` sets it with the one
    raw `vkCmdSetLineWidth` in the renderer.
- **ImGui** (`ImGuiRenderer::RenderToSwapchain`). The UI and the platform windows draw into their
  swapchains through an NRI render pass.
  - **Textures are `Image2D`s**, the font atlas included, registered with a resolved subresource
    range. Each draw samples a one-layer 2D view of that range.
  - **Per frame slot:** host-visible vertex and index buffers written through `NRIBuffer::Map`, and
    descriptor pools reset when the slot comes round again. A full pool is skipped (counted, so
    NRI never reports it exhausted), and the next one doubles in size.
  - **Every drawn image is required before the pass opens**, so the pass never splits; its sets
    record no uses.
  - **Pipelines are per swapchain format.** The main window's is made in `Init`; a platform window
    of another format gets its pipeline when first drawn.
  - **A frame the UI cannot be drawn into** (no pipeline, view or set range, logged once; or a
    failed geometry upload, logged by the buffer's creation) still waits for the swapchain acquire,
    and presents what the back buffer holds.

---

## Raw Vulkan outside `Platform/Vulkan/`

`Platform/Vulkan/` is the only place that talks Vulkan: `VulkanDevice` (instance, device, queues,
the device NRI wraps), `VulkanGPUProfiler` (Tracy's context), `Debug/` (Aftermath) and
`ShaderCompiler/` (the SPIR-V toolchain). Everything else goes through NRI. The exceptions, each
with its reason; add to this list rather than growing it silently:

| Where | What | Why |
|---|---|---|
| `Core/Window.cpp` (`CreateRHIDevice`) | `VkInstance`/`VkPhysicalDevice`/`VkDevice` casts | Hands Lux's device to `nriCreateDeviceFromVKDevice` |
| `Core/Window.h` | `#include <vulkan/vulkan.h>` before GLFW | GLFW declares its Vulkan functions (`glfwGetPhysicalDevicePresentationSupport`) only when Vulkan is included first |
| `Renderer/RenderCommandBuffer.cpp` | `vkCmdSetLineWidth` on the native command buffer | NRI has no line-width state (fork patch LUX-1; D15) |
| `Renderer/RenderCommandBuffer.{h,cpp}` | `VkCommandBuffer` for `TracyVkCollect` / `tracy::VkCtxScope` and `Aftermath::SetCheckpoint` | Tracy's and Aftermath's APIs take the native command buffer |
| `Renderer/RHI/RHITypes.cpp` | `static_assert`s on `VkDrawIndexedIndirectCommand` and `VkDescriptorBufferInfo` | The GPU reads indirect draws in that layout; reflection files store the old descriptor-info layout |

## Validation errors are bugs

Vulkan validation output (`VulkanDevice::vulkanDebugCallback`) is not noise. A validation
error means a real object-lifetime, layout, or synchronisation mismatch that will manifest as a
crash or corruption on some driver even if it renders correctly on yours.

- Do not silence, filter, or `#ifdef` away a validation message to make a log quiet.
- Fix the underlying mismatch: image layout, descriptor lifetime, pipeline/renderpass compatibility,
  or missing barrier.
- For frame-indexed storage buffers, pass the `StorageBufferSet` to
  `PipelineCompute::BufferMemoryBarrier`; it resolves `RT_Get()` when recording, just like the
  descriptor sets. Main-thread `Get()` may select a different buffer. Indirect draw consumers need
  `ResourceAccessFlags::IndirectCommandRead` (`ResourceState::IndirectArgument`), not a shader-read
  state; the barrier is an `RT_TransitionBufferState` on the command buffer's tracker.
- GPU-written storage (including mesh-culling visible indices, indirect arguments and
  `ObjectIndexes`, which the early mesh cull writes) must use `GPUOnly = true`. CPU-visible buffers have no tracked state (their `TrackedBuffer` is marked
  `Untracked`, with no resting state), so no barrier can protect them; CPU initialization
  of GPU storage goes through `UploadContext::WriteBuffer` in the upload batch, or
  `RenderCommandBuffer::RT_WriteBuffer` in a command buffer.
- **Main-view cull groups (GPU LOD).** With GPU-driven rendering on and the mesh-shader prepass not
  in use (`SceneRenderer::CanUseGPUCullGroups`), every proxy instance joins a `CullGroup` keyed by
  mesh, submesh and (transparent only) material key, with `MeshKey::GPUCullGroup` set. The CPU does
  no main-view culling or LOD for them; groups persist across frames and are rebuilt only when the
  submitted scene's change list or the submit-cache epoch moved. `FlushDrawList` expands each group
  into one draw per LOD (`ExpandCullGroupDraws`) with its own visible range and indirect args, and
  `MeshCulling.glsl` picks each instance's LOD with `SelectStaticMeshLOD`'s metric. **Edit the LOD
  metric in both places**, or the GPU and CPU paths pick different LODs. An early dispatch of the same
  shader (frustum and LOD, no HZB, `EarlyPass`) writes the depth prepass's instances into
  `ObjectIndexes`; the prepass draws cull-group draws indirect from it, so prepass and G-buffer
  agree on every instance's LOD (the G-buffer depth-tests EQUAL). Selection outlines, shadows and
  non-proxy submissions keep the CPU path. `MeshCullDrawData` is three `uvec4` per cull draw and
  mirrors the shader's block. **The LOD metric lives in `Include/GLSL/MeshLOD.glslh`**, shared by both
  cull shaders.
- **Raster variants are part of the draw key.** `MeshKey::TwoSided` and `MeshKey::AlphaMasked` come
  from `MaterialScene::ResolveRasterState`, the resolution that also builds the material's GPU row,
  so a bucket's pipeline matches the material data its shaders read. Both the CPU buckets and the cull
  groups set them. The prepass has four pipelines: its own depth-only `PreDepth` and its no-cull
  variant, and `m_PreDepthMaskedPass`'s alpha-testing `PreDepth_Masked` and its no-cull variant,
  picked by `GetPreDepthPipelineSortKey`. On 2026-10-21 (Release, 1280×720 golden captures, medians
  of 3) the depth-only split cut `PreDepthPass` from 0.936 to 0.916 ms on Benchmark and from 0.061 to
  0.038 ms on FMODDemo, with pixel-identical images. The mesh-shader prepass keeps one alpha-testing
  shader for every draw. A two-sided material's prepass and G-buffer draws use `m_PreDepthTwoSidedPipeline`
  and `m_GeometryTwoSidedPipeline`, which do no culling. Those two must stay in step, because the
  G-buffer depth-tests EQUAL against the prepass. Draws sort by pipeline (`PassSortKeys`), so a pass
  switches pipeline at most once per variant. `GBuffer_Static` flips the normal and tangent frame on
  back faces (glTF's double-sided rule); a culling pipeline never draws one. A two-sided transparent
  records each draw twice: through `m_TransparentBackFacesPipeline`
  (`PipelineSpecification::FrontFaceCulling`), then through the default pipeline, so its far side
  blends in first. Its sort keys are unchanged, so blend order between materials does not move, and
  `LuxPBR_Transparent` flips the normal on back faces too. A Cutout caster's shadow
  draws (`AlphaMasked`) switch, inside whichever cascade or spot-atlas pass is open, to
  `m_ShadowMapMaskedPass` / `m_SpotShadowMaskedPass`. Those passes are never begun: they hold the
  alpha-tested `DirShadowMap_Masked` / `SpotShadowMap_Masked` pipelines and their sets (the
  material table, bindless textures and `r_MaterialSampler`). Every other caster keeps the
  depth-only shadow shaders, which have no fragment work. A masked shadow depends on its material,
  so its static-cache hashes include `MaterialScene::GetAssetRevision`, and a material edit
  re-renders the static shadow caches. The mesh-shader prepass matches the classic one: its fragment
  stage alpha-tests with the same UVs and mip bias, and two-sided draws switch to
  `m_PreDepthMeshletTwoSidedPipeline` (its task stage never cone-culls). Mesh shaders are off by
  default (the sample project turns them on): they also draw the G-buffer and the shadow maps (`*_Meshlet.glsl`,
  sharing `MeshletTask.glslh`), with identical images, but the frame was no faster on an RTX 4070 Ti (median ms off
  → on at 1920x1080: Benchmark 3.26 → 3.42, 40 copies of Sponza 4.99 → 5.31, 40,000 primitives 5.52 → 5.43).
  Frames with skinned proxies, merged draws or a depth, opaque or shadow bucket without meshlets use indexed draws
  (`SceneRenderer::UsesMeshlets`). There are no skinned pipeline variants: skinning is a
  separate compute pass (next bullet), and the unused `*_Anim` and `LuxPBR_*` shaders were deleted with
  the packed vertex.
- **Skinned meshes are skinned once, then drawn like static ones.** An entity with a `SkeletonComponent`
  on a mesh that carries skin data (`MeshSource::HasSkin`) becomes a skinned proxy (`StaticMeshRenderProxy::
  IsSkinned`, its palette in `SkinPalette`, hashed in `SkinPaletteHash`). When its rigged submeshes are
  submitted (`SubmitStaticMeshInternal`), `GetSkinnedMeshIndex` registers the proxy once per frame, and a
  "Skinning" graph pass (declared first, so before every pass that draws) runs `Skinning.glsl`, one
  dispatch per proxy, over the mesh's `GetSkinSourceBuffer` / `GetSkinInfluenceBuffer` (storage copies
  built with the render geometry, 60 bytes per vertex) and the frame's palettes (`m_SBSSkinPalette`),
  writing every proxy's skinned copy back to back in `m_SBSSkinnedVertices` (a storage buffer that is also
  a vertex buffer: `StorageBufferSpecification::VertexBuffer`). The depth, shadow, G-buffer, transparent
  and selection draws then bind that buffer, at the proxy's byte offset
  (`StaticDrawCommand::SkinnedVertexBase`, `IndexedDraw::SkinnedVertices`, `NRIDrawBindings::
  VertexBufferOffset`), so the unchanged pipelines, index buffers, LODs and attribute stream all keep the
  mesh's own vertex numbering. The rules a skinned proxy lives by:
  - Its rigged submeshes are **never in the GPU cull groups**. Each is one CPU-bucketed draw keyed by the
    entity (`MeshKey::MeshHandle` is the entity's UUID, so none shares a bucket), culled by the main
    view's CPU test and the GPU cull pass like any other CPU-bucketed draw. Unrigged submeshes of the same
    entity stay in the groups.
  - **`coveredByCullGroups` must return false for it.** With the groups kept between frames the renderer
    skips every proxy it believes the groups already draw; a skinned proxy is not in them, so without
    that the entity drew for a few frames and then vanished.
  - It is **always a moving shadow caster** (`dynamicShadowCaster`), and the pose hash is mixed into the
    shadow caster hash (`StaticDrawCommand::SkinPoseHash`), so the dynamic shadow maps re-render when the
    pose changes and not otherwise. A skinned caster never reaches the static shadow cache.
  - Its GPU scene row is the entity's world transform alone (`RebuildStaticMeshGPUInstances`), and its
    bounds are every palette matrix applied to the mesh bounds, unioned.
  - A frame with a skinned proxy uses the classic draws: the meshlet passes read each mesh's
    own vertices.
  - It draws unskinned (with the node transform) until its mesh, skeleton and palette exist; a bone the
    skeleton lacks gets the identity.
  `(set, binding)` 49-52 of set 1 belong to `Skinning.glsl`.
- **A mirroring entity transform is a raster variant too.** `MeshKey::Mirrored` is set when the
  entity's world transform has a negative determinant (`SubmitStaticMeshInternal`). Its draws take
  pipelines with `PipelineSpecification::Mirrored` (clockwise front faces), so culling and
  `gl_FrontFacing` see the sides as authored: `m_PreDepthMirroredPipeline`,
  `m_PreDepthMaskedMirroredPipeline`, `m_PreDepthMeshletMirroredPipeline`, `m_GeometryMirroredPipeline`,
  `m_GeometryTwoSidedMirroredPipeline`, `m_TransparentMirroredPipeline` and
  `m_TransparentBackFacesMirroredPipeline`. A mirrored two-sided prepass draw uses the plain two-sided
  pipeline (depth has no front). Shadow and selection pipelines do not cull, so their keys never set
  it. A mirrored transparent switches per draw and keeps its sort key, so blend order does not move.
  Kept cull groups record each grouped proxy's mirroring (`m_CullGroupPrimitiveMirroring`); a move
  that flips it rebuilds them. A mirrored *submesh placement* needs none of this: the importer gives it
  reversed indices.
- **Vertex input follows the shader.** `Pipeline` reads the vertex shader's SPIR-V entry-point
  interface (`Utils::GetVertexInputLocations`) and declares only the layout locations it reads,
  keeping every location number and stream stride. Depth-only shaders read the position alone, so
  they no longer fetch the tangent frame and UV. An input it cannot size (a matrix or array) keeps
  every attribute.
- **Shadow cull groups.** Grouped casters use separate `ShadowCullGroup` entries for moving and
  static instances of a submesh. The groups rebuild when a static caster moves or a moving one
  settles after `StaticShadowCasterStableFrames` syncs. Moving records occupy the first
  `m_DynamicShadowCullDrawCount` slots. A static cache hit dispatches only that prefix. A miss
  dispatches all groups. The dynamic overlay also refreshes once when the last moving group leaves.
  Skinned and ungrouped instances keep CPU visibility lists. `ShadowCulling.glsl` appends each grouped instance to its
  (cascade or spot atlas, LOD) slot, testing the CPU's own `Frustum` planes (packed after the cull
  records) and the tiny-caster cull of `ShouldCullTinyDirectionalShadowCaster`. Both shadow layers
  draw those slots indirect. These casters are not in `CalculateShadowCasterHashes`: the static caches
  re-render when the static caster set changes or when what the GPU cull reads from the camera
  changes (`ShadowCullCameraState`: position, tiny-caster pixels per radian, LOD settings). **Edit the
  tiny-caster rule in both places.** The groups are kept on a frame whose only changes are moves of
  proxies outside the static shadow groups that preserve mirroring. A move updates GPUScene rows
  in place. A static caster that starts moving, any other change, or a
  caster due to settle rebuilds them. On a frame with the groups kept, `SubmitRenderScene` skips every
  proxy they cover that is not selected and has not moved within `StaticShadowCasterStableFrames`
  (recent moves refresh the settlement deadline). The Renderer Debugger's GPU
  Scene tab shows this state (`Statistics::RetainedScene`): changed proxies, cached submit entries,
  cull groups kept or rebuilt, static casters, whether the shadow cull ran.
- **Shadow caches.** The directional cascades and the spot atlas are `DEPTH32F` (no stencil) and each
  keeps a static cache image: the shadow map is the static depth plus the dynamic casters drawn over
  it. The cached path copies the cache into the map before drawing dynamic casters. A frame
  without them renders static casters straight into the
  map and copies nothing; the cache is filled from the map the first frame dynamic casters need it.
  The directional state is one bit per cascade (`m_StaticShadowValidCascades`,
  `m_StaticShadowCacheStaleCascades`, `m_ShadowMapStaticOnlyCascades`; the spot atlas keeps bools). A
  new path that writes a shadow map or its cache must keep those true to what the images hold.
- **Directional shadow timing.** During sustained grouped movement, `UpdateShadowDrawTrial`
  compares the smoothed GPU time for shadow culling plus the directional pass after 40 timed
  frames of cached drawing and 40 of combined drawing. Missing timestamps leave the trial
  waiting. Scene changes, resized maps, disabled shadows, changes to static casters and the end
  of grouped movement reset it. Combined drawing dispatches all groups and clears each active
  cascade once. Its depth includes movers, so invalidate the static layers before reuse.
  `ShadowDrawCombined`, `ShadowRestoreDepth` and `ShadowDrawMoving` are nested inside
  `ShadowMapPass`. The spot atlas keeps its existing cache policy.
- **Cascade margin.** `CalculateCascades` fits each cascade 15% wider than its slice of the view, and
  `BeginScene` keeps a cascade's matrix while its cached sphere still covers the slice, so moving and
  turning re-render only the cascades that ran out of margin (cascade 0 often, the far ones rarely).
  A light turning more than ~1.8 degrees, or changed shadow settings, refit all four. The camera
  position is not part of `ShadowCullCameraState` for the cascades; the spot atlas re-renders after
  the camera has moved 2 m, for its casters' LODs.
- PCSS reads its taps from the `RendererData` uniform buffer (`ShadowKernel`), never from a local
  array. Dynamic indexing of a local sample array expands into repeated per-fragment scratch arrays
  on RADV Renoir and can cause a GPU timeout.
  `python3 tests/rendering/run_shadow_shader.py` compiles/validates deferred lighting and checks
  its SPIR-V for these local copies (use `--sdk-bin` if the Vulkan tools are not bundled).
- Nvidia Aftermath GPU crash dumps (`Platform/Vulkan/Debug/Aftermath.{h,cpp}`) are active on NVIDIA
  in Debug and Release, and compiled out of Dist and `--no-aftermath`. The library is loaded at
  runtime, so the engine starts normally without it. A device loss (`DEVICE_LOST` from a queue
  submit, acquire or present) goes through
  `VulkanDevice::ReportDeviceLost`, which waits for the dump, logs its path and aborts.
  Dumps go to `<log directory>/GPUCrashDumps/`, with the last `RT_BeginMarker` label per command
  buffer in `.markers.txt` (Vulkan checkpoints store only a pointer, so names are resolved in-process).
  Shaders are registered for address mapping in `RHIShader::LoadAndCreateShaders`.

Known-good debugging recipe for device-lost on scene transitions: drain the GPU before tearing down
per-scene GPU state. Freeing in-flight descriptor pools on a scene switch is a real failure mode this
engine has hit before.

---

## Performance rules

Watch for, and reject in review:

- Pipeline / shader / descriptor-layout creation in a per-frame path.
- Recreating buffers or images every frame instead of resizing on viewport change.
- `std::string` construction or `std::format` per draw call.
- Unbounded growth in a per-frame vector that is never `clear()`ed (or `clear()`ed but never
  `reserve()`d, reallocating every frame).
- A GPU sync point (fence wait, `WaitIdle`) added inside the frame loop to "fix" a race — that is a
  barrier or lifetime bug wearing a disguise.
- Passes that run when their feature is disabled. Gate them so they cost zero.

Use `LUX_PROFILE_*` (CPU) and `Renderer::BeginGPUPerfMarker` / `EndGPUPerfMarker` (GPU) around new
work. `SceneRenderer::PassProfile` / `Statistics` already collect per-pass timings shown in the
Render Stats panel; a new pass should appear there.

### GPU timing has two consumers, from one call

`Renderer::BeginGPUPerfMarker` / `EndGPUPerfMarker` funnel into
`RenderCommandBuffer::RT_BeginTimerQuery` / `RT_EndTimerQuery`, and that pair feeds **both**:

1. the engine's own NRI timestamp queries, read back by the Renderer Debugger's Pass Timings table, and
2. a **Tracy GPU zone**, so the same pass appears on Tracy's GPU timeline.

So wrapping a new pass in `BeginProfiledGPU` is all that is needed — do not add Tracy GPU zones by
hand. The `TracyVkCtx` is a `VulkanGPUProfiler` that `VulkanDevice` owns (created in
`CreateDevice`, destroyed in `DestroyDevice` before `vkDestroyDevice`) and reached via
`GetGPUProfilerContext()`, which may be
null if creation failed; every consumer must tolerate that.

Two rules if you touch this path:

- **A GPU zone may never outlive its command buffer's recording state.** `~VkCtxScope` issues a
  `vkCmdWriteTimestamp`, so a zone closed after `close()` is a Vulkan usage violation. `RT_End`
  therefore force-closes any zone still open before collecting.
- `TracyVkCollect` runs in `RT_End`, outside any render pass and before `close()`.

The queries (NRI migration Phase 13) live in one `QuerySlot` per command list slot: a TIMESTAMP pool
(2048), a PIPELINE_STATISTICS pool (graphics queues, one query per segment) and a HOST_READBACK
results buffer. The slot's first `RT_Begin` of a render frame publishes the slot's previous frame and
resets the pools; every `RT_End` copies what it wrote (`CmdCopyQueries`) and adds a barrier into host
reads. Reading the previous frame then is safe because frame pacing has retired it, which is why
queries need one command list per frame in flight (`Create(0, …)`; others get none, with a
warning). A timer name used several times in a frame reports its total. Recorded queries reference
stable per-name entries. The render thread inserts names and publishes smoothed values under the
same mutex used by main-thread lookups. Scene statistics read their active pass timings as one batch,
so publication cannot interrupt the read. Names absent from a resolved frame retain
their previous timing.
Queued performance markers own their label bytes. Short labels fit inside the render command and long
labels use an owned string.

**Pipeline statistics are counted only on demand.** An open PIPELINE_STATISTICS query serializes
mesh-shader work on NVIDIA: with one open around every segment, the mesh-shader prepass on Benchmark
measured 24 ms against 0.15 ms without (render features plan, phase 8). Segments open the query only
in render frames that took a `RenderCommandBuffer::RequestPipelineStatistics()` (each render frame
takes the request once, at its first segment); the Profiler requests every frame its Pipeline
Statistics section is open, so counting stops however the panel closes. Never time mesh-shader passes
with that section open.

The frame total (`GetExecutionGPUTime`, shown as "GPU" in the viewport HUD and read by dynamic
resolution) is a separate frame-level timestamp pair written in `RT_Begin` and `RT_End`. A frame
that is split mid-way — End, Submit, then Begin again, as the WorldOverlay2D pass does — must resume
with **`Begin(/*continueFrame*/ true)`**. Each segment then gets its own pair (and pipeline
statistics) and the published total is their sum. A plain `Begin()` there starts a new measurement
and the total covers only the tail.

The HUD's "CPU" figure is `max(MainThreadWorkTime, RenderThreadWorkTime)`, and the render-thread
timer includes `Present`'s frames-in-flight wait. On a GPU-bound frame it therefore reads high;
confirm CPU-bound with a sampler or Tracy before optimizing CPU code.

Tracy GPU zones only carry data while a profiler is connected (`TRACY_ON_DEMAND`), and the whole
path compiles out in Dist. Note that Tracy captures record **CPU zones only** unless this context
exists — a capture with zero GPU zones means the context failed to create, not that the GPU is idle.

---

## Object indexes carry a level-of-detail fade

The top byte of an entry in `ObjectIndexes` / the visible list is `MeshCulling`'s crossfade between two
levels of detail (`LODFade.glslh`; `SceneRendererOptions::LODCrossFade`, on by default). Trees (instance flag bit 3) always switch directly.
Directional and spot shadow passes bind RendererData for the same near-tree sway (bit 2) as pre-depth and G-buffer.
The G-buffer vertex, meshlet and masked pre-depth paths rebuild the tangent frame from that swayed surface.
Read an instance
through `GetGPUSceneInstanceIndex` (`Buffers.glslh`), which strips it; never index `GPUSceneInstances` with
the raw entry. A shader that writes depth in the prepass must call `LuxDiscardLODFade`, or both levels
overlap; the G-buffer needs nothing, its depth-equal test follows. Shadows and CPU-submitted draws do not fade.

## Present mode, and why frame rate is not a render-cost question

Measured on Windows/DWM, RTX 4070 Ti, 60 Hz display, windowed editor:

| Present mode | Window focused | Window unfocused |
|---|---|---|
| `FIFO` (VSync on) | refresh (60) | refresh |
| `MAILBOX` | **60 — refresh** | **120 — ~(images-1) x refresh** |
| `IMMEDIATE` | **uncapped** | uncapped |

**MAILBOX does not mean uncapped.** On a composited surface the presentation engine still releases
images on the compositor's schedule, so the frame rate tracks the display while the window is
focused. `IMMEDIATE` is the only mode the spec guarantees will not block on vblank, and is the only
way a windowed surface exceeds the refresh rate. Selected by
`DeviceCreationParameters::preferImmediatePresentMode` (editor: Application Settings → Present Mode),
applied through `Window::SetPreferImmediatePresentMode` on the deferred swapchain-recreate path.
`RHISwapChain` turns the settings into NRI flags: VSync is `VSYNC` (FIFO), IMMEDIATE is
`ALLOW_TEARING`, and MAILBOX is no flag. NRI falls back to FIFO when the surface lacks the mode
(the raw-Vulkan swapchain tried the other uncapped mode first). Never set `ALLOW_TEARING` with
`VSYNC`: NRI would pick FIFO_RELAXED.

Two consequences that cost real debugging time:

- **A frame rate pinned to the refresh rate, or to a clean multiple of it, is a presentation
  ceiling, not a GPU cost.** Lowering quality settings will not move it — that is the diagnostic. Do
  not go hunting in the pass timings until the ceiling is ruled out.
- **Window focus changes the frame rate by 2x.** Any benchmark of a script-launched (therefore
  unfocused) editor window is measuring a different regime than the one users see, and its absolute
  numbers are not comparable to a focused session. Present-mode A/B tests in particular *must* be
  run focused; an unfocused comparison inverted this result once already.

Frame pacing below the ceiling is `Application::SetTargetFrameRate` (editor: Frame Rate Limit), a
deadline-carried sleep-then-spin in the main loop. It can only ever slow the loop down, so a target
above the refresh rate additionally requires `IMMEDIATE`.

---

## Batched resource uploads and the async transfer queue

Buffer/texture constructors record initial-data uploads into **one shared command buffer** via
`Renderer::RecordResourceUpload(record)`, flushed by `Renderer::FlushResourceUploads()` before every
`RenderCommandBuffer` submission. The reason is in the header: a `vkQueueSubmit` per mesh/texture is
a load hitch and contends the graphics queue against the render thread.

The callback gets an `UploadContext` (`Renderer/RHI/UploadContext.h`) and runs synchronously under
the batch lock, so callers may free their CPU data on return, and must not start another upload from
inside it. `WriteBuffer` and `WriteTexture` stage the data, require the destination as `CopyDest`
through the batch's own tracker, and record `CmdCopyBuffer` / `CmdUploadBufferToTexture`
(texture rows are repacked at NRI's row alignment; mips and layers are written one at a time). The
flush returns every resource to its resting state, submits, and retires the staging memory.

**Staging memory** is a `StagingStream` (`Renderer/RHI/StagingMemory.h`): 4 MiB HOST_UPLOAD pages
handed out linearly (larger uploads get a page of their own, a power-of-two multiple of 4 MiB), recycled
through the deletion queue once the frame that submitted their copies completes. Both sizes go back to
a pool (16 small pages, up to 256 MiB of large ones) instead of being freed: freeing one large
host-visible buffer blocks the render thread for 65 to 200 ms on NVIDIA, and a project streaming in its
textures did that once per texture. The batch and every `RenderCommandBuffer`
own one; `RenderCommandBuffer::RT_WriteBuffer` (GPU-only `StorageBuffer::RT_SetData`,
`VertexBuffer::RT_SetData`) stages into the command buffer's stream, retired at `RT_Submit`.
`Renderer::Init` creates the pool's first pages.

When enabled *and* the device has a dedicated transfer queue, the batch is submitted on the copy
queue: `SetAsyncTransferQueueEnabled` / `IsAsyncTransferQueueEnabled` / `UseAsyncTransferQueue`
(runtime toggle `Renderer.AsyncTransferQueue`). Cross-queue ordering is then explicit —
`Renderer::ConsumePendingUpload(consumingQueue, outInstance)` and
`Renderer::QueueWaitForCommandList(waitQueue, executionQueue, instance)`.

**If you add a new consumer queue, you must wait on pending uploads.** Skipping the wait produces
reads of not-yet-uploaded memory — intermittent, GPU-dependent, and very hard to attribute.

The batch's emitter knows its queue (`NRIBarrierEmitter::SetQueue`). On the copy queue its
barriers keep only copy accesses and use ALL stages, which Vulkan expands to that queue's transfer
stages; the layout change to the resting state stays. A transfer-only queue cannot name a shader
read, so visibility to the reading queue comes from its timeline-semaphore wait, not the barrier.
The path is still not fully valid: attachment textures are EXCLUSIVE with no queue-ownership
transfer (other textures and all buffers are CONCURRENT). That is why the toggle is off by default.

---

## Feeding the renderer from the scene

Renderer submission must go through the frame packet, not the live ECS:

- `Scene::BuildRenderPacketEditor` / `BuildRenderPacketRuntime` capture everything the renderer needs
  into a `FrameRenderPacket` (`Renderer/FrameRenderPacket.h`).
- `Scene::SubmitRenderPacket` replays that packet without touching the registry.
- `Scene::SyncRenderScene` maintains the persistent render-side `RenderScene` /
  `StaticMeshRenderProxy` / `GPUScene` state, with dirty flags. Each frame it passes every drawable
  entity's `StaticMeshSyncInputs` (mesh handle, component material table, world transform,
  visibility, selection) to `RenderScene::SyncStaticMesh`, which compares them with the retained
  proxy **in place**: an unchanged entity costs a few compares, and meshes, bounds and the
  material-table hash are only recomputed when their inputs changed (`MaterialTable::GetRevision`).
  The compare runs against a dense record of last frame's inputs, kept in sync order, so an
  unchanged entity never reads its proxy. A proxy keeps the `StaticMesh` / `MeshSource` objects it
  resolved; on a frame where `AssetManager::GetDataGeneration()` moved (an asset reloaded or
  finished loading), every entity resolves its mesh again, so a hot-reloaded mesh replaces the old
  one the same frame. Material tables are not read per entity either: an edit
  to any table bumps `MaterialTable::GetGlobalRevision()`, and that frame every entity takes the
  full path. **So a `MaterialTable` may only change through its setters.**
- `SceneRenderer::SubmitRenderScene` caches each proxy's camera-independent submit data (resolved
  material handle and asset, transparency, shadow casting, sort keys) in `m_ProxySubmitCache`,
  indexed by `RenderPrimitiveID`. An entry is reused while the proxy's `Revision` holds; every entry
  is dropped when the scene (`RenderScene::GetGeneration`, unique per instance and `Clear`), any
  material table (`MaterialTable::GetGlobalRevision`) or any material asset
  (`MaterialScene::GetAssetRevision`) changes. Anything new the submit reads from a material or mesh
  must be covered by one of those signals, or a cached proxy keeps the old value.
  Entities not synced in a frame are dropped in `EndSync`. `GetChangedPrimitives` /
  `GetRemovedPrimitives` list what changed this frame.
- **A `RenderScene` mirror feeds exactly one `SceneRenderer`.** Each renderer uploads only the
  `GPUScene` rows dirtied since the previous sync, so two renderers syncing one mirror in the same
  frame would each miss what the other's sync consumed (the second sees stale transforms). `Scene`
  therefore keeps one mirror for editor-camera views (`SyncRenderScene`) and one for the
  primary-camera path (`BuildRenderPacketRuntime`); a third view needs a third mirror.

**New renderer-visible state belongs in the packet.** Reading the ECS during submission works today
and is exactly what blocks the simulation-thread split later (see `.claude/docs/Threading.md`).

---

## Particles pass

`SceneRenderer::ParticlesPass` (`Particles.glsl`, plan `docs/PARTICLES_PLAN.md`) draws 3D particle systems in scene color after
"Transparent Forward". It is in the graph only on a frame that submitted particles (`SubmitParticles`, from
`FrameRenderPacket::ParticleBatches`), reads PreDepth (sampled) and scene color, writes scene color, and so costs nothing
otherwise; the graph's structure hash follows the node. Things that are easy to get wrong:

- **No depth attachment.** The shader reads the scene depth as a texture (`u_DepthTexture`, (set 1, binding 17), the same
  resource `DeferredLighting` reads) and fades by `(sceneDepth - particleDepth) / SoftDistance`, which is the depth test and the
  soft edge in one. A depth attachment sampled as a texture in the same pass would need a read-only layout; this does not.
- **One pass per blend mode** (`m_ParticlePasses`: alpha, additive, premultiplied): a pipeline's blend state comes from its
  framebuffer, and all three framebuffers share the scene color image, so they follow the resize, recreate and repair lists
  next to `m_AreaLightPass`. Additive multiplies the color by its alpha in the shader (the blend is ONE, ONE), premultiplied
  scales the color by the soft factor too (`FramebufferBlendMode::PremultipliedAlpha`).
- **One instanced draw per system.** A shared unit quad (stream 0) and a per-frame-in-flight instance buffer
  (`Particles::Instance`, 48 bytes) bound through the pipeline's instanced `AttributeLayout` (stream 1);
  `Renderer::RenderInstancedGeometry` draws `InstanceCount` from `FirstInstance` (`IndexedDraw::FirstInstance`) with 16 bytes of
  root constants (texture slot, soft distance, blend flags). The frame's budget is `c_MaxParticlesPerFrame` (50 000); the
  rest are dropped with one warning.
- **Textures are one table per frame**, `u_ParticleTextures[16]` in the material's set 0, set once before the pass: a
  descriptor set changed between draws would change the earlier draws of the same frame. A system past the 16th texture draws
  as a soft dot, like one with no texture.
- Particles are drawn after the transparent meshes and do not sort against them; one behind a glass pane is dimmed by the glass mask. With the path tracer on, the pass is added after "Path Trace", which replaces scene color.
- Cost, RTX 4070 Ti, 1280x720, 10 000 large alpha particles in one column (`tests/rendering` golden scene `ParticlesDemo`
  with the smoke scaled up): +0.32 ms GPU, +0.43 ms frame. No validation messages with the Khronos layer forced on.

---
- **GPU simulation (every 3D system).** The CPU only spawns and counts (`Particles::Ring`): new launch records are
  uploaded, then `ParticleSimulate.glsl` advances each live slot by the fixed steps it lacks (gravity, drag, speed
  curve, wind, attraction, collision against the scene's colliders (`Particles::Collider`, (set 1, binding 239), filled from `Scene::GatherParticleColliders`; `Particles::Collide` and `CollideWith` are the same function) and against this frame's depth buffer) and counting-sorts non-additive systems far to near.
  State, records and the sorted list are per renderer. Changing MaxParticles or
  lifetimes restarts the system; a ring over 80 000 slots (Max Particles x longest / shortest lifetime) falls back to the CPU. Collision only sees what is on screen.
- **2D systems use the CPU arrays unless the project turns on "GPU 2D Particles".** Non-alpha CPU systems also draw in the "Particles-2D" pass (premultiplied blending, so one pipeline covers all three modes; its framebuffer is on the resize, recreate and repair lists). GPU systems use the same ring and
  simulation (no sort, no collision), and are drawn by the "Particles-2D" pass onto the composite target from inside
  the 2D overlay: `Renderer2D::DrawCustom` records it between the quads drawn before and after, so sorting layers hold.
  A negative soft distance tells `Particles.glsl` it is that pass (pipeline depth test, glass dimming). Particle time in
  the editor preview follows the real frame time, so freeze it before comparing two captures.

- **Mesh particles** (`RenderMode::Mesh`, GPU ring only). "Particle Meshes" draws them into the G-buffer after "GBuffer"
  (`ParticleMesh.glsl`, MaterialID `0xffffffff`); "Particle Shadows" draws them over the sun's cascades after "Particle
  Simulate" (`ParticleShadow.glsl`), so `ShadowMapPass` treats them as moving casters and restores the static depth every
  frame. Placement is shared in `ParticleMeshVertex.glslh`. No spot or point shadows, and not in the path tracer: positions
  exist only on the GPU and the acceleration structure is built from the CPU.
- **Particle graph.** Motion and look programs travel in the GPU header and are interpreted by
  `ParticleGraph.glslh` (keep in step with `Particles::Run`).

## Reflection probes and decals

`Scene::SyncProbesAndDecals` hands both to the `RenderScene` (both mirrors: viewport and runtime);
`SceneRenderer::UploadProbesAndDecals` (`SceneRendererProbes.cpp`) uploads them every frame.

- **Decals** are not a pass: `LuxApplyDecals` (`Decals.glslh`) edits the surface inside the G-buffer
  fragment shader before encoding, from `DecalList` (set 2, binding 74) and the decal's GPU material row.
  Transparents and the path tracer do not see them.
- **Probes** replace the sky's IBL inside their box: `LuxApplyReflectionProbes`
  (`ReflectionProbeLighting.glslh`) in deferred and transparent; `SSR.glsl` removes the environment it
  replaces with the **same blend**, so change both together. `ReflectionProbeList` is set 2, binding 75;
  the cube arrays are set 1, bindings 84 and 85. Ray-traced reflections ignore probes.
- **Baking** (`ReflectionProbeBaker`, editor) renders six faces with its own `SceneRenderer`, one per
  frame, into an equirectangular `.hdr` that loads as an ordinary environment map (a panorama up to
  1024 wide gets a 256 cube). Bounce 1 runs with `ProbeCaptureFirstBounce`: no probes, no sky on surfaces.

## Water

`SceneRendererWater.cpp`, shaders `Water.glsl` and `WaterDepth.glsl`. After screen-space reflections and before
clouds and fog: a compute pass marches each body's waves and shades them, a depth-only fullscreen pass writes the
surface into the scene depth (so clouds, fog, transparents, particles and DOF sort against it), then
`RTReflections` runs once in water-only mode while ray-traced reflections are on.

- The wave spectrum is `Include/GLSL/WaterWaves.glslh`, compiled by both GLSL and C++ (`Renderer/Water/Water.h`).
  Edit it with both in mind, and keep `SampleWater` in step with `WaterSurface` in `Water.glslh`.
- `WaterData` is set 1 binding 329; the pass images are 330 to 336.
- Tests: `tests/rendering/run_water_unit_tests.py`, scenes from `tests/rendering/make_water_project.py`.

## Volumetric fog

`SceneRendererFog.cpp`, shaders in `Shaders/Fog/`. Order per frame: sun map (terrain shadow, cloud
transmittance and cover), terrain sky map (only when the terrain changes), material, scatter, integrate
(160x88x64 froxels), half-resolution far march, then apply over the opaque scene and clouds. Rules:

- `VolumetricFogData` (set 1, binding 300) is written every frame, all zero when off. Deferred lighting, SSR
  and the forward passes read it, so zero must mean "no change" in every one of them.
- `Include/GLSL/FogReflection.glslh` fogs the reflected sky. Deferred lighting and SSR must both use it, or a
  screen-space hit subtracts something that was never added.
- Anything the CPU writes outside an open command buffer needs a CPU-mapped buffer (`GPUOnly = false`):
  `UpdateVolumetricFog` runs after the upload command buffer has closed.

## Optional GPU paths

Project settings, all off by default; the panel is Scene Renderer, "Quality / Performance".

| Setting | What it does | Buffers, set 1 |
|---|---|---|
| Merged Draws | One multi-draw across meshes from a shared geometry pool (`MergeDraws.glsl`) | 234, 235 |
| GPU Animated Culling | Skins only the visible animated meshes (`SkinnedCulling.glsl`, indirect dispatch) | 236, 237 |
| GPU Picking | An editor click reads the object ID target; falls back to the CPU ray | none |
| GPU 2D Particles | See "Particles pass" | 230-233 |

None of them measured a gain on the sample scenes: they are there for much heavier ones. The shadow meshlet task stage
reads its indirect arguments at binding 238.

## Grazing reflectance (F90)

Deferred lighting (direct lights and image-based) uses `LuxF90(F0)` (`PBR.glslh`) as the grazing reflectance: 1 from an F0 of 2% up,
fading to 0 below it. A G-buffer writer turns a highlight off completely with a `Specular` near 0 (far grass does).

## The GPU material table

Every drawn material is one row of `GPUMaterialData` (`Renderer/MaterialScene.h`), uploaded to the
std430 storage buffer `GPUMaterials` at `(set 2, binding 7)` and read by `GPUMaterial` in
`Include/GLSL/MaterialScene.glslh`. The two structs are one layout: **edit both in the same change**,
keep every member 16-byte aligned (`vec4` / `uvec4` only), and keep the `static_assert` on the C++
size in step. A row is 18 `vec4` (288 bytes). Two hold diffuse transmission:
`Transmission` (linear colour, w = factor, 0 for none and for every transparent row) and
`TransmissionTextureIndices.x` (the factor map, read from alpha); the last two hold refraction:
`Refraction` (x share, transparent rows only; y IOR, z thickness, w attenuation distance) and
`AttenuationColor`. The last three hold the advanced lobes: `Lobes` (x clearcoat, y clearcoat
roughness, z anisotropy, w anisotropy rotation in radians), `Sheen` (linear colour, w roughness) and
`Subsurface` (linear colour, w thickness). A terrain row (flag `Terrain`, bit 23) reuses `GraphParameters`:
[0..3] layer tint (linear) and roughness, [4] layer tiling, [5] albedo and [6] normal bindless indices, [7].x the
weight map; it is never also a graph row. Each lobe also has a flag (`HasClearcoat` ... `HasAnisotropy`,
bits 16-19), set only when it does something. `DetailTextureIndices` (detail albedo, normal, mask;
w = `MaterialMapping`) and `Detail` (xy detail tiling, z detail normal strength, w triplanar
sharpness) hold mapping and detail maps (flags bits 20-22). Every map read in the G-buffer and
transparent passes goes through `MaterialMapping.glslh` (`LuxMaterialMapping` once per pixel, then
`LuxSampleMaterial` / `LuxSampleMaterialNormal`), which samples UV0 or the three triplanar projections
(world, or object space from the instance transform; whiteout normal blend). Detail maps always use
UV0. The Cutout passes (`PreDepth_Masked`, `PreDepth_Meshlet`, `DirShadowMap_Masked`,
`SpotShadowMap_Masked`) test `LuxMaterialCutoutOpacity` (`MaterialCutout.glslh`): the same mapping,
face sign and mip bias as `GBuffer_Static`, and a graph's Opacity, so the pre-depth discards exactly
the texels the G-buffer does (its depth-equal test) and shadows cut the drawn shape. `GBuffer_Static`
tests a graph material only after its graph. `GraphParameters` (8 vec4) and `TransmissionTextureIndices.y`
(the graph index) serve material graphs: `GBuffer_Static` and `LuxPBR_Transparent` include
`MaterialGraph.glslh`, which includes the generated `MaterialGraphs.glslh`; when the project's
`LUX_MATERIAL_GRAPH_COUNT` is 0 the graph block compiles out, otherwise a graph row runs
`LuxEvaluateMaterialGraph` after the standard surface and before the G-buffer write, overwriting the
outputs it connects. The registry reloads the Cutout passes with the surface shaders, since they include the graphs too.
`u_RendererData.Time` (seconds, from `Application::GetTime`) took a former padding slot.

**Vertex colour and UV1 ride a second vertex stream.** `PackedVertex` (28 bytes, stream 0) is
unchanged; `VertexAttributes` (8 bytes: RGBA8 colour, UV1 as two float16) is
`MeshSource::GetAttributeBuffer()`, which every mesh has (white and UV0 when the source has none).
Only the surface pipelines (`GBuffer-Static*`, `TransparentForward*`) declare it
(`PipelineSpecification::AttributeLayout`, locations 3-4); `RT_FillNRIPassPipeline` sets the pass's
`AttributeSlot`/`AttributeStride`, `RT_DrawIndexed` binds `IndexedDraw::Attributes` to that slot and
skips (logged) a draw without one. The surface shaders pass them to the graph at varyings 19-20. The
Cutout passes do not read the stream: their graph input has white and UV0. Textures are bindless indices into
`u_GPUMaterialTextures` `(set 4, binding 0)`.

**Refraction.** A transparent material with `Transmission > 0` (row `Refraction` / `AttenuationColor`,
read through `GetGPUMaterialRefraction`)
takes that share from its diffuse lobe and adds the opaque scene behind it in
`LuxPBR_Transparent.glsl`: the view ray refracted by the IOR and carried `Thickness` into the
volume (0 = thin-walled, blurred but not displaced), projected back to the screen, read from the
pre-convolved scene at a roughness mip (capped at mip 5), the sky when it leaves the screen, absorbed
Beer–Lambert toward the attenuation colour, tinted by the base colour. Alpha stays coverage, so
refractive glass keeps opacity 1. `MaterialScene::HasRefractiveMaterials()` on the submitted render
scene sets `m_FrameHasRefraction`: `Pre-Convolution` then runs even with SSR off, the transparent
pass reads its output (`u_RefractionSource`, `(1, 11)`, bound in `TransparentForwardPass`; a black
texture on frames without refraction). Materials submitted outside a render scene do not set it.

### Bindless textures — set 4 is reserved

`u_GPUMaterialTextures[]` is an unsized array backed by NRI descriptor sets
(`Renderer/BindlessTextureTable.h`). **Descriptor set 4 is reserved for it: no other shader resource
may use set 4.** Its range is process-wide (`BindlessTextureTable::Init`, called by `Renderer::Init`
before any shader loads); every NRI pipeline layout that declares set 4 uses that range
(`BindlessTextureTable::GetNRIRange`) instead of reflecting one, and `DescriptorSetManager` (sets 0–3)
never sees it. Capacity is
`BindlessTextureTable::MaxCapacity` (16384, mirrored by `GPU_TEXTURE_SCENE_MAX_TEXTURES` in
`MaterialScene.glslh` — change both together), clamped to the device's sampled-image limits and
logged at startup.

Tables are per owner and per frame in flight: each `SceneRenderer` owns a `BindlessTextureTable`
(its own texture index space — the viewport, material preview and thumbnailer do not share one), and
that holds one NRI descriptor set per frame in flight (`§ NRI device`). The bindless range is
partially-bound but **not** update-after-bind, so a set may only be written while no in-flight
frame reads it. `SetSlot` (main thread) records a write; `Flush` hands the writes to the render
thread, which queues them for every frame's set and writes the current frame's; other sets catch
up when their frame index comes round. Writes are skipped when the slot's texture is unchanged,
and full sweeps resend every slot so hot-reloaded textures (same `Ref`, new image) update.
`RenderPass::SetBindlessTextures` gives a pass its table; `RenderPass::GetDescriptorSet` then
returns the current frame's set for set 4 whenever the pass's shader declares it. Unwritten
slots are legal because the owner writes every index it hands out (slot 0 is the fallback). The
shaders that include `MaterialScene.glslh` must enable `GL_EXT_nonuniform_qualifier` (they already do)
for the unsized array.

**A texture that is still loading does not stall the draw.** `SceneRenderer::FlushDrawList` resolves a
material's texture with `EditorAssetManager::FetchTexture`, which returns null and sets `pending` while the
asset thread decodes it or `Realize` waits for its per-frame pixel budget. The slot keeps the fallback and
goes on the pending-slot retry list, resolved again on a later frame; the material appears with its texture
a few frames later instead of the frame blocking on a file read and decode.

**Environment convolution is sized for the GPU.** `EnvironmentIrradiance.glsl` integrates tens of
thousands of samples for each of only 32x32x6 texels, so its groups are 8x8 threads (96 groups; 32x32 groups
were 6, which left the GPU idle for about 48 ms per environment map, the longest GPU stall of a scene load).
`CreateEnvironmentIrradianceMap` dispatches `size / 8` groups to match; change the two together. The result
does not depend on the group shape, every texel is computed on its own.

**Colour maps take sRGB slots.** A slot is a `GPUTextureSlot`, a texture asset plus a
`TextureColorSpace` (`Renderer/TextureScene.h`). Texture assets load as RGBA8 UNORM. The albedo and
emissive maps are resolved with `TextureColorSpace::SRGB`, and `SceneRenderer` binds those slots to
`MaterialAsset::GetSRGBTexture`, the shared sRGB copy that the per-material `u_AlbedoTexture` also
uses. The sampler decodes them, so shaders never call `ToLinear` on a material texture sample. A
texture used both as colour and as data takes two slots. Data maps (normal, metalness, roughness,
occlusion, height) stay `Linear`. Only RGBA8 sources get a copy: float and block-compressed textures
are bound as they are.

**Cutout albedo coverage.** An sRGB texture with multiple stored levels binds directly.
Tree sprigs supply such a chain, with coverage measured per atlas cell after bilinear filtering.
Converting these atlases from RGBA would discard the authored levels and regenerate them from mip zero.

For ordinary RGBA textures the renderer builds a coverage-preserving copy. When a row resolves Masked, its albedo slot
carries `GPUTextureSlot::AlphaCoverageCutoff`, the cutoff in 1/255 steps
(`GetAlphaCoverageCutoffKey`). `resolveMaterialTexture` then binds
`MaterialAsset::GetAlphaCoverageTexture` instead of the sRGB copy. That variant's mips come from
`Texture2D::GenerateMips(cutoff)`: the box-filtered chain, then each level's alpha rescaled so the
share of texels at or above the cutoff matches mip 0's (Castaño). The new cutoff is solved from a
256-bin histogram per mip (`AlphaCoverageHistogram.glsl`, `AlphaCoverageScale.glsl`, storage buffer
at set 1, binding 26). `MaterialAsset` builds the variant when its albedo, alpha mode or cutoff
changes. Every pass that alpha-tests samples this one slot, so the prepass, G-buffer and shadows stay
in agreement.

Rows are built by `MaterialScene::BuildGPUMaterialData` from the `MaterialAsset` (its own values and
`MaterialSurfaceParameters`), never from the shader push-constant block. A new material input must
default to the value that reproduces today's shading, so an older `.lmat` renders unchanged.

**Rows and texture slots are reference counted, not touched every frame.** Each GPU instance holds
a reference on its material row (`MaterialScene::AcquireMaterial` / `ReleaseMaterial`, the ID in
`Metadata.z`), and each row holds references on its texture slots (`TextureScene::AcquireTexture` /
`ReleaseTexture`). `EndSync` frees what nothing holds, so a material or slot ID stays stable while it
is used, including on invisible proxies. A row is rebuilt only when its `MaterialAsset` object
changes (a reload) or `MaterialAsset::GetRevision()` does, so **every `MaterialAsset` setter must bump
the revision** — a setter that does not leaves the GPU row stale until the next reload.
`UpsertOverrideMaterial` rows are unreferenced and live while they are upserted every frame.

**Emission does not go through the G-buffer.** `GBuffer_Static` writes emissive radiance straight
into scene color (the G-buffer framebuffer borrows the scene-color image as attachment 4, with
`AttachmentLoadOp::Load` so the sky drawn before it survives), and `DeferredLighting` blends its
result on top with `FramebufferBlendMode::Additive`. Consequences: anything that writes the lit
opaque color must stay additive over what is already there, and the G-buffer render-graph pass reads
and writes scene color.

**The G-buffer is four targets** (`LuxGBuffer.glslh` encodes and decodes them): base colour RGBA16F
(a = opacity), view normal RGBA16F (w = diffuse transmission), metalness / roughness / AO / specular
RGBA8, and material + object ID RG32UI; then emission into scene colour and the pre-depth buffer.
There is no velocity target (nothing temporal reads one); `UBCamera::PreviousViewProjection` stays
in the shared block but is unread. Narrower formats were measured and rejected (render features plan,
phase 7): octahedral normals change grazing-angle rim highlights (N·V near 0 divides the specular)
by up to 35/255 on a few hundred pixels even in RG16 snorm, and an RGBA8 sRGB base colour clips
base colours above 1 — for no measurable time saved at 1080p.

**Diffuse transmission rides in the G-buffer normal's alpha.** `LuxGBufferData::DiffuseTransmission`
(the material factor × map) is `normal.w`; its colour is read from the material row through
`MaterialID`. `DeferredLighting` follows glTF's `mix(diffuse_brdf, diffuse_btdf, t)`:
- it scales the albedo by `1 − t` after F0, so only diffuse reflection loses energy, and specular is
  unchanged;
- it sets `g_DiffuseTransmission`, so the point and spot loops add `LuxDiffuseTransmissionLobe`
  (Lambert about −N) under the light's own shadow;
- the directional light's back lobe is shadowed with its receiver offset toward the light
  (`CalculateDirectionalShadow(..., -N)`); the camera-side offset would make the leaf shadow itself;
- IBL adds the irradiance from −N.
Pixels with `t = 0` take none of these branches, and `g_DiffuseTransmission` stays zero in every
other shader.

**Advanced lobes (clearcoat, sheen, subsurface, anisotropy) are per pixel, off by default.**
`LuxEvaluateDirectBRDF` (`PBR.glslh`) evaluates them for every light from the `g_Lobe*` globals, and
returns the plain result while `g_LobeFlags` is 0 — its value in every shader that never sets it, so
those shade exactly as before. `MaterialLobes.glslh` sets them from a material row
(`LuxSetupMaterialLobes`), bends the IBL reflection for anisotropy (`LuxLobeReflection`) and adds the
lobes' image-based light on top of `LuxEvaluateImageBasedLighting` (`LuxApplyLobesIBL`). Deferred
lighting reads the row through `MaterialID`; the transparent forward pass through its object. Models
follow Filament: clearcoat is a 4% dielectric layer with Kelemen visibility taking its Fresnel share
from the layer under it; sheen is Charlie + Neubelt (shortcut: a constant directional albedo
`LUX_SHEEN_ALBEDO` instead of a DFG channel); subsurface is wrapped diffuse plus forward/back scatter
by thickness, and also lights the side facing away from the light; anisotropy is anisotropic GGX
with a bent IBL normal. All spatial. Area lights (`DeferredLighting_Area`, LTC) ignore the lobes.

**The anisotropic tangent rides in the G-buffer base colour's alpha.** The opaque passes never read
that alpha after `GBuffer_Static` (cutout is resolved there; blending is off), so an anisotropic
material writes its tangent there instead: the angle about the view normal, over [0, pi), in a basis
built from the normal alone (`LuxGBufferNormalBasis`, Duff et al.), which deferred lighting rebuilds
from the decoded normal (`EncodeGBufferTangent` / `DecodeGBufferTangent`, RGBA16F). The tangent is
the mesh's, turned by the material's rotation, so it needs a mesh with tangents.

`Renderer::BeginRenderPass` honours a per-attachment `AttachmentLoadOp` (`Load` keeps, `Clear`
clears, `Inherit` follows `ClearColorOnLoad`). Use it to share an image into a framebuffer without
clearing it.

**Sampling the table requires an extension the headers do not enable.** `Samplers.glslh` indexes
`u_GPUMaterialTextures` with `nonuniformEXT`, but the include does not declare the extension —
every shader that calls `SampleMaterialSceneTexture` declares it itself, before its includes:

```glsl
#extension GL_EXT_nonuniform_qualifier : enable
```

Omitting it fails that stage with `'nonuniformEXT' : no matching overloaded function found`. The
failure is worse than it looks: if only one stage fails, the other still compiles fresh while the
failed one falls back to its **cached binary**, and a new vertex stage feeding an old fragment
stage is an interface mismatch that takes the editor down after pipeline creation. A shader compile
error in the log is therefore never something to run past — and `Resources/Cache/Shader/` must be
deleted after editing a widely-included `.glslh`.

---

## Editor debug geometry — colliders and category views

Collider wireframes travel as `FrameRenderPacket::ColliderDebugItem`s and draw in
`SceneRenderer::GeometryWireframePass` from the `PhysicsCollider` mesh pass, one draw bucket per
material. All of it is editor-only (`EnableEditorRenderTargets`). An item's `DebugCategory` (an
index into `Renderer/DebugPalette.h`'s `DebugCategoryPalette`, -1 for the normal collider colours)
selects one of the `m_DebugCategoryMaterials` created once in `Init()`, so a category view never
creates a material or pipeline per frame. With `SceneRendererOptions::ShowDebugCategories` the
packet carries category items only, and each is drawn twice: filled and alpha-blended through
`m_DebugCategoryFillPass` (same `Wireframe` shader, solid fill, back-face culled, depth-tested with
the default `GreaterOrEqual` so a fill lying exactly on the scene surface still passes), then
outlined through the collider pass. The renderer knows only indices; which category means what
(the acoustic material view) is decided by the scene when it builds the packet.

## What `/cr` treats as must-fix in these paths

| Pattern | Why |
|---|---|
| New `(set, binding)` reused by a differently-named buffer | Silent cross-shader corruption (Invariant 1) |
| Pipeline / shader / descriptor-layout creation in a per-frame path | Hitching + churn (Invariant 2) |
| GPU resource destroyed without `SubmitResourceFree` | Use-after-free while frames are in flight (Invariant 3) |
| New `PassDesc` / `TextureDesc` field not folded into `ComputeStructureHash()` | Stale cached compile; pass silently never runs |
| `Reads` / `Writes` that don't match what the pass actually touches | Wrong culling and wrong aliasing |
| C++ `UB*` struct edited without the matching GLSL block (or vice versa) | Silent garbage uniforms |
| Validation error suppressed, filtered, or ignored | Latent driver-specific crash |
| `Renderer::Submit`'s three-way thread branch collapsed or bypassed | Corrupted single-producer command queue |
| New consumer queue without `ConsumePendingUpload` / `QueueWaitForCommandList` | Reads of un-uploaded memory |
| `ImGui::` call inside a `Renderer::Submit` lambda | ImGui is built on the main thread only |

For actual package/player acoustic checks, add `--export-runtime` to
`tests/audio/run_scene_acoustics.py`. Golden capture's `--export-dir` sets
`LUX_GOLDEN_EXPORT_DIR`; after capture/Play stops it drives the normal validated exporter and
writes fresh `<name>.export.yaml` package/executable paths before status completion. It does
not open Explorer or skip bank/asset/shader validation. Each automated destination is empty.
The runner launches that actual executable from its package, setting `LUX_RUNTIME_AUDIO_REPORT`.
The runtime writes the shared Scene audio YAML plus `.status` after 120 rendered frames once
geometry is ready (failure after 6000 frames), then closes normally. Missing/stale evidence,
nonzero process exit, acoustic mismatch and Vulkan validation messages fail the check.
The packaged runtime is selected with `--runtime-config debug|release|dist`; native artifacts
must be built first. This is correctness evidence, not an acoustic GPU or performance gate.

Runtime acoustic completion uses a staged `.status.tmp` file atomically replaced onto the
final `.status` path after the report is written. The runner checks fresh report/status files
and normal process exit; it does not require a console message. Dist omits the console sink,
and logging preferences cannot determine whether acoustic verification passed. Publication
failure remains a missing/stale-marker failure, with native errors reported through the normal
tagged logger.

### Occlusion culling reads the far HZB

`m_HierarchicalDepthTexture` keeps the *closest* depth per texel (SSR, GTAO) and must not be used to cull: one near pixel would hide anything behind it in the texel. `m_HierarchicalFarDepthTexture` is the same pyramid with the farthest depth (`u_UseMin` in `HZB.glsl`); `MeshCulling.glsl` takes the smallest sample over the object's rectangle and compares it with the object's nearest depth. The viewport is negative-height, so the lookup flips V. `tests/rendering/run_occlusion_check.py` renders Coin Run's level with occlusion culling on and off and requires identical images.

## Ray tracing and the path tracer (opt-in)

Ray tracing is an option, never a requirement: the raster renderer is the default and the only path every
GPU runs. With every ray-traced option off the frame is bit-identical to before (checked by capturing
`LowSun` with and without) and nothing below is created.

- **Device support.** `RHIDevice::SupportsRayQuery()` (NRI ray-tracing tier 2: acceleration structures and ray
  queries). `RHIDevice::Init` fetches `nri::RayTracingInterface` into `NRIInterface` only then.
- **Acceleration structure as a shader input.** `RHIAccelerationStructure` is bound like any other input
  (`ComputePass::SetInput(name, Ref<RHIAccelerationStructure>)`, `RenderResourceType/RenderInputType::AccelerationStructure`).
  Reflection stores `accelerationStructureEXT` bindings in `ShaderDescriptorSet::SeparateSamplers` with
  `Dimension == ShaderResource::k_AccelerationStructureDimension` (255), so the `.refl` cache and shader-pack
  formats did not change. `RHIShader` turns them into `nri::DescriptorType::ACCELERATION_STRUCTURE` ranges.
- **`RayTracingScene`** (`Renderer/RayTracing/`). One BLAS per (mesh source, submesh), one TLAS instance per drawn
  submesh, plus SSBOs (`RTVertices`, `RTIndices`, `RTInstances`) at set 1 bindings 60-62. The first
  ray-traced pass in a `SceneRenderer` frame gathers inputs from the submitted render scene on main.
  Each queued pass retains the same immutable snapshot through `Ref<RayTracingScene::InstanceSnapshot>`. When path
  tracing is enabled, the instance gather records whether any cutouts are present and collects each bindless
  cutout texture slot once, in first-use order. The path tracer reads the current handles from those slots on
  submission. The gather also records the requested mesh emitter indices in instance order.
  Instance shading reads the asset retained by its synchronized material row and reuses its linear emissive RGB
  when the GPU data matches that asset's revision. A missing row or asset uses the submesh material resolver.
  The renderer reuses the previous snapshot when synchronized proxy order, scene inputs and material revisions still
  match. The material scene skips the row-by-row revision check when no material asset has changed since
  the start of its last sync. Queued work keeps its own reference. The renderer refills a snapshot's arrays only
  when the pool owns the sole reference. A backlog that holds every pool entry gets a separate snapshot without waiting.
  `RT_Update` records builds on the render thread. Skinned meshes use per-instance geometry and in-place pose refits.
  A changed instance order rechecks the distinct geometry keys. Only a membership change advances the geometry
  revision that triggers a BLAS update. The update builds only the keys without a BLAS, from the observed first
  instance of each, and frees those whose key left the scene (each record holds its `MeshSource`). New vertex and
  index data goes at the end of the shared buffers; they are packed again, without rebuilding a BLAS, when full or
  mostly dead. Meshes that would not fit in the free video memory (minus a reserve) are left out with a warning and
  their instances are inactive; `LUX_RT_MEMORY_LIMIT_MB` caps all ray-tracing geometry for tests.
  `StaticMeshSyncInputs::RayTraced = false` keeps a mesh out altogether (terrain past 300 m, the far forest, grass).
  Pose checks compare skinned instance keys and pose hashes against the last successful BLAS update. Reordered
  instances are checked against their built BLAS by key before requesting a pose update. Transform and shading checks
  compare the fields read by the GPU against the staging rows from the last successful TLAS update.
  The last mismatching instance is checked first. If that row matches, the renderer scans the ordered rows.
  A confirmed geometry or pose change already requires an update and skips that preliminary comparison.
  A snapshot already accepted by the render thread skips those comparisons while still checking for BLAS compaction.
  Caustics reuses the refractive-instance check and world bounds for an unchanged snapshot.
  Its `StorageBuffer`s are stable objects that `Resize` in place, so descriptor sets rebake by themselves.
  TLAS staging compares each packed transform as a block. The normal basis is checked only when the transform differs.
  Sparse TLAS updates stage a bounded set of dirty descriptor and shader ranges. Nearby changes share a copy,
  and heavily fragmented changes use one bounding range per buffer.
  Vertex/index and TLAS instance uploads use the render command buffer's staging path and
  transition to `AccelStructBuildInput` before a build or refit. The build barrier orders traversal,
  and graphics frame-slot retirement makes compaction readback safe. Every ray-traced pass
  reads the same scene revision for that frame's render packet. AS memory retires through
  `Renderer::SubmitResourceFree`.
- **No ray-tracing option may stall the frame.** A cold driver compile of one ray-query compute pipeline takes seconds to minutes (RTGITraceReSTIR measured 106 s). Add the shader names to `RayTracingShadersReady` in the feature's `Ensure*` function, after the shader loads and before any resource or pass is created. Graphics pipelines need nothing from the feature: after the first three presented frames `Pipeline::RT_Invalidate` compiles on a worker thread (`RHIDevice::AsyncPipelineCreation`), `GetNRIPipeline()` is null and `IsNRIPipelinePending()` true until it is adopted, and `Renderer` skips the pass without an error meanwhile. Code that reads `GetNRIPipeline()` to decide whether a pipeline failed must also check `IsNRIPipelinePending()`. Cold compiles measured with an empty driver cache: RTGITraceReSTIR 90 s, RTGITrace 80 s, RTReflections 45 s, RTShadows 4 s, GBuffer-Static 4 s, TransparentForward 8 s, DeferredLighting 6 s; every other compute pipeline is under 1 s. Compute pipelines recreated by a shader reload compile on a worker the same way (`PipelineCompute::GetNRIPipeline()` null, `IsNRIPipelinePending()` true; a pipeline's first creation stays synchronous; ray-generation pipelines build on the pool too, and their shader binding table is built when the render thread adopts them, while `WarmComputePipeline` also warms them). The shader's own recompile (shaderc, reflection) runs on one background worker too (`RHIShader::RT_Reload` -> `ShaderCompilerHooks::QueueRecompile`): the shader keeps its old program, `Renderer::UpdateDirtyShaders` hands finished compiles to the render thread, which swaps every shader of one batch in one command between two frames, and a newer compile of the same shader replaces an older result. A macro change reloads with the compiler's cache on (the stage hash covers the macros), so a stage the macro does not change is read, not rebuilt, and a recompile that yields the same SPIR-V changes nothing. Every binary is also kept by the hash of its preprocessed source under `Resources/Cache/Shader/Vulkan/Variants/` (`<shader>.<hash>[.noopt].<stage file extension>`, the newest 8 per shader and stage), so switching a macro back reuses the earlier binary instead of recompiling; a hit rewrites the main cache file, which stays what the registry describes. A forced reload skips the variants. The compiler takes a copy of the global macros when it is made (`VulkanShaderCompiler::m_GlobalMacros`): never read `Renderer::GetGlobalShaderMacros()` from a worker. A shader's pipeline layout is destroyed only when no pipeline compile is in flight; on the render thread the destroy retries next frame instead of waiting. `DescriptorSetManager::OnShaderReloaded` re-bakes with validation reporting off (`m_QuietValidation`): bindings that point at the old program are expected to be incomplete until the owner re-binds, so a reload must not log `Validate failed`. The Scene Renderer panel shows a `Compiling N shader(s)/pipeline(s) in the background` banner while `RHIDevice::BackgroundCompileCount()` or `ShaderCompiler::PendingRecompiles()` is non-zero. The golden capture waits for both to reach zero (its timeout and idle-frame counters ignore those frames). Set `LUX_ASYNC_PIPELINES=1` to force the worker path from frame 0 (tests). Golden options for these checks: `GTAOOff=<first>:<last>` (switches the `__HZ_AO_METHOD` macro) and `ReloadShader=<name>:<frame>[:<frame>...]` (forces a recompile); the capture logs any frame of 100 ms or more after frame 4 (`LUX_GOLDEN_HITCH_MS` changes the threshold).
- **Path tracing quality** (`RayTracing/PathTraceQuality.h`, `ScenePathTracingSettings::Quality`) is a preset over `MaxBounces`, `TargetSamples` and
  `FireflyClamp` only, independent of the raster `QualityPreset`. High equals the struct defaults (a `static_assert` in `SceneRenderer.cpp`
  keeps them equal). A scene file without a `Quality` key loads as Custom, so its own values stay. `ApplySceneRayTracingSettings` forces a named
  tier's values; the panel re-derives the tier (`PathTraceQuality::Match`) when a value is edited. Golden option `PathTracerQuality=Low..Cinematic`
  applies a tier first, then `PathTracerSamples=` / `PathTracerBounces=` override. A preset change creates no pipelines and restarts accumulation.
- **Path tracer** (`PathTracePass.cpp`, `Shaders/PathTracing/PathTrace.glsl`). A graph pass added before Particles, only
  while `SceneRendererOptions::EnablePathTracer` is on: it accumulates a running mean (RGBA32F, one sample per frame,
  restarting when the scene, camera, lights or settings change) and `Renderer::RT_CopyImage`s the result into scene
  colour, so bloom, exposure and tone mapping apply as usual. NEE samples directional, point, spot, area and
  emissive mesh lights. BSDF continuation uses the engine material rows and bindless textures. The environment
  uses the scene's radiance map when available. The shader is loaded on first use and needs a shader
  compiler. Enable, bounce count, sample target, firefly clamp and Ray Reconstruction are stored
  with the scene. The shared primary-ray code uses camera position and angular pixel footprints
  for perspective, or near-plane origins and fixed world-space pixel footprints for orthographic.
  `PathTracerFast` (default on, off in golden captures unless `PTFast=1`) traces one pixel of each 4x4 block per frame. Its paths end in a world-space radiance cache (`RadianceHash.glslh`, binding 221; cache size in `Medium.w`).
  `PathTraceReproject.glsl` carries samples to the new camera and `PathTraceResolve.glsl` filters them with the raster
  G-buffer as guides (set 1, bindings 209-220). `PathTraceState::Frame` then counts dispatches, `FramesPerSample` per sample.
  Not used with refractive glass, orthographic cameras, diff/debug views or the experimental trace modes.
  Adaptive and noise views use running mean and squared deviations for luminance. Other modes
  allocate a single placeholder texel and skip variance traffic. Diff statistics use host-visible
  transfers read back from retired command-buffer frame slots. For an automated linear-HDR
  reference, `PTRawHDR=1` captures the accumulated RGBA32F image before post-processing. Alpha
  carries the actual sample count per pixel. `PrimaryCamera=1` uses the scene's authored camera
  projection and transform.
  Rough transmissive dielectrics sample visible GGX microfacet normals and apply Smith masking
  to Fresnel reflection and refraction. Nearly smooth materials use the smooth interface.
  Ordinary masked rows use the raster alpha cutoff and opacity with ray-cone texture sampling.
  The shared BLAS stays opaque. Its masked TLAS instances opt into triangle confirmation.
  Masked emitters contribute through traced hits. Shader execution reordering selects the
  compute path while those instances require alpha tests.
  Its original bindings occupy set 1, 60–66.
- **Checks.** `python tests/rendering/run_ray_query_spike.py` (raw Vulkan, analytic hit distances);
  `python tests/rendering/run_path_trace_check.py` (Cornell colour bleeding, white furnace, convergence, through the
  golden-capture harness; `PathTracer=1,PathTracerSamples=N,PathTracerFurnace=1,PathTracerBounces=N` options).
- **Shader execution reordering.** `PTSER=1` selects a separate path-tracer pipeline on devices
  reporting actual reordering through `VK_EXT_ray_tracing_invocation_reorder`. The ray-generation
  shader reorders after the first trace using the hit material ID or a miss hint. Closest-hit and miss stages return
  geometric hit data to the shared path kernel. Shadow rays keep using ray queries. The NRI shader
  binding table is mapped once at pipeline creation and retired with the pipeline. The compute
  path is used when SER is off or initialization fails.

### Baked lightmaps (opt-in, editor bake)

`SceneRenderer::StartLightmapBake` (UI: Scene Renderer > Path Tracing > Bake Lightmaps; golden option `BakeLightmaps=N`) bakes
*indirect* diffuse for every drawn static submesh into one atlas, `Lightmaps/LightmapBake.cpp`.
The panel's **Bake Quality** picks samples and texel density (Preview 64 / 8 per metre, Medium 128 / 16,
High 512 / 24, Very High 1024 / 32):

- Each (entity, submesh) gets a rectangle sized from its world area (16 texels/m by default); the CPU rasterises the mesh's
  UV1 (UV0 when the mesh has no second UV set, because the attribute stream defaults UV1 to UV0) to find a world position and
  normal per texel. A submesh whose UVs overlap heavily is reported and left out of the bake, so it keeps live lighting. The editor's source mesh importer can
  apply a deterministic xatlas unwrap before generating render geometry. **Generate Lightmap UVs**
  stores the choice in the asset registry. Chart copies preserve the source attributes and bone weights,
  and export carries the generated UV1 stream. Golden captures opt in before opening the project with `AutoUnwrap=1`.
- `PathTraceBake.glsl` adds one cosine-weighted path per texel per frame (shared kernel `Include/GLSL/PathTraceCommon.glslh`),
  storing the mean incident radiance in a tracked GPU buffer, and marks texels buried inside geometry
  (rays hitting back faces) so they can be filled from their neighbours. The dispatch spans both atlas axes to fit the Vulkan workgroup
  limit at large atlas sizes. After the final sample, a graphics-queue copy publishes its completion value and a transfer-to-host
  barrier makes the data visible to the CPU. The editor polls completion before denoising and dilating the gutters. It saves
  `<project assets>/Lightmaps/<scene name>.lxlm` (`LightmapData`). Editor export copies
  those sidecars into the exported assets, where the runtime resolves them by scene name.
- Use: `GBuffer_Static.glsl` adds `albedo * (1 - metalness) * lightmap` to the emissive target. The atlas is sampled
  bicubically inside the instance's rectangle, and its fourth channel holds a mean light direction so normal maps
  still shade (`LightmapData::EncodeDirection`). A lightmapped surface takes no image-based ambient diffuse and no
  probe GI: the flag travels in the top bit of the object ID, which picking masks. Inputs are two storage
  buffers bound to the G-buffer pass at set 2, bindings 71 (`LightmapRects`: `[0]` atlas size, `[1 + GPU-scene instance ID]`
  rect) and 72 (`LightmapAtlas`: RGBA16F as `uvec2`). The renderer loads the sidecar on startup and scene attachment.
  The shared upload batch stages the atlas before the first use, and the previous allocation retires with its GPU frames.
  The G-buffer command buffer stages changed rectangles and zeroes unused slots. The shader bounds-checks both buffers.
- `tests/rendering/run_path_trace_check.py` bakes the Cornell box and asserts that the lightmapped raster frame is closer to
  the path tracer than the unlit one (MAE 0.136 -> 0.113).

### Fast Path Tracing (opt-in)

`SceneRendererOptions::PathTracerFast` traces one pixel in each 4x4 block per frame and reconstructs the
rest from geometry and earlier frames, then filters the noise in `PathTraceResolve.glsl`.
`PathTracerFasterFilter` (off by default, saved with the scene) has the first filter pass read 12 pixels
instead of 24. Baked lighting is reused only where the live lighting agrees; full path tracing never uses it.

### Realtime GI probe volume (opt-in, RT-only)

`SceneRendererOptions::EnableRealtimeGI` adds a graph pass "GI Probes" (`RayTracing/RealtimeGI.cpp`, `GIProbeUpdate.glsl`):
a 16x8x16 probe grid over the static meshes' bounds, each probe tracing `RealtimeGIRaysPerProbe` rays per frame with the shared
path kernel, projected onto L1 spherical harmonics and blended into its history (hysteresis; the blend is per probe, never
screen-space, so camera motion cannot ghost; the first frames after a scene or light change replace the history). `GBuffer_Static.glsl`
trilinearly samples the grid (`GIProbes`, set 2 binding 73) as indirect diffuse. Distance moments weight probe
visibility, and cells inside geometry update less frequently. When every neighboring probe is occluded,
the contribution fades out to keep rejected light from reappearing. The golden-only
`GIProbeVisibility=0` override isolates the visibility weighting in matched captures. The header and coefficients share a
tracked GPU buffer. The render command buffer uploads only the header when the grid resets and
orders it with raster reads and compute updates. Switching it off clears the grid's valid flag
before the G-buffer reads it.

Adaptive placement (`GIProbeAdaptive=1`) starts on the uniform lattice. It records an exponentially
weighted squared radiance residual in the second SH coefficient's unused `w` field. After 32
updates, a dispatch redistributes the existing planes toward intervals with higher residuals and
greater differences between neighboring probes. The outer planes stay fixed, and moved probes
restart their history. Header `[2].w` enables the buffer tail, which holds a validity flag followed
by the X, Y and Z plane coordinates in grid units. The G-buffer finds the bracketing planes before
interpolating, and uses those same positions for visibility. The tracked storage buffer orders
placement and probe updates with fragment reads.

### Ray-tracing sampling, reuse and acceleration-structure tuning (opt-in)

Each item has its own `SceneRendererOptions` switch and its own check in `tests/rendering/run_rt_sampling_check.py` (see `docs/GI_PLAN.md` for the measured results). Invariants:

- **The unbiased path tracer is the reference** behind every Diff view. Biased options (ReSTIR DI/GI, adaptive sampling) are opt-in and must stay off for reference renders.
- **Light choice** uses the alias table built by `PackLights`. `D.w` stores the probability mass.
  `ChooseLight`, `LightPmf` and `SampleLight` in `PathTraceCommon.glslh` are shared across the ray-traced passes.
  All writers of the shared `RTLights` buffer compare packed bytes against the last upload recorded on the
  graphics queue. When a table reuses a suffix from the table already recorded, only the analytic prefix needs
  comparison and upload. Empty tables need no upload because the dispatch carries the light count.
  Passes share an immutable analytic light table across submissions while the packed light inputs and sampling mode
  stay the same. Raster shadow settings can change independently. Path tracing keeps a second table for emissive meshes
  and compares the exact packed mesh payloads before reusing it. A mismatch at the last changed emitter triggers an
  immediate rebuild. Otherwise the comparison follows TLAS emitter order to find reusable rows. An unchanged
  instance snapshot reuses the mesh light table while analytic lights and sampling mode match. If those inputs
  change, it copies the existing mesh rows into the new table. It also copies the probabilities and alias rows
  when the sampling mode and distribution inputs match. On submission, the temporal signature hashes the
  analytic rows and the remaining rows separately. A copied suffix can carry its existing hash into the new table.
  ReSTIR DI shares candidate choices within a workgroup in large light lists and evaluates the selected light at each pixel.
- **`PathTracePush` is shared** by PathTrace, PathTraceBake, GIProbeUpdate, RTGITrace and the ReSTIR and wavefront kernels.
  `Counts.y` carries flags and `Counts.z/w` are pass-specific. The reconstruction trace uses `Counts.z/w` for jitter.
  Search every shader before reserving a binding.
- **Reservoirs, history and path states live in GPU-only images / storage buffers**, ping-ponged by frame parity (two `ComputePass` instances per kernel); never host-visible buffers.
- **Next-event estimation through glass does not double count.** A shadow ray from inside a path stops at refractive glass (IOR > 1.001) when the light is one a BSDF-sampled path also collects on a hit (mesh emitters, and analytic area lights with MIS) and that path has enough bounces left to cross the same surfaces and reach it (`g_NEERefractiveBudget`, set by `TraceBounces` around `DirectLight` / `MediumDirectLight` and by ReSTIR DI). Delta lights, a last bounce, and passes outside a path keep the straight tinted transmission, because no other path carries that light.
- **`TracePath` is `TraceBounces` over a `PathState`**, so a path can be suspended and resumed (the wavefront experiment). Per-path random state travels with the path: a resumed path equals an uninterrupted one.
- **Acceleration-structure tuning** (`RayTracingScene::Tuning`, set per pass from the options): skinned instances key their BLAS by entity and track the pose hash apart. A new pose updates the BLAS in place with `ALLOW_UPDATE`. Static BLASes use `ALLOW_COMPACTION`. The renderer reads their compacted sizes once `FramesInFlight` updates have passed, copies and swaps the BLASes, then rebuilds the TLAS. The TLAS is `ALLOW_UPDATE` and can refit for transform or cutout flag changes and updated BLAS bounds. Material edits that keep the instance descriptor unchanged update only the shader instance buffer.

### Ray-traced GI (opt-in, RT-only)

`SceneRendererOptions::EnableRTGI` adds the graph pass "RTGI" (`RayTracing/RTGI.cpp`, `RTGITrace.glsl`, `RTGIFilter.glsl`) after
the raster lighting and before the path tracer. `RTGITrace` finds the visible surface with a primary ray,
then traces one cosine-weighted indirect path per pixel. Nonfinite path samples are discarded before
they reach the temporal history or ReSTIR reservoirs. The standard spatial filter uses normal and
distance weights. The temporal denoiser reprojects the previous frame and uses its variance to guide filtering.
Orthographic trace rays start at the matching near-plane pixel and stop contributing at the far plane.
Reprojection compares distance from the near plane in orthographic views. Half-resolution RTGI
reconstructs the filtered signal using raster depth, normals and material colour for either projection.
Optional NRD RELAX consumes perspective ray guides at set 1 bindings 181–185. Its normal and
linear roughness image is `RGBA16_UNORM`, matching both the shader's `rgba16` storage layout and the
SDK's normal encoding. GPUs without sampled and storage support for the guide formats use the Lux
denoiser. NRD clears new history resources once and discards history on subsequent resets. Each route adds
`albedo * (1 - metalness) * E` to scene colour before copying it back with `Renderer::RT_CopyImage`.

Golden captures can exercise window changes with `--options WindowCycle=<frame>`: from that scene frame the window shrinks, minimizes for two seconds (restored from `GoldenCapture::OnIdleTick`, since a minimized window runs no layer updates), restores and returns to its first size. Run it in Debug with `--sync-validation` under `--threading single` and `multi`.

#### Radiance cascades (`RTGIRadianceCascades`)

A second trace stage for the same RTGI pass (`RayTracing/RadianceCascades.{h,cpp}`, `RadianceCascadeProbes/Trace/Resolve.glsl`,
`RadianceCascadeCommon.glslh`; design and limits in `docs/RADIANCE_CASCADES.md`). It replaces `RTGITrace` when set, takes precedence over
ReSTIR GI reuse and NRD, and feeds the unchanged `RTGIFilter`/temporal denoiser/upscale/composite chain through `o_RTGIAccum`, `o_RTGIAlbedo`
and `o_RTGINormal`. It is a realtime diffuse GI approximation (one bounce of next-event-estimated direct light at ray hits, interval-limited
rays, bilinear merging), not path tracing, and it is saved with the scene (`RayTracedGI.RadianceCascades`).

- Probes sit on the pixel grid (`Spacing << level` px) and hold a `(4 << level)^2` octahedral tile, so each level traces the same ray count; level `i` traces `[0, r0*4^i]` from the probe (starting at the probe keeps a parent from beginning past a thin wall between it and the child) and the last level is open-ended and sees the environment.
- Passes: `RCProbes` (primary-ray probe positions into an atlas), `RCLinks` (segment-ray visibility of each probe's four parents), `RCTraceEven/Odd` (one dispatch per level from the last to 0, two pass objects ping-ponging two cascade images), `RCResolve` (per pixel, depth/normal-weighted 4-probe cosine integral into the RTGI images).
- Shared push constants: `Counts.z` packs level/levels/log2 tile/spacing, `MediumCenter.w` is r0 (`RadianceCascades::PackConfig`). Bindings are set 1 binding 200-208. `g_TraceTMax` in `PathTraceCommon.glslh` limits `TraceClosest` to the interval; every other caller keeps 1e30.
- Probe, cascade and resolve images exist only while the mode is on, so the off state costs nothing. Fog, glass and subsurface transport are not part of the cascades.

### Texture residency

Virtual textures keep a coarse mip tail resident. The opaque and transparent fragment variants
request individual pages through storage buffer set 2 binding 180. Each request is one bit.
The per-view cache reads feedback after the frame slot's fence, verifies the page table generation
and uploads pages within its fine-texture budget. Path tracing uses ray cones to select a virtual
mip. Devices without fragment storage atomics and alpha-tested textures use mip streaming instead.

### Visibility MSAA

SceneRenderer shares draw logic between PreDepth and a second multisampled D32 pass before HZB. Keep the early instance list, mirrored winding, two-sided and cutout variants in sync. Anything else that writes the PreDepth depth must draw into the multisampled one too, or the resolve treats it as an edge: blade grass and its meshes do (GrassRenderer::DrawVisibility). Deferred lighting still reads the single-sample depth. VisibilityResolve reads texture2DMS at (1, 337), reconstructs linear-light edge colour from the composite and matching neighbour depths, then VisibilityCopy writes back before SMAA and DOF. The scratch image can be reused by SMAA. Sample count participates in render graph compatibility, hashing and byte estimates. Do not alias textures with different sample counts. Background pipeline compilation can delay activation. Probe first bounce, debug views and path tracing skip the resolve.

GrassVisibility shares GrassView.glslh with the blade G-buffer pass. GrassPropVisibility uses
GrassPart and the shadow material's albedo-only set 0. These depth-only shaders have no colour outputs.
The masked pre-depth, GrassProp and GrassPropVisibility shaders declare sample interpolation. Their SPIR-V modules require
sampleRateShading even at 1x. VulkanDevice checks support during physical-device selection and enables
the feature on the wrapped device before creating any shaders.

Verify with tests/play/run_play.py --config debug --msaa 4 or --msaa 2. The check requires all three passes to be GPU active, the requested count and passing render graph self-tests.

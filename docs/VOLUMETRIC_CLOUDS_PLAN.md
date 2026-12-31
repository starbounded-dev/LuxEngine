# LuxEngine Volumetric Clouds Plan
 
Planning document. First written 2026-11-17 on `feature/volumetric-clouds`; **revised 2026-12-28**
against `dev` at `81c8478b`. It describes work that has not been built. What exists today is
described by `.claude/docs/Architecture-LuxEngine.md`, which is the authority; `docs/` is history (see
`CLAUDE.md`). The ledger in Part 0 was re-read in source for this revision. Nothing was built,
launched or measured.
 
**What changed in this revision**
 
- **Placeable cloud volumes come first** (Part B): cumulus built from groups of soft ellipsoids, after
  Jiménez de Parga & Gómez Palomo 2018. The Horizon-style sky layer moves to Part C and reuses
  Part B's march, lighting and composite.
- **The sky atmosphere is mostly done.** A physical sky and its image-based lighting landed since
  November, so old phases A1 and A3 are closed. Only aerial perspective (A2) is left, and it no longer
  blocks clouds.
- **One `VolumeMaterial`** is shared by every volume type, so fog, smoke and fire can follow (Part D).
- **Rasterization and path tracing are both v1 targets** (owner, 2026-12-28), from one density function and
  one material. The raster result stays physically based and is calibrated against the path tracer.
- Old phases B1-B6 are now split between V1-V7 and C1-C3.
 
**Goal card**
 
- **Goal:** a volumetric system in the Vulkan renderer, whose first feature is ray-marched cumulus
  clouds you can place, approach, go around and fly through, **in both the raster renderer and the path
  tracer**.
- **Success:** in the editor and in Runtime, clouds are lit and depth-correct in front of and behind
  geometry; they react to the sun; thick clouds stay bright on the sunlit side; they cost **under 1 ms
  at 1080p on the RTX 4070 Ti** in raster (march + denoise + composite + cloud shadows); with no cloud in the scene they cost
  nothing (no pass, no memory, no path tracer slowdown); existing scenes and projects load unchanged.
  Switching between raster and path tracing keeps the same cloud shape, brightness and ground shadow.
- **Customization:** every cloud parameter is editable live, and its UI is built in the same phase as
  the feature it controls.
- **Non-goals for v1:** raster clouds in SSR or refraction (the path tracer gets both for free); raster
  clouds lit by point, spot or area lights; clouds in baked lightmaps, GI probes and the hybrid
  ray-traced passes; orthographic cameras; VR stereo; a C# API; an in-game UI.
- **Emphatic constraint (owner's words):** *no temporal rendering, ghosting is a red line*. No
  history, reprojection or accumulation in raster. Quarter-res, spatial reconstruction only. The path
  tracer's existing running mean is allowed because it restarts whenever anything changes.
- **Raster stays PBR (owner's words: "keep the rasterize render PBR").** Surface shading is not changed
  except that sunlight is multiplied by cloud transmittance. Clouds use physical units, a normalized phase
  function and energy-conserving integration. No "powder" term or other look-only trick.
 
## Decisions this plan is built on
 
| Decision | Choice | Who | Consequence |
|---|---|---|---|
| Temporal reprojection / history | **None** | owner (standing rule) | The budget is paid in resolution and sample count |
| GPU budget | **< 1 ms**, quarter-res at 1080p | owner | Measured in V3 before lighting is written |
| Order | **Placeable volumes, then the sky layer** | assistant, delegated by owner 2026-12-28 | Smallest first step; Part C reuses Part B |
| Authoring of placeable clouds | `VolumetricCloudComponent` on an entity | proposed 2026-12-28 | The transform places the cloud; needs every step of the component playbook |
| Settings home of the sky layer | Scene-level struct beside `PostProcessSettings` | owner (2026-11-17) | Applies to Part C only |
| Renderers | Raster **and** path tracer | owner 2026-12-28 | One `SampleCloudDensity` and one `VolumeMaterial`; path tracer is the reference |
| Volume look | One `VolumeMaterial` struct + one shader include | proposed 2026-12-28 | Shape code never contains lighting code |
| Cached sunlight | Small 3D grid per cloud, rebuilt when its inputs change | proposed 2026-12-28 | A cache of current inputs, not history |
| Multiple scattering | Octaves of single scattering | assistant | Real extra bounces are an offline technique |
| Deleted cloud code | **Fresh implementation**; `git show e878071a^` is reference only | assistant | It never executed |
| Per-pixel jitter | Interleaved gradient noise in the shader | assistant | Add a blue-noise asset only if V6 shows patterning |
| Frame position | After SSR Composite, **before** Transparent Forward | assistant | Transparents and particles draw over clouds |
| Quality category | New `Atmosphere` category | assistant | Old projects load: categories are a name-keyed map |
 
## Part 0 — Where we are (ledger, re-read 2026-12-28)
 
| Capability | State | Evidence |
|---|---|---|
| Volumetric clouds | ❌ None. Old code removed in `e878071a`, never executed | no `VolumetricCloudComponent` in `Core` or `Editor` |
| Physical sky | ✅ **New.** Clear-sky cubemap (up to 512²) with multi-scattering | `Renderer::CreateSkyEnvironment` (`Renderer.cpp:1565`), `AtmosphereSky.glsl`, `AtmosphereMultiScattering.glsl` |
| Sky drives image-based lighting | ✅ **New.** Irradiance rebuilt when the sun turns more than about 0.05° | `CreateSkyEnvironment`, `Scene.cpp:3425-3435` |
| Sun colour through the atmosphere | ✅ **New.** Shader function, no LUT; it loops, so do not call it per march step | `AtmosphereSunTransmittance` in `Atmosphere.glslh` |
| Aerial perspective | ❌ None | no pass in `SceneRenderer.cpp` |
| Height fog | ✅ **New.** Analytic, compute, after Particles and RTReflections | `HeightFogPass` (`SceneRenderer.cpp:12411`), `PostProcessing/HeightFog.glsl` |
| Scene settings surviving Play | ✅ **Fixed.** Both copy paths now carry post-process settings | `Scene.cpp:254`, `:2800` |
| Docs still list removed features | ⚠️ Stale: clouds, "temporal" passes, cloud/atmosphere/fog components | `Rendering.md:272-274`, `Architecture-LuxEngine.md:423,665-666` |
| Sun | ✅ `DirectionalLights[0]`, direction toward the light, physical units | `Rendering.md § The sun's direction`, `PhysicalLight.h` |
| Depth | ✅ reverse-Z, sky = 0 | `Buffers.glslh` |
| 3D images | ⚠️ **Built, unproven.** Creation, views and reflection types exist; no engine shader uses `image3D` or `texture3D` | `Image.h:90,104`, `RHIResources.cpp:174`, `ShaderReflection.h:38-42` |
| Tiling sampler | ✅ `r_RepeatSampler` (set 3, binding 4) | `Samplers.glslh:8` |
| Noise | ⚠️ Gradient, fBm and Voronoi exist but are **not periodic**; baked volumes would seam | `LuxNoise.glslh` |
| Scaled-effect pattern | ✅ `EffectResolutionScale {Full, Half, Quarter}` | `SceneRenderer.h:282` |
| Upsample lesson | ⚠️ SSR's alpha-weighted upscale bled dark texels and was replaced | `SSRCompositePass` |
| Quality tiers | ✅ 7 categories | `SceneRenderer.h:90` |
| Blue-noise texture | ❌ None found | grep |
| Path tracer media | ✅ Homogeneous fog, optionally in a sphere: free-flight sampling, HG phase, light and environment sampling with MIS | `TraceBounces`, `MediumDirectLight`, `EnvironmentMediumLight`, `FogToLight` in `PathTraceCommon.glslh` |
| Path tracer varying density | ❌ None | same file |
| Path tracer push constants | ⚠️ 112 bytes, shared by many kernels: put clouds in a buffer instead | `PathTracePush`, `PathTraceCommon.glslh:13` |
| Accumulation restart | ✅ Hash of camera, lights, fog, materials | `PathTracePass.cpp:966-1046` |
 
## Part 1 — Design
 
**Three separate pieces.** Keep them apart so each volume type reuses the other two:
 
1. **Density source:** answers "how dense is it here?" Part B: ellipsoid groups. Part C: a sky layer.
   Part D: fog, smoke, imported grids.
2. **`VolumeMaterial`:** how the medium treats light.
3. **The two integrators:** raster march + denoise + composite, and the path tracer. Neither may have its
   own copy of the density or material code.
 
**Data flow.** Components are collected on the main thread into `FrameRenderPacket` by
`BuildRenderPacket*`. `SceneRenderer` reads only the packet. Shapes are generated on the CPU from a
seed, only when parameters change.
 
**Passes** (gated: absent when no cloud is active)
 
```
... Deferred Lighting -> Area Lights -> SSR -> SSR Composite
    -> Cloud Light Volumes (compute, only for clouds whose inputs changed)
    -> Cloud March (quarter-res compute) -> Cloud Denoise -> Cloud Composite
    -> Transparent Forward -> Particles -> RTReflections -> Height Fog -> ...
```
 
**Shape.** A cloud is a bounding box plus a list of ellipsoids (the paper uses about 35 spheres).
Centres come from a clamped 3D Gaussian, radii shrink away from the centre, the bottom is flattened.
Ellipsoids fully inside another are dropped, and optionally some near the core: the paper reports about
20% fewer spheres and 30% better frame rate for that. Proposed limits, to be set by V3's numbers: 64
ellipsoids per cloud and 16 active clouds.
 
**Density.** Soft falloff from each ellipsoid's centre, max over overlapping ellipsoids, eroded by a
pre-baked tiling fBm volume. It lives in one include, `CloudDensity.glslh` (**NEW**), as
`SampleCloudDensity(cloud, p)`, returning 0 to 1. Inside, it either evaluates ellipsoids or reads the
shape baked into a small per-cloud 3D texture. V3 measures both and keeps one **for both renderers**; the
path tracer samples density many times per ray, so constant cost matters more there.
 
**Raster march.** Ray/box per cloud, ray/ellipsoid inside it, hits insertion-sorted by entry. Walk the merged
intervals with a cursor so overlaps are marched once and gaps are skipped (the paper's "no duplicate
tracing"). Each step evaluates every candidate covering it, or seams show. Front to back, stop near
zero transmittance, end at scene depth, longer steps far away. Overlapping clouds share one sorted list.
 
**`VolumeMaterial`.** Physical values only, per metre: density scale, scattering colour, absorption colour,
anisotropy `g`, emission (zero for clouds). Both renderers read it. Shadow density scale and the octave
factors are **not** material values: they are raster approximation settings, and the path tracer ignores
them. Shadow density scale defaults to 1; any other value departs from the reference, and its tooltip
says so.
 
**Raster lighting.**
- *Light volume:* per cloud, in cloud-local space, holding optical depth toward the sun. The paper
  uses 20³ on the CPU; use compute. Rebuild when shape, density, rotation, scale or the relative sun
  direction changes. Moving a cloud does not rebuild it. It is baked from the smooth shape with the
  erosion's **average** instead of its animated detail, so wind does not force a rebuild and the mean
  density still matches.
- *Integration:* `S = sigma_s * (sun + ambient) + emission`, then
  `L += T * S * (1 - exp(-sigma_t * ds)) / sigma_t`.
- *Multiple scattering:* 2-4 octaves reusing one light-volume sample, each weakening contribution,
  extinction and `g`. Keep contribution ≤ extinction factor so energy is not gained.
- *Sun and ambient:* sun colour once per cloud, not per step; ambient from the sky irradiance.
  Physical units throughout, so auto-exposure treats clouds like any surface.
  Ambient is the sky's phase-weighted mean radiance; check the irradiance map's π convention.
- *Cloud shadows on surfaces:* needed for PBR and to match the path tracer. The light volume already holds
  the answer: intersect the surface's sun ray with each cloud box and read the optical depth where it
  enters. Multiply `exp(-tau)` into the directional light where `DirectionalFogTransmittance` is applied
  (deferred and transparent). No extra shadow map. The same lookup lets one cloud shadow another.
 
**Path tracer.** Clouds are a second medium in `TraceBounces`, beside the fog.
 
- *Scattering:* **delta tracking** through each cloud's box. The density function is at most 1, so
  `max(sigma_t) * densityScale` is a safe upper bound; sum the bounds where boxes overlap. Unbiased, no
  step size. Handle coloured extinction with per-channel weights, as the fog code does.
- *Fog and clouds together:* sample a scatter distance for each and take the nearer. Apply the other
  medium's weight only up to that point.
- *Shadow rays:* **ratio tracking** gives cloud transmittance toward any light or the sky. Multiply it in
  wherever `FogToLight` and `FogTransmittance` are used by the path tracer. Ground shadows, reflections and
  light through glass then work without special code. Unlike unbounded fog, clouds also attenuate the sun.
- *Bounces:* a white cloud needs far more scatter events than `MaxBounces`, and cutting them darkens it.
  Give clouds their own limit per quality tier plus Russian roulette, following the subsurface walk, which
  already does not use up bounces. A reference setting uses a very high limit.
- *Inside glass or subsurface objects:* no clouds, same rule as the fog (`g_InObject`).
- *Data:* a storage buffer of clouds plus the shared textures. Not push constants.
- *Permutation:* cloud code is behind `LUX_CLOUDS`, compiled only when a scene has clouds. Path tracer
  pipelines take 15-35 s to compile cold, and other kernels include the same file and do not bind clouds.
- *Accumulation:* add the cloud data and wind time to the signature, so changes restart it. Moving wind
  would restart it every frame, so **wind is frozen by default while path tracing**, with a toggle.
- *Fast mode and Ray Reconstruction* reuse earlier frames guided by the G-buffer, which has no clouds, so
  clouds would smear. **Both turn off while a cloud is active**, falling back to the plain path tracer, and
  the panel says why. Same for ReSTIR DI, SER and wavefront until each is given clouds.
- *Raster cloud passes* are skipped while the path tracer produces the image, or clouds appear twice.
 
**What must match, and what will not.** Shape, extinction, colour and units match by construction. Raster
approximates multiple scattering, sky light inside the cloud, and geometry shadowing a cloud; those are
measured against the path tracer rather than assumed.
 
**Height fog.** Height fog runs later and uses geometry depth. **Accepted in v1**, because the error is
small: the fog shader caps its distance at `MaxDistance` (100 m by default), so a cloud farther than that,
with open sky or equally distant geometry behind it, gets exactly the fog it should. Only clouds nearer
than `MaxDistance` are over-fogged. V6 checks that case; if it looks wrong, fog the cloud by its mean hit
distance and have the fog pass skip the cloud's share.
 
**Resource lifetime.** Noise and light volumes are renderer-owned, created on first use and freed
through `Renderer::SubmitResourceFree`. Pipelines are created once, never per frame.
 
## Part 2 — Phases
 
Each phase builds, runs in the editor, verifies on its own and leaves the engine shippable. New files
need `scripts\Win-GenProjects.bat`. Implement through `/dev`, review with `/cr`. **Do not launch the
editor without explicit OK that turn** (standing rule).
 
### Phase 0 — Baseline and docs
 
- `/profile` the Benchmark and sample scenes at 1080p; write the numbers down.
- Docs only: remove the features listed as stale in Part 0 from `Rendering.md` and
  `Architecture-LuxEngine.md`; list the height fog and sky that do exist.
 
**Exit:** baseline recorded, docs match source.
 
### Part A — Sky atmosphere
 
- **A1 (physical sky): closed.** Shipped as a cubemap sky instead of a sky-view LUT.
- **A3 (sky drives image-based lighting): closed.** Shipped with a sun-movement threshold.
- **A2 (aerial perspective): open, deferred until after V7.** Distant geometry and clouds fade toward
  the sky colour. Needed by Part C, where clouds sit 30-60 km away; not by nearby clouds. Budget < 0.3 ms.
 
### Part B — Placeable cloud volumes
 
#### V1 — 3D texture proof and noise
 
- Create a `Texture3D` storage image, write it in one compute shader, sample it with
  `r_RepeatSampler` in another, read it back.
- Add periodic variants to `LuxNoise.glslh`; leave the existing functions alone.
- `CloudNoiseBake.glsl` (**NEW**): start with one 64³ fBm volume, 5 octaves as in the paper. Go to 128³
  only if tiling shows.
- Debug slice view.
 
**Verify:** round trip correct; the volume wraps without a seam; two bakes are identical.
**Exit:** 3D images work, or the exact failure is recorded and fixed first.
 
#### V2 — Component and shape generator
 
- `VolumetricCloudComponent` (**NEW**): seed, ellipsoid count, extents, softness, erosion, noise scale,
  wind, `VolumeMaterial`. Follow the whole "Add a new component" playbook: copy, duplicate, prefab,
  serialize both ways, inspector, packet capture.
- CPU generator, and a debug wireframe of the ellipsoids and bounds.
 
**Verify:** same seed gives the same cloud; it survives save/load, duplicate, prefab and Play.
 
#### V3 — Unlit march
 
- `VolumetricClouds.glsl` (**NEW**): quarter-res compute writing colour + transmittance and mean hit
  distance.
- Views: density, transmittance, step count.
 
**Verify:** correct from outside, at the edge and inside; geometry hides clouds and clouds hide
geometry; no vertical flip; no seams between ellipsoids.
**Stop rule:** if the march alone is over **0.6 ms**, first try fewer steps, tighter bounds and fewer
ellipsoids. If it is still over, stop and re-plan with the owner.
 
#### V4 — Path tracer
 
Comes before raster lighting on purpose: it is the reference V5 is tuned against.
 
- `VolumeMaterial.glslh` (**NEW**) and the path tracer design from Part 1, in `PathTrace.glsl` and its cutout
  variant. Extend `tests/rendering/run_path_trace_check.py`.
 
**Verify:**
- *Transmittance:* a cloud with constant density matches `exp(-sigma_t * d)`.
- *White furnace:* a non-absorbing cloud in a uniform environment becomes invisible at the reference bounce
  limit.
- *Convergence:* noise falls with samples, no fireflies or NaN; fog plus cloud together is still correct.
- Ground shadow, mirror reflection and a cloud seen through glass all appear.
- With no cloud, path traced captures are bit-identical and no slower.
- Report ms per sample; there is no fixed budget for this mode.
 
#### V5 — Raster lighting
 
- `CloudLightVolume.glsl` (**NEW**), Henyey-Greenstein, octaves, ambient, cloud shadows on surfaces.
- Tune the octave factors once against V4 captures, then ship them as fixed defaults.
 
**Verify:** against the path tracer at three sun angles (front, side, behind) and noon plus sunset, the
cloud's mean luminance and the ground shadow's are within about 10% (proposed; record the real numbers); a
non-absorbing cloud under uniform light with no sun disappears; compare 1 octave with the full set; thick clouds are not flat grey; lowering shadow density
scale brightens the inside without changing the outline; a noon-to-sunset sweep has no NaN or negative
values; a still scene rebuilds no light volume; still within budget.
 
#### V6 — Denoise and composite
 
- `CloudDenoise.glsl` and `VolumetricCloudComposite.glsl` (**NEW**): edge-aware blur, then a depth-aware
  upsample that is **never weighted by alpha**, then `scene * T + L`.
- Check a cloud nearer than the height fog's `MaxDistance` (Part 1).
 
**Verify:** fast pans and spins show no trail; thin objects (fences, wires) have clean edges;
march + denoise + composite + cloud shadows **< 1 ms**.
 
#### V7 — Tiers, tests, shipping
 
- `QualityCategory::Atmosphere` with step, octave and light-volume tiers; path tracer cloud bounce limits per tier; its serializer key.
- Shaders in the engine pack (`tests/shaders/check_engine_pack.py`), Linux compile, runtime export.
- A cloud golden scene captured in **both** renderers; existing goldens unchanged with no cloud. Memory released when the last cloud
  goes away.
- Update `Rendering.md`, `Architecture-LuxEngine.md`, `README.md`, `docs/Editor/`, and row R8 of
  `docs/FEATURE_CATALOG_2027.md`, which still defers clouds to 2028.
 
**Rollback for V1-V7:** no component in the scene means no pass; revert the commit.
 
### Part C — Sky cloud layer (after A2)
 
Reuses the material, lighting, denoise and composite from Part B. Only the density source is new.
 
- **C1 — Layer density:** a shell between two altitudes on a planet sphere. Horizon's noise set: 128³
  RGBA8 base (Perlin-Worley + three Worley), 32³ detail, 128² curl, about 8.1 MB. Density = base noise ×
  height gradient × coverage, eroded by detail. Cheap samples until a hit, step back, full samples,
  cheap again after several empty ones.
- **C2 — Layer lighting:** 6-sample cone toward the sun (a per-cloud light volume does not fit a layer
  this large), sun colour by altitude, aerial perspective by hit distance.
- **C3 — Settings:** scene-level `CloudLayerSettings`, serialized as a new block (absent = off), presets
  (Clear, Fair-weather cumulus, Overcast, Storm).
 
**Budget:** placeable clouds and the layer together stay under 1 ms.
 
### Part D — Other volumes (later, each needs its own go-ahead)
 
- **Local fog:** uniform density in a box or sphere, light shafts from shadow maps.
- **Smoke and fire:** a temperature field, in both renderers, driving blackbody emission.
- **Imported volumes:** density and temperature grids from `.vdb`, converted at import to an engine
  format. Any library must pass the Product Principle (size, license) and be approved first. Grid names
  are case sensitive: list the ones found when one is missing. Cap memory.
- **More cloud shapes:** L-system grammar; from a mesh, one ellipsoid per triangle at 300-700 triangles.
  That is far over V2's limit, so bake it into a density volume instead of marching it directly.
 
## UI
 
- **Placeable clouds** are edited in the component's inspector, added in V2-V5 with the features.
- **Cloud Debug Panel** (`Editor/Source/Panels/CloudDebugPanel`, **NEW**, from V3):
 
| Tab | Controls | Added in |
|---|---|---|
| **Dbg View** | Off, Density, Transmittance, Step count, Mean hit distance, Light volume slice, Noise slice, Upsample weights; GPU time per pass; Reload shaders | V3-V6 |
| **March** | Max steps, step min/max, far step scale, denoise strength, octaves | V3-V6 |
| **Layer** | Base altitude, thickness, billow, height shaping, noise frequency, coverage min/max, weather, presets | C1-C3 |
 
- Cost controls edit the `Atmosphere` quality category and mark it `Custom`; they are saved in the
  project file. Look controls are saved with the scene.
- Every slider has a tooltip with units, a reset, and the clamp the shader assumes.
- The panel is editor-only. A painted weather map is a follow-up.
- **ImGui audit every phase** (`Conventions.md`): `Push/Pop/Begin/End` balanced on every path, unique IDs.
 
## Part 3 — Verification beyond the phases
 
One golden scene per part, with a fixed sun and fixed wind time, captured through `LUX_GOLDEN_*`. A
changed golden is shown to the owner. A scripted fast pan proves the absence of ghosting. Report the
test scene with every timing, and say plainly what was not run.
 
## Part 4 — Risks
 
| Risk | Likelihood | Early detection |
|---|---|---|
| 3D images do not work end to end | medium (never used) | V1 |
| Under 1 ms is not reachable without history | medium | V3 stop rule |
| Many ellipsoids under one pixel make the march slow | medium | V3 step-count view, camera inside a dense cloud |
| Jitter pattern visible without temporal resolve | high | V6; blue-noise texture or stronger blur |
| Quarter-res edges against thin geometry | medium | V6 |
| Path traced clouds are noisy or slow | high (many bounces, no denoiser) | V4 ms per sample and noise curve |
| Raster and path tracer drift apart | medium | shared density include; V5 comparison kept as a test |
| Cloud permutation makes the editor freeze on first use (cold compile) | high | V4; the pipeline cache makes later runs instant |
| Many clouds rebuilding light volumes together when the sun moves | medium | V5; measure a day-night cycle, shrink the grid if needed |
| `(set, binding)` collision | medium | grep every slot at the time of use; a collision log line is a build break |
 
## Part 5 — Questions
 
**Settled 2026-12-28** (the owner delegated these choices; reopen any of them if the result looks wrong)
 
1. **Order:** placeable clouds first. They need only one 3D noise texture and no aerial perspective, and
   the sky layer reuses everything they build.
2. **Height fog over clouds:** accepted in v1 (see Part 1).
3. **Light-volume rebuilds:** never spread across frames. A cloud lit by an old sun is lag, too close to
   the no-history rule. If a rebuild costs too much, use a smaller grid.
4. **Sky layer budget:** it shares the 1 ms with placeable clouds. Revisit with C1's numbers.
5. **VR:** clouds stay off in VR for v1.
 
**Still open, answered by the work itself**
 
6. Octave factors: start near 0.5, then fit them to the path tracer in V5.
7. Can Fast mode and Ray Reconstruction support clouds later without smearing?
8. Does the editor's undo cover scene-level structs (Part C)? If not, say so in the panel.
 
**What would invalidate the plan:** V1 showing 3D images unusable, or V3 far above budget.
 
## Part 6 — Research notes (compacted)
 
**Added 2026-12-28**
 
- **Ellipsoid clouds:** Jiménez de Parga & Gómez Palomo 2018, *Symmetry* 10(4), 125
  ([paper](https://doi.org/10.3390/sym10040125)). Source of the shape model, no duplicate tracing, the
  cached light grid and the later mesh and L-system shapes. **Taken differently here:** front to back
  instead of back to front; light grid on the GPU instead of the CPU; longer steps far away (its text
  says the opposite). It ignores half of the scattered light, hence the octaves. Its equations were not
  available in the copy read, so the formulas here are standard forms, not its own. Its speed target was
  30 FPS on 2007-2017 cards and says little about a 1 ms budget.
- **Volume material:** Maxon, "Volumetric rendering"
  ([article](https://www.maxon.net/en/article/volumetric-rendering)). Source of the material controls and
  Part D's volume types. It describes Redshift, an offline renderer: take the model, not the sample
  counts or brute-force bounces, and do not copy its falloff defaults.
 
**From 2026-11-17** (mostly Part C)
 
- **Concept (verified from the slides):** Horizon uses two 3D textures and one 2D: a 128³ RGBA base
  (Perlin–Worley + three Worley), a 32³ detail (Worley), and a 128² curl texture for distortion; cheap
  march until a cloud hit, step back, full samples, cheap again after empty samples, early exit at
  alpha 1; 64 to 128 potential samples; **6 light samples in a cone** with the last far away. Beer's
  law plus a "powdered sugar" term and HG phase. [Schneider/Vos 2015](https://www.advances.realtimerendering.com/s2015/The%20Real-time%20Volumetric%20Cloudscapes%20of%20Horizon%20-%20Zero%20Dawn%20-%20ARTR.pdf)
- **Pitfall:** Horizon's raw approach cost "around 20 milliseconds"; Guerrilla made it fit with a
  1/16 per-frame update and reprojection. **That route is rejected here (no temporal); the budget is
  paid in resolution and sample count instead.** Same source.
- **Prior art:** Hillaire's 2020 sky paper and slides settle on **octaves of single scattering**
  after Wrenninge for clouds, and a LUT-based sky; reference implementation is MIT-licensed
  ([UnrealEngineSkyAtmosphere](https://github.com/sebh/UnrealEngineSkyAtmosphere)). Take ideas, not
  code, unless the licence notice is carried. [Hillaire 2020 slides](https://blog.selfshadow.com/publications/s2020-shading-course/hillaire/s2020_pbs_hillaire_slides.pdf);
  [Frostbite 2016](https://media.contentapi.ea.com/content/dam/eacom/frostbite/files/s2016_pbs_frostbite_sky_clouds.pdf)
  (**not fetched**: over the 10 MB limit; the brief's formula `L = (S − S·T)/σt` is the Frostbite
  volumetric integration and was not re-verified here).
- **Prior art:** Wrenninge's octave scheme has a, b, c (attenuation, contribution, eccentricity
  attenuation); constants not confirmed this session.
  [Wrenninge 2015](https://history.siggraph.org/wp-content/uploads/2022/10/2015-Talks-Wrenninge_Art-Directable-Multiple-Volumetric-Scattering.pdf)
- **Rejected:** *Nubis Evolved* "temporal upscaling for fast clouds" (conflicts with the standing
  rule; the Guerrilla abstract itself says the result is delivered without temporal upscaling, the
  GDC listing says otherwise, so treat the temporal part as unreliable either way).
  [Nubis Evolved](https://www.guerrilla-games.com/read/nubis-evolved)
- **Out of scope:** Nubis Cubed (2023) moved to a voxel renderer and away from the 2.5D approach
  used here. [Nubis Cubed](https://www.guerrilla-games.com/read/nubis-cubed)
- **Owner-supplied leads, unread:** the "Chlorophyll Engine" video ("10M Trees - 15km² Test",
  title only; the page text had no technical content) and the r/Project_NervLand subreddit (Reddit
  fetch is blocked here). Nothing in them is used by this plan. Unverified search leads on open
  Vulkan cloud work, for later reading: Project Marshmallow (Horizon clouds in Vulkan, cloud shadows
  on terrain), CIS 5650 "Frostnova" (Nubis³ in Vulkan), and a hybrid sparse voxel-noise cloud paper.
- **Owner-supplied UI reference (screenshots from the NervLand post, 2026-11-17):** a "Cloud Debug
  Panel" with Dbg View / March / Art / Gen tabs. It reveals parameter vocabulary only (e.g. an
  SDF-style skip step, ambient sampled over N directions, distance LOD with a far weather map,
  orbit shading); its frame-time readout and internals are not independently verified and none of
  its algorithms are adopted.
- **Still unknown:** exact multi-scatter constants; whether a blue-noise asset is needed.
 
## Follow-ups (not in this plan)
 
Raster clouds in SSR and refraction; local lights on raster clouds; clouds in baked lightmaps and GI probes;
clouds in Fast mode, Ray Reconstruction, ReSTIR, SER and wavefront; cirrus 2D layers; lightning
and internal lights; VR stereo; orthographic; a C# API; a painted weather map; a Nubis Cubed-style voxel
path.

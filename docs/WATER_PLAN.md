# Water plan

Point-in-time record (2026-12-30), branch `feature/water` from `feature/volumetric-fog` (1468c21d).
It is the water part of the Red Dead Redemption 2 atmosphere work, plus what a complete water feature
needs in this engine. The talk covers water reflections only (slides 71-72): screen-space rays without
volumetrics, then fog applied along the reflected ray.

## Goal

Lakes, ponds, seas and rivers that look real in raster (ray tracing where it helps), can be edited in
the editor, changed in game and driven from C#, float rigid bodies, and cost nothing when a scene has
no water. No path tracing.

## Design

- **No water mesh.** A compute pass intersects the view ray with each body and marches the wave
  heightfield. No LOD system, real wave silhouettes, any body size.
- **One wave source.** `Renderer/Water/WaterWaves.h` builds a seeded directional spectrum on the CPU.
  The GPU gets the same waves in a uniform buffer; buoyancy and C# height queries evaluate the same
  formula on the CPU. No GPU readback. Sharpened sines, height only, so a query is one evaluation.
  An FFT ocean was not chosen: it needs readback or a second CPU path for floating objects.
- **Bodies are patches.** A rectangle or ellipse is one patch. A river is one sloped patch per pair of
  neighbouring child entities of the water entity (move them with the normal gizmo), with flow along
  each segment.
- **The surface writes depth.** After the compute pass, a full-screen pass writes the water depth into
  the scene depth, so clouds, fog, transparent meshes, particles and depth of field sort against it.
  The compute pass keeps the bed depth it read for refraction. Hi-Z is built earlier, so culling still
  sees the bed.
- **Reflection order:** ray traced (when the GPU supports it and it is on), else screen-space; a miss
  takes the reflection probe or the sky with clouds and fog. Fog along the reflected ray is added to
  screen-space hits and the sky, not to probe or ray-traced reflections.
- **Under water** the air fog passes are skipped; the water has its own haze.

## Stages

| Stage | What it adds |
|---|---|
| W1 | Component, wave spectrum, marched surface, depth write, lake rectangle and ellipse |
| W2 | Refraction, per-channel absorption and scattering, light through wave crests, sun glint |
| W3 | Reflections: screen-space, probes, sky, clouds, fog, ray traced option |
| W4 | Foam on shores, crests and fast river water; caustics on the bed |
| W5 | Underwater: seen from below, total internal reflection, haze, light shafts, waterline |
| W6 | Rivers with slope and flow |
| W7 | Buoyancy, drag, current pushing bodies, ripple rings where bodies cross the surface |
| W8 | Inspector, in-game panel, quality settings, serialization, C# API |
| W9 | Tests, a test scene and pictures, Release export, GPU timings, docs, README |

## Choices made without asking (easy to change later)

- Settings that describe one lake live on the component; quality settings live with the renderer.
- Water is not drawn for orthographic cameras.
- Planar reflections are left out: they render the scene a second time. Screen-space and ray-traced
  reflections cover the same need.

## Not planned

Waterfalls, splash particles, breaking surf, boats' wakes as a fluid simulation, characters swimming
(the character controller ignores water), water in the path tracer.

## Status (2026-12-30)

W1 to W9 are built. Measured on an RTX 4070 Ti, Release, 1920x1080: the water pass is 1.4 to 2.0 ms above water
and 2.7 ms underwater; a scene without water has no water pass.

Checked: `tests/rendering/run_water_unit_tests.py`, `tests/water/run_water_checks.py` (save, load, copy, prefab,
floating, sinking, current, ripples), pictures of the test scenes (with fog, clouds, transparent panes, from the
waterline and underwater), ray-traced reflections, a Debug run with synchronization validation (nothing from the
water; the fog's 3D textures give a forward-compatibility warning), and a Release export.

Not checked: Linux, the inspector, Renderer card and F6 tab clicked by hand, the C# calls from a script, rings
and foam in motion, particles over water.

Known: the exported test game (a Dist build) lost the GPU on 3 of 4 starts, also with no water in the scene. That is
issue 276, which dev already has. A Release export ran 6 of 6 starts. Cloud shade on the water's sun glint comes from the cloud
sky map as seen from the camera, not from the cloud shadow map.

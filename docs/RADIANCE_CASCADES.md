# Radiance cascades for ray-traced diffuse GI

Radiance cascades (RC) are an opt-in trace stage for the existing RTGI pass (`SceneRendererOptions::RTGIRadianceCascades`, saved per scene as
`RayTracedGI.RadianceCascades`). They are a **realtime diffuse GI approximation, not path tracing**. They do not replace the path tracer
(`EnablePathTracer`) or the offline reference workflow.

## What it does

| Stage | Pass | Work |
| --- | --- | --- |
| Probe placement | `RadianceCascadeProbes.glsl` | A primary ray per probe on the pixel grid writes position and normal into a probe atlas. |
| Parent links | `RadianceCascadeLinks.glsl` | One segment ray per probe and bilinear parent: can the parent see the probe? Merge weights are multiplied by it, so a wall thinner than the parent spacing does not pass light. |
| Cascade trace and merge | `RadianceCascadeTrace.glsl` | One dispatch per level, last level first. Each ray covers a world interval. A hit returns emission plus one sampled direct light. A miss takes the merged radiance of the four surrounding parent probes, weighted by depth and normal. The last level sees the environment. |
| Resolve | `RadianceCascadeResolve.glsl` | Per pixel: primary ray, then a depth/normal-weighted cosine integral of the four nearest level-0 probes, written to the RTGI images with the same history blend as `RTGITrace.glsl`. |

The RTGI filters, temporal denoiser, half-resolution upscale and composite run unchanged afterwards.

Layout constants (`RadianceCascades.h`, `RadianceCascadeCommon.glslh`; keep the two in step):

- Level `i` has probes every `Spacing << i` pixels (default 8) and a `(4 << i)^2` octahedral tile, so every level traces the same ray count (`W*H/4` at the default spacing).
- Level `i` covers `[0, r0 * 4^i]` metres from its probe and the last level is open-ended. `r0` is `Cascade Range`, default 0.25 m. Default levels: 5. Intervals start at the probe, not at the end of the level below: a parent sits up to half its spacing from the child, so a parent interval that began past a thin occluder saw light the child could not (thin-wall leak 0.13 of the lit side with classic intervals, 0.008 now). A hit ends the ray, so nothing is counted twice.
- Push constants are the shared `PathTracePush`: `Counts.z` packs level/levels/log2 tile/spacing, `MediumCenter.w` is `r0`. Shader bindings are set 1, 200-208.

## Limits

- One bounce: ray hits take emission plus one direct-light sample; indirect light at a hit is not gathered, so multi-bounce colour bleed is weaker than the path tracer.
- No fog, glass or subsurface transport; the world-space interval lengths are fixed rather than scaled with camera distance.
- Rays below a probe's horizon are skipped, so depth-discontinuity edges can darken slightly.
- Takes precedence over ReSTIR GI reuse and NRD while on. Perspective and orthographic views both use the same code, but only perspective has been measured.
- The hard band under the Cornell box ceiling lip and the smear on the red wall seen in earlier captures came from the raster area-light shadow maps (self-shadowing inside the 120 degree shadow cone), not from RC. The receiver-plane depth bias in `ShadowMapping.glslh` removed them.

## Measured (RTX 4070 Ti, Windows, `GI_CornellDark` and `GI_CornellBox`, frame 400)

| Quantity | Result |
| --- | --- |
| RMSE vs 256-sample path-traced reference (Release, 8-bit) | raster only 0.0735, per-pixel RTGI 0.0325, radiance cascades 0.0415 |
| Settled RC vs settled per-pixel RTGI | RMSE 0.0186 |
| Colour bleed on the back wall (R-G, near red / near green wall) | +0.066 / -0.004 |
| Vulkan validation (Debug) | no messages |
| GPU time, 1920x1080, Release, whole frame median | no GI 1.97 ms, per-pixel RTGI 3.38 ms, RC 2.84 ms (RC adds about 0.9 ms, RTGI about 1.4 ms) |
| Thin wall (`run_realtime_gi_visibility.py`): light past the partition, as a fraction of the lit side | per-pixel RTGI 0.010, radiance cascades 0.008 |
| Debug sync validation with resize, minimize and restore, Single and Multi | no validation messages |

Reproduce: `python tests/rendering/run_rt_sampling_check.py radiance_cascades [--config debug|release]`. Single scene, single GPU, 8-bit tone-mapped
captures: this is evidence of working behaviour, not a production gate.

## Not yet verified

- Thin walls other than the single partition fixture.
- Shader reload and scene change while RC is on; moving cameras and dynamic lights.
- Linux, AMD and Intel; Dist packages (the precompiled shader pack was rebuilt with the four cascade shaders and passes `tests/shaders/check_engine_pack.py`, but no Dist package was run).
- A closer comparison of the quality gap to per-pixel RTGI at equal ray counts and with the temporal denoiser on.

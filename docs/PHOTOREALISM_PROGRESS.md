# Real-time photorealism progress

Work on `feature/photorealism` began from `origin/dev` at `b1ea1b5b`. The target is a 1920 × 1080 raster or hybrid frame in 16.67 ms on the RTX 4070 Ti. The revised brief excludes captures. No rendered before/after comparison, movement inspection, path-traced run or frame-time claim is included. The ranking below is based on code and numerical evidence. Visual acceptance and performance remain open.

## Ranked findings

| Priority | Finding and scope | Cost and status |
| --- | --- | --- |
| 1 | The direct beam ignored the atmosphere used by the dynamic sky. A low sun could stay white and light a surface through the planet. | Implemented opt-in Atmospheric Sunlight. One 12-step integration per light packet and scalar sky rescaling. No additional render targets. |
| 2 | Directional soft shadows compared tilted receivers to a single depth and interpolated unrelated blockers. Three versions of cascade fading used reversed smoothstep bounds. | Implemented shared receiver-plane filtering and valid blends for hard shadows, PCF and PCSS. Same quality controls. The extra comparisons and changes to early exits need profiling. |
| 3 | Hardware multisampling was unused in the deferred path. Post-process SMAA cannot recover geometry coverage. | Implemented optional 2× and 4× visibility MSAA with single-sample shading. The extra D32 payload at 1080p is 15.82 or 31.64 MiB before padding. GPU time unmeasured. |
| 4 | Transforming a normal like a direction gives a 61.93° error for a 4× stretch of a 45° plane. | Implemented cofactor transform for the normal, linear transform for tangent and bitangent. Tested mirrored, sheared and degenerate cases. |
| 5 | The reflection lookup already integrates angle-dependent Fresnel. Applying it again makes dielectrics overreflect. | Corrected the shared split sum, reflection replacement and transparent shading. Reuses the shipped LUT. |
| 6 | A realtime probe grid can supply sky diffuse alongside unoccluded IBL. The RT reflection path has a fixed dielectric reflectance. | Audit grid validity and fallback energy before changing either. Check probe, SSR and RT agreement. |
| 7 | Direct sunlight on clouds has its own altitude response. Normal-map aliasing, overbright interiors, noisy night lighting and distant haze remain candidates. | Inspect existing code for duplicate contributions. No visual verdict. |

## Reproduction and evidence

- Run `python tests/rendering/run_surface_shading.py`. The harness compiles the actual GLSL arithmetic against GLM and compares it with `Sunlight.h`. All 804 elevation and turbidity comparisons passed within 0.00002 RGB vector distance. At turbidity 2 the linear beam fractions are (0.9436, 0.8735, 0.7711) overhead and (0.5616, 0.2655, 0.0707) at 5°. The finite-disc GGX peak agrees with numerical integration at three roughnesses. This approximation retains the centre light direction for masking and diffuse.
- With a 1 cm texel and 100 m depth range, the receiver test preserves a 10 cm blocker at offsets up to 24 texels on a slope. Backlit planes, silhouette fallback and zero-width fades passed. `python tests/rendering/run_shadow_shader.py` compiled and validated both deferred lighting fragments.
- The actual BRDF LUT passed smooth dielectric Fresnel and unit-reflectance mirror tests across every column. For a sample at view cosine 0.10, roughness 0.5, scale 149/255 and bias 25/255, the corrected 4% dielectric reflectance is 0.1214.
- Project and script template, workspace, managed audio and scripting checks passed after the initial Core build copied Coral. Cloud and water checks passed, including nine cloud regressions. No timings taken.
- The [fixture generator](../tests/rendering/make_photo_project.py) creates an isolated project under `bin/LuxPhoto`. The [credits](../tests/rendering/PHOTO_CREDITS.md) list the CC0 ambientCG textures, Poly Haven models and photographic references. Three fixture tests passed. The eight views cover an interior, noon, sunset, overcast, 48 lights at night, material swatches, foliage and a long sightline. They use fixed cameras and manual EV100 0. The bust tests a material only. These inputs predate the opt-in lighting control and retain their authored colours.
- The Debug solution produced fresh Core, Editor and Lux-Runtime binaries. The editor compiled 101 shader programs on the RTX 4070 Ti and the pack stamp matched (2644497650). Single-threaded Debug Play passed 57/57 checks, including the authored sky mode and C# toggles. The validation layer was loaded and the graphics log check passed. Total device memory peaked at 6319.5 MiB from a 3413.2 MiB desktop baseline. This measures the entire Play test, including other applications. Before the MSAA change, both Debug and Release Play passed 57/57 under each threading policy. Release Core, Editor and Lux-Runtime were rebuilt for that milestone.
- Start tests only in a disposable project under the shared GPU lock with an independent preferences directory, a game check and a continuous 8,000,000,000-byte total-device cutoff. A guard's total board usage includes the desktop and is not the feature's memory cost. Never collect timings during another build, editor or game.

The [sunlight guide](Editor/Surface-lighting.md) covers the controls. Technical references include [Microsoft's receiver-plane explanation](https://learn.microsoft.com/en-us/windows/desktop/DxTechArts/cascaded-shadow-maps), [Karis's split-sum derivation](https://www.gamedevs.org/uploads/real-shading-in-unreal-engine-4.pdf#page=6) and [Filament's image-based lighting equations](https://google.github.io/filament/main/filament.html).

## Visibility MSAA verification

Debug Core, Editor and Lux-Runtime rebuilt. Shader pack stamp 4157072270 passed. Coverage math tests passed for edges, slopes, sky and unrelated depth layers. Both Debug Play runs loaded Vulkan validation, passed the graphics check and confirmed depth, resolve, copy and render graph checks.

| Mode | Policy | Play | Whole board peak |
| --- | --- | --- | --- |
| 2× | Single | 57/57 | 6220.5 MiB |
| 4× | Multi | 57/57 | 6218.2 MiB |

These peaks include unrelated allocations and different thread policies. They cannot isolate the cost of MSAA. No image captures or timings. Next steps are Release and Dist builds of the MSAA revision, runtime format 48 round-trip checks, testing async meshlet readiness across both depth draws and measuring idle GPU cost. Visual quality, motion stability and 60 fps remain unverified. Thin primitives without a nearby shading sample and transparent edges remain limitations.

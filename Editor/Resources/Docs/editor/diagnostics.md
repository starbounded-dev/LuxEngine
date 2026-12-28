# Inspecting CPU and GPU timings

Open **Profiler** or **Renderer Debugger** from **View → Panels → Diagnostics**, the command
palette, or the Debugging workspace. Both history charts use CPU in amber, GPU in teal and
milliseconds on the vertical axis. The horizontal axis counts samples recorded while the panel
is visible; it does not measure seconds.

Profiler's CPU series is **main-thread work**. Renderer Debugger's CPU series is the **scene CPU
pass sum**. Their GPU series is the latest published scene command-buffer timing. These are
different scopes, can arrive at different times, and are not interchangeable with whole-frame
duration or FPS. The chart caption identifies its source.

- **Pause history** freezes the recorded samples. Other panel metrics remain live.
- **Resume history** records again and follows the newest samples.
- **Follow live** moves the range with the incoming samples. Pan, wheel-zoom or box-select inside
  the chart to leave follow mode and inspect a range. Recording continues until you pause; the
  latest 240 samples are retained.
- **Fit** restores the full retained history and its scale. Use Follow live to resume automatic
  range updates.
- Click **CPU**, **GPU** or **Budget** in the legend to hide or show that series. Hover the chart
  to read the nearest sample's values.
- The **…** menu chooses a 30, 60, 120 or 144 fps budget reference. The caption shows its value in ms.

GPU timing that is unavailable, pending, nonfinite or nonpositive appears as a gap, with an explicit
message for the latest sample. It is not drawn as a measured zero-cost frame. Dist builds may have
no GPU timer-query data.

Renderer Debugger's **Profiling** tab also shows GPU time by pass. **Freeze passes** retains a
separate snapshot, including its names and values, for inspection; **Resume passes** updates it
again. **Fit** resets that chart's range. Narrow panels show full pass names above horizontal value
bars. Pass charts include completed positive GPU measurements only. Closing either diagnostic
panel stops its history sampling; changing its renderer context clears the previous history.

## Timeline Profiler

**View → Panels → Timeline Profiler** shows where the time of a frame goes, without any other
program. It reads the same data as Tracy and uses the same files.

- **Record** starts a capture and **Stop** ends it. It goes on while the panel is hidden, and stops by
  itself at 1 GB.
- **Save** writes a `.tracy` file and **Open** reads one, whether this panel or Tracy saved it.
- The strip at the top has one bar per frame. Highlighted frames were recorded in detail, grey ones
  were only timed. Click a bar to stop on that frame, and use the wheel to scroll through them.
- **Timeline** shows each thread's zones, and the GPU zones placed at the start of the frame. Wheel to
  zoom, drag to pan, Shift + wheel to scroll, double-click to fit.
- **Flame Graph** and **Statistics** add up one frame, the last 60 recorded ones, or the last 600.
- The list in the toolbar sets how many frames a second are recorded in detail. It is the same
  setting as for Tracy below.

It does not have Tracy's sampling, call stacks, plots, memory or lock views. Use Tracy for those.

## Profiling with Tracy

**Open Tracy** in the Timeline Profiler starts the Tracy program connected to the editor. Tracy
shows one viewer at a time, so the panel stops recording first and keeps what it has; press
**Record** again after closing Tracy. If it is
not installed, the editor offers to download the matching version from Tracy's releases (Windows).
On Linux, build it with `python scripts/DevTools.py`.

Connect the Tracy profiler to a running Debug or Release editor or game. Nothing is recorded until
it connects, and Dist builds do not include it. So that a capture stays light at several hundred
FPS, every frame is timed but only 60 frames a second are recorded in detail, without call stacks.

**Application Settings → Editor → Tracy Profiler** changes both, immediately:

- **Detailed Frames** sets how many frames a second are recorded. Pick **Every frame** to see inside
  a single slow frame; one that was not recorded still shows in the frame-time graph. Zone counts
  and totals cover recorded frames only, so compare time per call.
- **Record Call Stacks** adds the code path to every zone. It costs far more than the zone itself.

## Path tracing and ray-traced GI

Open **Scene Renderer** and expand **Path Tracing**. The card shows the GPU, its NRI ray-tracing
tier and measured trace and acceleration-structure times. **Enable Path Tracer** starts a
progressive reference image. **Path Tracing Quality** (Low, Medium, High, Ultra, Cinematic) sets
**Max Bounces**, **Target Samples** and **Firefly Clamp** together. It is separate from the raster
**Raster Quality** selector at the top of the panel and turns no feature on or off. High is the default.
Edit any of the three values by hand and the selector shows the matching tier, or Custom. **Max Bounces**,
**Target Samples**, **Firefly Clamp** and the tier are saved with the scene. The clamp limits unusually bright HDR samples before accumulation. Set it to
zero to measure the full sample radiance.

Use **Pause Accumulation** to hold the current sample count, **Step Sample** to add one sample,
and **Reset Accumulation** to start over. A camera or lighting change while paused refreshes the
preview with one sample. **Game View** shows the authored camera and supports orthographic
projection for path tracing and the built-in RTGI denoiser.

Open `LuxSample.luxproj` and browse `Assets/Scenes` for the five `PT_` samples. They cover
indirect bounces, optical materials, fog, moving geometry and lights, and baked lighting.
The sample project includes `PATH_TRACING_SAMPLES.md` with comparisons and capture commands.

**Diff vs Raster** displays the image error, mean absolute error and PSNR. **Diff Lightmap**,
**Diff Realtime GI** and **Diff RTGI** select the indirect-light source to compare.
Use **Debug View** to inspect bounce count, ray count, noise or samples per pixel.
Automated captures can use `PTRawHDR=1` to save the linear accumulation image. Its RGB channels
store HDR radiance and alpha stores each pixel's sample count. Set `PrimaryCamera=1` to capture
the authored camera and turn off DLSS Ray Reconstruction for accumulated reference captures.

**Ray-Traced GI** adds denoised indirect light to raster rendering. **Half-Resolution RTGI**
traces fewer pixels and reconstructs the result at the viewport size. **NVIDIA NRD** is on by default for
new Ray-Traced GI scenes and falls back to the built-in denoiser when `NRD.dll` is not shipped (Dist builds, `--no-nrd`).
**DLSS Ray Reconstruction** is available in compatible SDK builds. The raster renderer is
the default. RTGI initializes the built-in denoiser when it is selected or when NRD falls
back. The first use compiles its tracing pipeline in the background on a cold driver cache, so the viewport keeps rendering while it finishes.

**Radiance Cascades** (under Ray-Traced GI) replaces the per-pixel RTGI trace with probes that gather light
over longer and longer distances and merge it, so one frame has far less noise at a similar ray count.
It is a realtime diffuse approximation, not path tracing: it takes one bounce of direct light from what
its rays hit and does not trace fog or glass. Compare it against the path tracer with **Diff RTGI**.
**Cascade Levels** sets how far the cascades reach, **Cascade Probe Spacing** trades cost against
softness, and **Cascade Range** is the length of the shortest rays in metres; tune it to your scene's
scale. It takes precedence over ReSTIR GI reuse and NRD while it is on.

**Glass (refraction)** uses material roughness to scatter reflection and transmission.
Try the clear and frosted spheres in Optical Gallery against the striped backdrop. Thick
glass also uses the material's absorption settings.

Standard **Cutout** materials apply their albedo alpha and cutoff to path-traced visibility
and shadows. The path tracer uses its alpha-testing compute pipeline when the scene contains
a cutout. Opaque geometry can use the faster opaque pipeline. Custom opacity from material
graphs follows the raster material pipeline.

## Baking indirect lighting for a game

**Bake Lightmaps** traces light in the editor and stores the resulting diffuse bounce lighting on
static mesh surfaces. The player loads that data as a lightmap during raster rendering. Direct
lighting and shadows are still rendered at runtime. Baking requires a ray-query-capable Vulkan GPU
and an editor with shader compilation available. Playing a baked scene requires Vulkan and can
use a GPU without ray-query support.

1. Open and save the scene you want to ship. Give each baked scene a unique name because the
   player looks up its lightmap by scene name.
2. Prepare visible static meshes with a non-overlapping second UV channel (UV1). For a mesh that
   needs one, right-click its mesh source in the Content Browser, choose **Generate Lightmap UVs**,
   and wait for reimport. Skinned meshes are excluded from the bake.
3. Open **Scene Renderer → Path Tracing**, scroll to **Lightmaps**, and click **Bake Lightmaps**.
   Wait for the progress bar to finish. Confirm that `Assets/Lightmaps/<scene name>.lxlm` was
   saved. Check the Log for overlapping UVs or save errors if the bake looks wrong or the file
   is missing.
4. Turn off **Enable Path Tracer** for the scene, enable **Use Lightmaps** in the viewport, and
   compare the lighting with **Use Lightmaps** on and off. **Diff Lightmap** can compare the
   baked raster image against a path-traced reference. Return to raster mode and save the scene
   after comparing. Rebake after changes to lighting, materials, static geometry, or UVs.
5. Follow [Exporting a Game](export) to package and run the scene. Bake each scene that needs
   lightmaps, including scenes loaded after startup.

## Production readiness

The baked lightmap workflow works end to end. A Linux Dist export preserved the baked file and
produced a measurable lighting change when the player loaded it. A large commercial game
still needs to meet its own image-quality, performance, stability, and packaging budgets.
The Linux Debug captures cover Vulkan swapchain synchronization, combined path tracing and
GI, and native NRD in the editor and a packaged Debug player. Release captures cover the five
sample scenes. Bake Workshop also checks the same Dist package with and without its atlas.
Windows and additional GPU vendors still need validation. The probe-leak comparison did
not establish that visibility weighting reduces leaks.

For a large project, each scene currently bakes into one atlas for visible static submeshes.
Verify bake time, atlas quality, memory and package size on representative levels, then verify
load times, scene transitions and stable frame times on your target hardware in the packaged
player. The baked lightmap covers static geometry. Moving characters and props need their own
lighting treatment. Unity's documented workflow includes per-object GI contribution controls
and baked probes for dynamic objects. [Unity lighting setup](https://docs.unity3d.com/6000.0/Documentation/Manual/Lightmapping.html)

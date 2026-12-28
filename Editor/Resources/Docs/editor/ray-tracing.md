# Ray Tracing and Path Tracing

The **Path Tracing** card of the Scene Renderer panel holds every ray-traced feature. It needs a graphics card with hardware ray tracing (ray queries).

## The path tracer

**Enable Path Tracer** replaces the normal picture with a physically based one. It starts noisy and sharpens while the camera stays still. It restarts when the camera, the scene or the lights change.

- **Path Tracing Quality** sets bounces, samples and the firefly clamp at once. Pick a preset first.
- **Fast Path Tracing** (on by default) traces one pixel in sixteen each frame and rebuilds the rest, so the picture is usable while you move. A still view ends on the same image as with it off. Dark corners need a moment to settle.
- **Max Bounces** limits how far light travels. Indoor scenes need more.
- **Target Samples** is where the image counts as finished.
- **DLSS Ray Reconstruction** uses NVIDIA's network to clean and upscale the image, on an NVIDIA GPU, if the DLSS SDK is in this build. It replaces Fast Path Tracing while on.
- **Reconstruction Preset** sets the two settings below together: Performance (50%, 1 sample), Balanced (67%, 1 sample), Quality (full resolution, 4 samples, the default) or Still Image (full resolution, 16 samples, slow).
- **Reconstruction Resolution** sets what the path tracer traces at before upscaling: 100% (the default), 67%, 58% or 50%. Leave **Render Scale** at 100% with it.
- **Reconstruction Samples** (1 to 16, default 4) traces more light paths per pixel before the network runs. It lowers noise and flicker, and tracing costs about that many times more.
- **DLSS 5** neural rendering is shown greyed out. NVIDIA has no public developer plugin for it yet, and lists RTX 50 Series GPUs only.

## Lights with many sources

- **Power Light Sampling** and **Multiple Importance Sampling** lower noise. Keep them on.
- **Sample Emissive Meshes** treats glowing surfaces as lamps.
- **ReSTIR DI** shares the best light samples between pixels and frames. It helps with many lights and can make the image slightly darker or brighter. It works with Fast Path Tracing.

## Terms

| Term | Meaning |
|---|---|
| Bounce | One reflection of light off a surface |
| Sample | One light path traced for one pixel |
| Firefly | A single very bright pixel caused by a rare path |
| Lobes | Extra material layers: varnish, fabric sheen, brushed metal |
| Light probe | A point in the scene that stores the light arriving there |
| Ray sorting | Grouping similar rays for the graphics card. Experimental and usually slower |
| Shader execution reordering | The same idea done by the hardware, on recent NVIDIA cards |
| ReSTIR | A way of reusing good light samples from neighbouring pixels and earlier frames |
| BLAS / TLAS | The search structures rays use to find geometry: per mesh and for the whole scene |

## Ray tracing with the normal renderer

These keep the normal picture and replace one part of it with rays: **Ray-Traced GI** (indirect light), **Ray-Traced Reflections**, **Ray-Traced Shadows**, area-light shadows, contact shadows and ambient occlusion. **Radiance Cascades** is a cheaper way to do ray-traced GI: it traces about a third of the time of the per-pixel method and gives softer colour bounce.

**Realtime GI** places light probes around the scene and updates them while you work.

## Baked lighting (lightmaps)

1. Place the objects that never move. The bake covers the static meshes of the scene.
2. Pick a **Bake Quality**: Preview, Medium (the default), High or Very High. Higher bakes sharper lighting with less noise and takes longer.
3. Press **Bake Lightmaps** and wait for the progress bar.
4. Press **Preview Baked Lighting**. It turns the path tracer off and applies the lightmap.

Normal maps shade the baked light by where most of it comes from. Lightmaps baked before this have no direction: bake again to get it.

Bake again after you move a light or a static object.

## If something looks wrong

- Noise that does not go away: raise **Target Samples** and check that **Pause Accumulation** is off.
- Soft bright patches right after moving: they fade as samples arrive. **Fast Path Tracing** off removes the reconstruction entirely.
- **Diff vs Raster** shows where the normal renderer differs from the path tracer.

## Exported games

A Dist export packs the ray-traced shaders, so the path tracer and ray-traced effects work there too. Export from a PC whose GPU has ray tracing: otherwise the export warns and ray tracing stays off in the game. Dist games use the built-in denoiser (NRD and DLSS Ray Reconstruction are not included).

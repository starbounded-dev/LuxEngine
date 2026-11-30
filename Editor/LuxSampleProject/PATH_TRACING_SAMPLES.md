# Path tracing sample scenes

Open `LuxSample.luxproj`, then open one of the `PT_` scenes under `Assets/Scenes` in the Content Browser. Open **View → Game View** for the authored camera framing. Bounce Studio, Optical Gallery and Kinetic Light Grid request path tracing on ray-query-capable Vulkan GPUs. Fog Arcade and Bake Workshop open in raster mode for their authored fog and bake comparisons.

| Scene | What to test | What to look for |
| --- | --- | --- |
| `PT_BounceStudio` | Diffuse bounce lighting, emissive meshes, and soft area lights. Compare **Max Bounces** at 1 and 6 and toggle **Sample Emissive Meshes**. | With several bounces, the neutral floor and sphere pick up color from the walls even where the baffle blocks direct light. The warm emitter and brushed metal show different convergence behavior. |
| `PT_OpticalGallery` | HDRI lighting, reflections, clear and rough refraction, and absorption. Use the orthographic **Sample Camera** in Game View and toggle **Glass (refraction)**. | In path tracing, the clear sphere bends the grid and preserves sharp lines. The frosted sphere softens those lines. The tinted block absorbs more light along longer paths, and the chrome sphere reflects the gallery. |
| `PT_FogArcade` | In raster, toggle **Enable Height Fog**. To test volumetric transport, enable path tracing and set **Fog Density** to `0.04` and **Fog Anisotropy** to `0.2`. | Distant bays lose contrast progressively while the near geometry stays clearer. Setting the raster **Height Falloff** to zero makes the effect depend on distance alone. Path-traced fog adds scattering from the lights. |
| `PT_KineticLightGrid` | Twelve physics-driven objects, 36 point lights, emissive strips, and repeated mesh instances. Press **Play** to watch the objects fall, bounce, and come to rest. Compare regular sampling and **ReSTIR DI (biased)** with the objects at rest. | Reflections and lighting follow the moving bodies. Check the **Samples** counter during motion and once the bodies settle. Restart Play to repeat the drop. |
| `PT_BakeWorkshop` | Indirect lightmap baking and raster export. Bake the colored alcoves and compare **Use Lightmaps** on and off. | The floor and neutral blocks in shadow gain bounce light. The raster player uses the saved bake and continues to render direct shadows. |

## Bake Workshop export

1. Open `PT_BakeWorkshop`. If the bake reports overlapping UVs, use **Generate Lightmap UVs** on `Meshes/Source/Default/Cube.gltf` in the Content Browser and let the import finish. This scene uses the same mesh source for all its receivers.
2. In **Scene Renderer → Path Tracing**, click **Bake Lightmaps**. Wait for the bake to finish and confirm that it wrote `Assets/Lightmaps/PT_BakeWorkshop.lxlm`.
3. With **Enable Path Tracer** off, compare the raster view with **Use Lightmaps** on and off. Leave lightmaps on. Set **Startup Scene** to `PT_BakeWorkshop`, then choose **File → Export Runtime…**, set **Target Config** to **Dist**, and click **Export and Run**.
4. Verify the same bounce lighting in the player and confirm that `Data/Assets/Lightmaps/PT_BakeWorkshop.lxlm` is present in the export.

The built-in Help covers the full workflow under **Diagnostics → Baking indirect lighting for a game** and **Exporting a Game**.

## Automated comparison

Build the Release editor and Dist player, then run the sample checks from the repository root. Use a desktop session or `xvfb-run` on headless Linux with an RT-capable Vulkan device.

```bash
python3 tests/rendering/run_path_tracing_samples.py
```

The check captures the five authored cameras, confirms that the path tracer ran and that each frame has visible detail, then bakes and exports Bake Workshop. It compares a standalone frame with and without the baked file. Use `--phase captures` or `--phase export` to run either part. Images and timings are saved under `bin/golden/path-tracing-samples-*`.

For custom comparisons with `tests/rendering/golden_run.py`, use `PrimaryCamera=1` to capture the authored camera. Add `MoveEntities=12` on `PT_KineticLightGrid` to measure repeatable rigid motion. Capture `PT_FogArcade` with `PathTracer=0` for the scene's height fog or with `PathTracer=1,PTFog=0.04:0:0.2:0.65` for path-traced scattering.

Regenerate the scene assets from the repository root with `python3 tests/rendering/make_path_tracing_samples.py`.

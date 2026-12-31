# Render Scale

**Render Scale**, in the **Scene Renderer** panel, sets the size the 3D scene is drawn at compared with the window or viewport. It is saved with the project and applies to exported games.

| Value | What happens |
|---|---|
| **100%** | Drawn at the output size. |
| **75%**, **50%** | Drawn smaller, then upscaled with FSR 1 and sharpened. Faster, a little softer. |
| **Dynamic** | The scale follows the GPU time, up to 100%. |
| **Fixed Resolution** | Drawn at a set size, whatever the window is. |
| **Custom** | **Scale** from 0.5 to 2. Above 1 is supersampling: smoother edges, and much more GPU work (2 draws four times the pixels). |

**Upscale Sharpness** (0 to 1) is used whenever the scene is drawn smaller than the output. 0 upscales without sharpening.

Game UI and 2D drawing over the scene are drawn at the render size, so below 100% they are upscaled too.

Players get the same presets through the **Resolution Scale** quality category.

## Visibility MSAA

In **Scene Renderer → Screen-Space Effects → Visibility MSAA**, try **2×** for jagged opaque silhouettes. Use **4×** or, where the graphics card has it, **8×** for finer coverage or **Off** to save a depth pass and memory. The project saves this setting. Older projects default to Off. Unsupported counts fall back to the next lower supported setting.

The GPU samples depth at multiple positions and shades once per pixel. The resolve blends nearby colours at matching depths before optional SMAA. A wire too thin to shade a single pixel can still disappear. This mode does not independently sample transparency, cutout texture detail or specular highlights. At 1080p the additional depth data takes about 15.8 MiB at 2× or 31.6 MiB at 4× before driver overhead.

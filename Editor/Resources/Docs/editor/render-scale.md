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

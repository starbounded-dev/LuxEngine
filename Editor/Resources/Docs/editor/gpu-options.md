# GPU Options

These switches are in the **Scene Renderer** panel and are saved with the project. Each moves some work from the CPU to the GPU, or draws it another way. The picture stays the same; only frame time changes. Measure with the [profiler](diagnostics) on your own scene before keeping one.

| Option | Default | What it does | When it helps |
|---|---|---|---|
| **GPU Driven Indirect** | On | The GPU decides which static meshes to draw. | Scenes with many objects. |
| **Async Compute** | On | Sorts lights into screen clusters on a second GPU queue, alongside drawing. | Depends on the graphics card. |
| **Mesh Shaders** | Off | Draws depth, G-buffer and shadows from small groups of triangles, culled one by one. Needs a compatible card. | No gain measured so far. Scenes with skinned meshes still use the usual path. |
| **Merged Draws** | Off | Draws different meshes in one call. Uses more video memory. | Many distinct meshes. No clear gain measured so far. |
| **GPU Animated Culling** | Off | The GPU skips and does not skin animated characters that are off screen. Off while ray tracing is on. | Large crowds. No gain measured with 400 characters. |
| **GPU Picking** | Off | A click in the Scene View reads the object under the cursor from the image. Editor only. | Selecting by what you see rather than by bounding box. It is not faster. |
| **GPU 2D Particles** | Off | Simulates and draws 2D [particles](../components/particles) on the GPU. Switching it restarts them. | Many 2D particles: 48,000 went from 8 ms a frame to 2.5 ms on an RTX 4070 Ti. |

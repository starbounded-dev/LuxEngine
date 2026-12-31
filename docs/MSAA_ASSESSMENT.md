# MSAA in Lux: what it would take (2026-12-31)

Asked for to stop blade grass flickering. A point-in-time record.

**Today.** `SceneRendererOptions::MSAASamples` is declared and read by nothing. Framebuffers and pipelines already
carry a sample count, so multisampled targets can be created; nothing downstream can read them.

**What it needs.** Lux is deferred: lighting reads the G-buffer after geometry is drawn, so every sample has to
survive until it is lit.

- Every G-buffer attachment and depth multisampled. Per pixel: base colour 8 B, normal 8, metal/rough 4,
  material and object ID 8, emissive 8, depth and stencil about 8: about 44 B, 91 MB at 1080p.

  | Samples | 1080p | 4K |
  |---|---|---|
  | 1 (today) | 91 MB | 365 MB |
  | 2 | 182 MB | 730 MB |
  | 4 | 365 MB | 1.46 GB |
  | 8 | 730 MB | 2.9 GB |

- Deferred lighting run per sample on edge pixels, with a pass to find them. In a grass field most pixels are
  edge pixels, so the cost approaches per sample everywhere.
- About 40 shader files read depth or the G-buffer as single-sample images (GTAO, SSR, HZB, fog, clouds, water,
  particles, DOF, the ray tracing and path tracing passes, the debug views). Each needs a multisampled variant or
  a resolve step, and averaging normals or material IDs in a resolve is wrong.

**Verdict.** Not built. It is a renderer-wide change with a high memory and lighting cost, worst exactly where it
was wanted.

**What is used instead.** Render Scale above 100% (supersampling: smooths everything MSAA would, and shading too).
Measured in the grass test field at 1080p on an RTX 4070 Ti: 6.1 ms a frame at 100%, 8.7 ms at 150%. A 5 mm camera
shift changes the near grass 20% less at 150%. The grass shader itself (blades never thinner than 1.5 px, far
blades lit as the ground) cut the change in the far field nearly in half.

SMAA 1x helps too and is on in most projects (the sample's setting): in the same field it changes 14% of pixels, and
the pixels that jump on a small camera step drop from 18.5% to 13% at mid distance.

**If more is needed.** A temporal resolve (TAA or an upscaler) is what games with fields like this use. Lux has no
motion vectors, so that is its own project.

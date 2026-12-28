# Volumetric Clouds

A cloud you can place, fly around and fly through. Create one from the Scene Hierarchy's menu (**Cloud**) or with **Add Component → Volumetric Cloud**. The entity's transform places, turns and scales it. A selected cloud shows its bounds and ellipsoids in the viewport.

The sun is the scene's first directional light.

## Settings

Start from a **Preset** (Fair Weather, Towering, Stratocumulus, Wisp, Storm), then adjust. A preset keeps the seed and wind.

| Setting | What it does |
|---|---|
| **Seed** | The same seed and shape settings always give the same cloud |
| **Ellipsoids** | How many soft balls build the shape (up to 64). Fewer is faster |
| **Extents** | Half size of the bounds, in metres |
| **Drop Core** | Drops balls near the centre to march faster |
| **Softness** | How far each ball fades at its edge |
| **Erosion** | How much noise eats into the shape |
| **Noise Scale** | Size of the noise pattern, in metres |
| **Wind** | Moves the noise, in metres per second. The entity stays put |
| **Density Scale** | Makes the whole cloud thicker or thinner |
| **Scattering** | Colour and strength per metre of the light the cloud redirects. This makes it white |
| **Absorption** | Light the cloud keeps. Near zero for clouds, higher for dark storm clouds |
| **Anisotropy** | Positive values give a bright rim when you look toward the sun |
| **Shadow Density** | Raster only. 1 matches the path tracer; lower values brighten the inside |

## Quality and debugging

The **Atmosphere** category in the Scene Renderer's quality settings sets the march steps, multiple-scattering octaves, sunlight cache size and path tracer scatter limit. **View → Cloud Debug** shows debug views, march settings and the GPU time.

## Limits

Up to 16 clouds are drawn. Orthographic cameras and VR do not draw them. Raster reflections and refraction do not show them; the path tracer does.

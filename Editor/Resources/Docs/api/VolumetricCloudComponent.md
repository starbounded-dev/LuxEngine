# VolumetricCloudComponent

`public class VolumetricCloudComponent : Component`

A cloud placed in the world. The entity's transform places it. Changes during Play are not saved.

## Properties

| Name | Type | Access | Description |
|---|---|---|---|
| `AbsorptionColor` | `Color` | get, set | Color of the light the cloud keeps. |
| `AbsorptionStrength` | `float` | get, set | Light kept per meter; darkens the cloud. |
| `Anisotropy` | `float` | get, set | -1 scatters backward, 0 evenly, 1 forward. |
| `DensityScale` | `float` | get, set | Multiplies the density. |
| `EllipsoidCount` | `int` | get, set | How many soft balls build the shape, up to 64. |
| `Erosion` | `float` | get, set | How much noise eats into the shape, 0 to 1. |
| `Extents` | `Vector3` | get, set | Half size of the bounds in meters. |
| `FluidGrowth` | `float` | get, set | Fluid simulation: how long the cloud grows, 0 to 1. |
| `FluidSimulation` | `bool` | get, set | Grow the shape with a fluid simulation. It runs once after a change, over a few frames. |
| `FluidTurbulence` | `float` | get, set | Fluid simulation: strength of the small whirls, 0 to 1. |
| `NoiseScale` | `float` | get, set | Meters per tile of the noise. |
| `ScatteringColor` | `Color` | get, set | Color of the light the cloud redirects. |
| `ScatteringStrength` | `float` | get, set | Light redirected per meter; makes clouds white. |
| `Seed` | `int` | get, set | The same seed and shape settings give the same cloud. |
| `ShadowDensity` | `float` | get, set | Raster only. 1 matches the path tracer. |
| `Softness` | `float` | get, set | How far each ball fades at its edge, 0 to 1. |
| `Wind` | `Vector3` | get, set | Drift of the noise in meters per second; the entity stays put. |

[All types](index)

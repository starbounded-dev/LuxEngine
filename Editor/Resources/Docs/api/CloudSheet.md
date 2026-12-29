# CloudSheet

`public class CloudSheet`

One layer of the sky clouds, as [`CloudLayerComponent.Layer`](CloudLayerComponent) returns it.

## Properties

| Name | Type | Access | Description |
|---|---|---|---|
| `AbsorptionColor` | `Color` | get, set | Color of the light the cloud keeps. |
| `AbsorptionStrength` | `float` | get, set | Light kept per meter; darkens the cloud. |
| `Anisotropy` | `float` | get, set | -1 scatters backward, 0 evenly, 1 forward. |
| `BaseAltitude` | `float` | get, set | Height of the layer's bottom in meters. |
| `CloudType` | `float` | get, set | 0 is flat, 1 is tall. |
| `CoverageMax` | `float` | get, set | The most share of the sky the layer covers, 0 to 1. |
| `CoverageMin` | `float` | get, set | The least share of the sky the layer covers, 0 to 1. |
| `DensityScale` | `float` | get, set | Multiplies the density. |
| `DetailScale` | `float` | get, set | Meters per tile of the detail noise. |
| `Enabled` | `bool` | get, set | Whether this layer is drawn. |
| `Erosion` | `float` | get, set | How much the detail noise eats into the clouds. |
| `NoiseScale` | `float` | get, set | Meters per tile of the shape noise. |
| `ScatteringColor` | `Color` | get, set | Color of the light the cloud redirects. |
| `ScatteringStrength` | `float` | get, set | Light redirected per meter; makes clouds white. |
| `Stretch` | `float` | get, set | 1 is none; above 1 draws streaks along the wind. |
| `Thickness` | `float` | get, set | Depth of the layer in meters. |
| `Wind` | `Vector3` | get, set | Drift in meters per second, in world space. |

[All types](index)

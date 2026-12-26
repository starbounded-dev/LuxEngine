# Fog

`public static class Fog`

The running scene's height fog. A change lasts until the scene is left.

## Properties

| Name | Type | Access | Description |
|---|---|---|---|
| `Color` | `Color` | get, set | The color of the fog. |
| `Density` | `float` | get, set | How thick the fog is at [`Fog.Height`](Fog), per meter. |
| `Enabled` | `bool` | get, set | Whether there is fog. |
| `Height` | `float` | get, set | The height the density is given at. |
| `HeightFalloff` | `float` | get, set | How fast the fog thins going up; 0 is the same everywhere. |
| `MaxDistance` | `float` | get, set | The distance past which it grows no thicker. |
| `StartDistance` | `float` | get, set | The distance from the camera where the fog begins. |

[All types](index)

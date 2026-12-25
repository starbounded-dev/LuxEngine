# SpotLightComponent

`public class SpotLightComponent : LightComponent`

A cone of light.

## Properties

| Name | Type | Access | Description |
|---|---|---|---|
| `Angle` | `float` | get, set | The width of the cone in degrees. |
| `AngleAttenuation` | `float` | get, set | How sharply the light fades towards the edge of its cone. |
| `Falloff` | `float` | get, set | How sharply the light fades towards the edge of its range. |
| `Range` | `float` | get, set | The distance in meters where the light has faded to nothing. |
| `ShadowDistance` | `float` | get, set | How far from the camera its shadows are drawn, in meters; 0 uses the renderer's setting. |

[All types](index)

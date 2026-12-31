# SkyLightComponent

`public class SkyLightComponent : Component`

The light and reflections from the sky, the environment the scene sits in.

## Properties

| Name | Type | Access | Description |
|---|---|---|---|
| `AtmosphericSunlight` | `bool` | get, set | Whether the dynamic sky's atmosphere dims and colours the sunlight of the directional light. |
| `Blur` | `float` | get, set | How blurred the sky behind the scene is. |
| `DynamicSky` | `bool` | get, set | Whether the sky is made by the engine instead of coming from an environment map. |
| `Intensity` | `float` | get, set | How bright the sky light is. Negative values become 0. |
| `Rotation` | `float` | get, set | Turns the sky, and the light it gives, about the vertical axis, in degrees. |
| `SkyParameters` | `Vector3` | get, set | The dynamic sky: turbidity (haze), then the sun's azimuth and inclination when it does not follow a light. |
| `SunFollowsLight` | `bool` | get, set | Whether the dynamic sky's sun follows the scene's directional light. |

[All types](index)

# DirectionalLightComponent

`public class DirectionalLightComponent : LightComponent`

A light like the sun: parallel rays from the direction the entity faces.

## Properties

| Name | Type | Access | Description |
|---|---|---|---|
| `LightSize` | `float` | get, set | The angular size of the sun, which widens soft shadow edges. |
| `ShadowAmount` | `float` | get, set | How dark the shadows are, from 0 (none) to 1. |
| `ShadowDistance` | `float` | get, set | How far from the camera shadows are drawn, in meters; 0 uses the renderer's setting. |

[All types](index)

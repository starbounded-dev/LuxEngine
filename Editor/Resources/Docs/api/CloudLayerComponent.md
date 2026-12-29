# CloudLayerComponent

`public class CloudLayerComponent : Component`

The clouds across the whole sky, on the scene's Environment Clouds entity. Changes during Play are not saved.

## Properties

| Name | Type | Access | Description |
|---|---|---|---|
| `Seed` | `int` | get, set | Picks another variation of the sky. |
| `ShadowDensity` | `float` | get, set | Raster only. 1 matches the path tracer. |
| `WeatherScale` | `float` | get, set | Meters per patch of more and less cloud. |

## Methods

```
public CloudSheet Layer(CloudHeight height)
```

One of the three layers.

[All types](index)

# WaterComponent

`public class WaterComponent : Component`

A lake, sea or river. A river runs through the entity's children. Changes during Play are not saved.

## Properties

| Name | Type | Access | Description |
|---|---|---|---|
| `Buoyancy` | `bool` | get, set | Whether dynamic rigid bodies float. |
| `Caustics` | `float` | get, set | Light patterns on the bed, 0 to 1. |
| `Clarity` | `float` | get, set | Metres one can roughly see through. |
| `Colour` | `Vector3` | get, set | Colour of deep water, linear. |
| `CrestFoam` | `float` | get, set | Whitecaps and rapids, 0 to 1. |
| `Density` | `float` | get, set | Kilograms per cubic metre. |
| `Drag` | `float` | get, set | How strongly the water slows and carries bodies. |
| `FlowSpeed` | `float` | get, set | River current in metres per second, towards the last child. |
| `RiverWidth` | `float` | get, set | Width of a river in metres. |
| `Roughness` | `float` | get, set | 0 mirrors, 1 is dull. |
| `Shape` | `WaterShape` | get, set | Rectangle, ellipse or river. |
| `ShoreFoam` | `float` | get, set | Water depth that foams at the shore. |
| `Size` | `Vector2` | get, set | Metres along the entity's x and z, for a rectangle or ellipse. |
| `WaveHeight` | `float` | get, set | Height of the waves in metres. |
| `WaveLength` | `float` | get, set | Length of the longest wave in metres. |
| `WaveSpeed` | `float` | get, set | 1 is the natural speed. |
| `WindDirection` | `float` | get, set | Degrees from +x towards +z. |

## Methods

```
public static bool TryGetSurface(Vector3 position, ref float height, ref Vector3 normal, ref Vector3 flow)
```

The water surface above or below `position`, waves included, from any water in the scene.

Returns: False when there is no water over or under it.

[All types](index)

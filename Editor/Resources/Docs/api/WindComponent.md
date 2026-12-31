# WindComponent

`public class WindComponent : Component`

The scene's wind, which grass sways in. The first enabled one counts.

## Properties

| Name | Type | Access | Description |
|---|---|---|---|
| `Direction` | `float` | get, set | Degrees from world +x towards +z, where the wind blows to. |
| `Enabled` | `bool` | get, set | Whether it blows. |
| `GustSize` | `float` | get, set | Meters between gusts. |
| `Gustiness` | `float` | get, set | 0 is steady, 1 goes from calm to twice the speed. |
| `Speed` | `float` | get, set | Meters per second. |

## Methods

```
public static Vector3 Sample(Vector3 position)
```

The wind over `position` in meters per second, gusts included.

[All types](index)

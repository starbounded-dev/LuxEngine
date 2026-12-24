# UIImageComponent

`public class UIImageComponent : Component`

Fills an element with a color or a texture.

## Properties

| Name | Type | Access | Description |
|---|---|---|---|
| `Color` | `Vector4` | get, set | Color (RGBA, 0 to 1); tints the texture when there is one. |
| `PointFilter` | `bool` | get, set | Whether the picture keeps hard pixel edges. |
| `SliceBorder` | `Vector4` | get, set | The borders of a nine-slice picture in texture pixels: left, bottom, right, top. |
| `SliceScale` | `float` | get, set | The size of those borders on screen. |
| `Texture` | `Texture2D?` | get, set | The picture, or null for a plain rectangle of [`UIImageComponent.Color`](UIImageComponent). |

[All types](index)

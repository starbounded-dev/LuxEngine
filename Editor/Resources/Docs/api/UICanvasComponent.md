# UICanvasComponent

`public class UICanvasComponent : Component`

The root of a user interface: the elements under it are drawn over the game, scaled to the screen.

## Properties

| Name | Type | Access | Description |
|---|---|---|---|
| `Match` | `float` | get, set | When scaling with the screen: 0 follows its width, 1 its height. |
| `ScaleFactor` | `float` | get, set | The fixed scale of a canvas that does not scale with the screen. |
| `SortOrder` | `int` | get, set | Canvases with a higher number are drawn over lower ones. |
| `Visible` | `bool` | get, set | The same switch as [`Component.Enabled`](Component): a canvas that is off is neither drawn nor operated. |

[All types](index)

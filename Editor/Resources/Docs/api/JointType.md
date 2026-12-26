# JointType

`public enum JointType`

How a [`JointComponent`](JointComponent) holds its two bodies.

## Values

| Name | Value | Description |
|---|---|---|
| `Fixed` | 0 | Keeps the bodies exactly as they are to each other. |
| `Hinge` | 1 | Turns around the axis through the anchor. |
| `Slider` | 2 | Moves along the axis without turning. |
| `Spring` | 3 | Pulls the anchors toward a length, springily. |
| `Distance` | 4 | Keeps the anchors a length apart. |

[All types](index)

# SoundAttenuation

`public enum SoundAttenuation`

How a 3D Sound gets quieter with distance.

## Values

| Name | Value | Description |
|---|---|---|
| `None` | 0 | The same volume at any distance. |
| `Inverse` | 1 | Falls off like a real source, and holds its last value past the maximum distance. |
| `Linear` | 2 | Falls evenly to silence at the maximum distance. |

[All types](index)

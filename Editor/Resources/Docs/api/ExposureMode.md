# ExposureMode

`public enum ExposureMode`

How the scene's exposure is decided.

## Values

| Name | Value | Description |
|---|---|---|
| `Manual` | 0 | The camera's exposure is used as it is. |
| `ManualEV` | 1 | [`PostProcess.EV100`](PostProcess) sets it. |
| `Camera` | 2 | Computed from aperture, shutter speed and ISO. |
| `Automatic` | 3 | Follows the brightness of the picture. |

[All types](index)

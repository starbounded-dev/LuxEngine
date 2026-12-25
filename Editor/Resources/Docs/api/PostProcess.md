# PostProcess

`public static class PostProcess`

The running scene's exposure and color grading. A change lasts until the scene is left.

## Properties

| Name | Type | Access | Description |
|---|---|---|---|
| `Aperture` | `float` | get, set | The aperture in f-stops, for [`ExposureMode.Camera`](ExposureMode). |
| `ColorFilter` | `Color` | get, set | A color the picture is multiplied by. |
| `Contrast` | `float` | get, set | 1 is unchanged. |
| `EV100` | `float` | get, set | The exposure value, for [`ExposureMode.ManualEV`](ExposureMode). |
| `Exposure` | `ExposureMode` | get, set | How exposure is decided. |
| `ExposureCompensation` | `float` | get, set | Stops added in every mode but Manual; positive is brighter. |
| `Gain` | `Vector3` | get, set | Multiplies the highlights, per channel; 1 is unchanged. |
| `Gamma` | `float` | get, set | The display gamma, 2.2 by default. |
| `ISO` | `float` | get, set | The sensitivity, for [`ExposureMode.Camera`](ExposureMode). |
| `Lift` | `Vector3` | get, set | Added to the shadows, per channel; 0 is unchanged. |
| `MidtoneGamma` | `Vector3` | get, set | The power of the midtones, per channel; 1 is unchanged. |
| `Saturation` | `float` | get, set | 0 is gray, 1 unchanged. |
| `ShutterSpeed` | `float` | get, set | The shutter speed in seconds, for [`ExposureMode.Camera`](ExposureMode). |
| `Temperature` | `float` | get, set | From -1 (cool) to 1 (warm). |
| `Tint` | `float` | get, set | From -1 (magenta) to 1 (green). |
| `Tonemapper` | `Tonemapper` | get, set | The tone curve. |

[All types](index)

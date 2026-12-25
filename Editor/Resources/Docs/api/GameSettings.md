# GameSettings

`public static class GameSettings`

What the player chooses in an options menu: fullscreen, resolution, VSync, frame rate limit and graphics quality. A change applies after the current frame. [`GameSettings.Save`](GameSettings) keeps it for the next launch, in the player's user folder. In the editor the values are kept until Play stops and change nothing on screen. Volumes are set and saved with [`Accessibility`](Accessibility).

## Properties

| Name | Type | Access | Description |
|---|---|---|---|
| `FrameRateLimit` | `int` | get, set | The most frames per second, from 10 to 1000, or 0 for no limit. |
| `Fullscreen` | `bool` | get, set | Whether the game covers the screen. At the desktop's resolution it behaves as a borderless window. |
| `Quality` | `QualityLevel` | get, set | Every category's tier at once. Reads [`QualityLevel.Custom`](QualityLevel) when they differ, which cannot be set. |
| `Resolution` | `ValueTuple<int, int>` | get, set | The window size, or the display mode when [`GameSettings.Fullscreen`](GameSettings). At least 320 x 240. |
| `Resolutions` | `IReadOnlyList<ValueTuple<int, int>>` | get | The sizes the main display supports, smallest first: the choices for a resolution list. |
| `VSync` | `bool` | get, set | Whether frames wait for the display's refresh. |

## Methods

```
public static QualityLevel GetQuality(QualityCategory category)
```

One category's tier.

```
public static bool Save()
```

Keeps the player's choices for the next launch. False when the file could not be written.

```
public static void SetQuality(QualityCategory category, QualityLevel level)
```

Sets one category's tier, from [`QualityLevel.Low`](QualityLevel) to [`QualityLevel.Cinematic`](QualityLevel).

[All types](index)

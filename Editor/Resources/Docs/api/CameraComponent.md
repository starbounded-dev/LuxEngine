# CameraComponent

`public class CameraComponent : Component`

A camera the game can render from.

## Properties

| Name | Type | Access | Description |
|---|---|---|---|
| `BackgroundColor` | `Color` | get, set | The color behind everything when [`CameraComponent.SolidBackground`](CameraComponent) is on. |
| `FarClip` | `float` | get, set | The distance to the farthest thing the camera draws, in meters. A perspective camera needs more than its near clip. |
| `FieldOfView` | `float` | get, set | The vertical field of view of a perspective camera, in degrees, above 0 and below 180. |
| `Main` | `CameraComponent?` | get | The camera the game renders from, or null when the scene has none. |
| `NearClip` | `float` | get, set | The distance to the nearest thing the camera draws, in meters. A perspective camera needs more than 0. |
| `Orthographic` | `bool` | get, set | Whether the camera is orthographic (flat, as 2D games use) instead of perspective. |
| `OrthographicSize` | `float` | get, set | The height of the view of an orthographic camera, in meters, above 0. |
| `Primary` | `bool` | get, set | Whether this is the camera the game renders from. |
| `SolidBackground` | `bool` | get, set | Whether the camera clears to [`CameraComponent.BackgroundColor`](CameraComponent) instead of drawing the sky. |

## Methods

```
public Ray ScreenPointToRay(Vector2 screenPoint)
```

The ray under a point of the game view, for picking and aiming. The point is in pixels with the origin at the top left, as [`Input.ViewMousePosition`](Input) gives it.

```
public bool WorldToScreenPoint(Vector3 world, ref Vector2 screenPoint)
```

Where a world position appears in the game view, in pixels from the top left. Returns false when the position is behind the camera. It may still lie outside the view.

[All types](index)

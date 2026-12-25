# Ray

`public struct Ray`

A line starting at a point, as [`CameraComponent.ScreenPointToRay`](CameraComponent) returns it.

## Fields

| Name | Type | Description |
|---|---|---|
| `Direction` | `Vector3` | The unit direction the ray goes. |
| `Origin` | `Vector3` | Where the ray starts, in world space. |

## Methods

```
public Ray(Vector3 origin, Vector3 direction)
```

Makes a ray from a start and a direction.

```
public Vector3 GetPoint(float distance)
```

The point `distance` meters along the ray.

[All types](index)

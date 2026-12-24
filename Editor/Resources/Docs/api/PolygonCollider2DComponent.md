# PolygonCollider2DComponent

`public class PolygonCollider2DComponent : Component`

A convex 2D collider with up to eight corners.

## Properties

| Name | Type | Access | Description |
|---|---|---|---|
| `Density` | `float` | get, set | Mass per square unit. |
| `Friction` | `float` | get, set | How much the surface resists sliding. |
| `IsTrigger` | `bool` | get, set | Whether the shape reports contacts and blocks nothing. |
| `Offset` | `Vector2` | get, set | Moves the shape away from the entity's position. |
| `Points` | `Vector2[]` | get, set | The corners, 3 to 8, around the entity's position. Set the whole array; editing the one returned changes nothing. |
| `Restitution` | `float` | get, set | How much it bounces, from 0 to 1. |

[All types](index)

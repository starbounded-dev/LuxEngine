# EdgeCollider2DComponent

`public class EdgeCollider2DComponent : Component`

A 2D collider made of a line through points, for ground and walls.

## Properties

| Name | Type | Access | Description |
|---|---|---|---|
| `Friction` | `float` | get, set | How much the surface resists sliding. |
| `IsTrigger` | `bool` | get, set | Whether the line reports contacts and blocks nothing. |
| `Loop` | `bool` | get, set | Whether the last point joins the first. |
| `Offset` | `Vector2` | get, set | Moves the line away from the entity's position. |
| `Points` | `Vector2[]` | get, set | The points of the line, at least two. Set the whole array; editing the one returned changes nothing. |
| `Restitution` | `float` | get, set | How much it bounces, from 0 to 1. |

[All types](index)

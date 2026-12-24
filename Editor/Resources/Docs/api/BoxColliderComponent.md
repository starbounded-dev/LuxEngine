# BoxColliderComponent

`public class BoxColliderComponent : Component`

A box shape for the entity's 3D rigid body or character.

## Properties

| Name | Type | Access | Description |
|---|---|---|---|
| `Friction` | `float` | get, set | How much the surface resists sliding; 0 is ice. |
| `HalfSize` | `Vector3` | get, set | Half the box's size on each axis. |
| `Offset` | `Vector3` | get, set | The box's center relative to the entity. |
| `Restitution` | `float` | get, set | How much it bounces: 0 not at all, 1 loses no speed. |

[All types](index)

# Joint2DComponent

`public class Joint2DComponent : Component`

Joins this entity's 2D body to another one, or to a fixed point of the world.

## Properties

| Name | Type | Access | Description |
|---|---|---|---|
| `Anchor` | `Vector2` | get, set | Where the joint holds this body, relative to it. |
| `AutoLength` | `bool` | get, set | Whether a distance joint keeps the length the anchors had when it was made. |
| `ConnectedAnchor` | `Vector2` | get, set | Where it holds the other body, relative to that one (a world position without one). |
| `ConnectedEntity` | `Entity?` | get, set | The entity joined to, which needs a 2D body; null is the world. |
| `Damping` | `float` | get, set | How quickly that spring stops swinging. |
| `Length` | `float` | get, set | A distance joint's length, when [`Joint2DComponent.AutoLength`](Joint2DComponent) is off. |
| `LimitEnabled` | `bool` | get, set | Whether a hinge or slider stops at its limits. |
| `LowerLimit` | `float` | get, set | The lower limit: degrees for a hinge, units for a slider. |
| `MaxMotorForce` | `float` | get, set | The most force (torque for a hinge) the motor uses. |
| `MotorEnabled` | `bool` | get, set | Whether a hinge or slider drives itself. |
| `MotorSpeed` | `float` | get, set | The motor's speed: degrees per second for a hinge, units per second for a slider. |
| `Stiffness` | `float` | get, set | The spring stiffness of a distance or weld joint; 0 is rigid. |
| `Type` | `Joint2DType` | get, set | The kind of joint. Changing it makes the joint again from where the bodies are now. |
| `UpperLimit` | `float` | get, set | The upper limit: degrees for a hinge, units for a slider. |

[All types](index)

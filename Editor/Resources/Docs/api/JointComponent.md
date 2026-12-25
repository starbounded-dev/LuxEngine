# JointComponent

`public class JointComponent : Component`

Joins this entity's 3D body to another body, or to the world. One of the two needs a dynamic Rigidbody. Changes take effect at the next physics step.

## Properties

| Name | Type | Access | Description |
|---|---|---|---|
| `Anchor` | `Vector3` | get, set | Where the joint is, on this body, in its local space. |
| `AutoLength` | `bool` | get, set | Spring and Distance: use the length at the start. |
| `Axis` | `Vector3` | get, set | Hinge and Slider: the axis in this body's local space. |
| `CollideConnected` | `bool` | get, set | Whether the two joined bodies still collide with each other. |
| `ConnectedAnchor` | `Vector3` | get, set | Spring and Distance: the other end, on the connected body (local) or a world point. |
| `ConnectedEntity` | `Entity?` | get, set | The other entity, or null for the world. |
| `Damping` | `float` | get, set | Spring: how fast it stops bouncing. |
| `EnableLimit` | `bool` | get, set | Hinge and Slider: keep within the limits. |
| `EnableMotor` | `bool` | get, set | Hinge and Slider: drive at the motor speed. |
| `Length` | `float` | get, set | Spring and Distance: the length in meters, when AutoLength is off. |
| `LowerLimit` | `float` | get, set | Degrees (Hinge) or meters (Slider) from the starting pose; 0 or less. |
| `MaxMotorForce` | `float` | get, set | The most the motor pushes with: N*m (Hinge) or N (Slider). |
| `MotorSpeed` | `float` | get, set | Degrees (Hinge) or meters (Slider) per second. |
| `Stiffness` | `float` | get, set | Spring: N/m. |
| `Type` | `JointType` | get, set | The kind of joint. |
| `UpperLimit` | `float` | get, set | Degrees (Hinge) or meters (Slider) from the starting pose; 0 or more. |

[All types](index)

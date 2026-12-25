# CharacterControllerComponent

`public class CharacterControllerComponent : Component`

A character that walks on the world instead of being pushed around by it (a Jolt virtual character): it climbs steps and slopes, rides moving platforms and stops at walls. It runs before each 3D physics step.

## Properties

| Name | Type | Access | Description |
|---|---|---|---|
| `IsGrounded` | `bool` | get | Whether the character stands on something walkable. |
| `LinearVelocity` | `Vector3` | get, set | The character's velocity in meters per second. Setting it replaces the velocity for the next physics step. |
| `SlopeLimit` | `float` | get, set | The steepest ground the character walks up, in degrees. |
| `StepOffset` | `float` | get, set | The highest step the character climbs, in meters. |

## Methods

```
public void Jump(float power)
```

Jumps on the next physics step, if the character is grounded.

- `power`: The upward speed in meters per second.

```
public void Move(Vector3 displacement)
```

Moves the character by this much (meters, world space) by the next physics step; call it every frame with `speed * ts`. While gravity is on only the horizontal part counts. In the air it is ignored unless the controller allows air control.

```
public void SetGravityEnabled(bool enabled)
```

Turns gravity on or off for the character (off: it flies).

[All types](index)

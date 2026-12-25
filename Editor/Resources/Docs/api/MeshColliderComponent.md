# MeshColliderComponent

`public class MeshColliderComponent : Component`

A collider shaped like a mesh; also acoustic geometry.

## Properties

| Name | Type | Access | Description |
|---|---|---|---|
| `AcousticMotion` | `AcousticGeometryMode` | get, set | How the mesh takes part in ray-traced acoustics. Main thread only. |
| `Friction` | `float` | get, set | How much the surface resists sliding; 0 is ice. |
| `Material` | `AcousticMaterial` | get | Surface override, or this collider's authored acoustic material. |
| `Restitution` | `float` | get, set | How much it bounces: 0 not at all, 1 loses no speed. |

[All types](index)

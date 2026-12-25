# Physics

Physics runs while the game plays or while you **Simulate** (see [The Editor at a Glance](../editor/interface)). Two kinds of components work together: **colliders** give an entity a shape, and a **Rigidbody** decides how it moves.

## Colliders

| Collider | Shape |
|---|---|
| **Box Collider** | A box: **Half Size** and **Offset** |
| **Sphere Collider** | A sphere: **Radius** and **Offset** |
| **Capsule Collider** | A capsule, good for characters: **Radius**, **Half Height** |
| **Mesh Collider** | The shape of a mesh, for level geometry |
| **Compound Collider** | Combines the colliders of an entity's children into one body |

Each collider has a material: **Friction** (how much it grips), **Restitution** (how much it bounces) and **Density**. A Mesh Collider that uses the full triangle mesh only works on a static body; the engine makes such a body static and says so in the Log.

A model can be made of several parts, for example one imported mesh placed by several nodes. A new Mesh Collider covers all of them. To collide with one part only, untick **All Submeshes** and pick the part with **Submesh Index**.

To check that colliders match what you see while the game runs, turn on **Show Physics Colliders** in the Scene View settings (the sliders button, top right) or in the Scene Renderer panel under Debug Views. It is off when you press Play, and Stop puts back the setting you had. The other debug views stay off during Play.

Each collider has a tick box in its header (**Enabled**). An unticked collider, or a switched-off entity, takes no
part in physics, and you can change both while the game runs.

## Rigidbody

An entity with a collider and **no** Rigidbody is static: walls and floors that never move. Add a **Rigidbody** to choose:

- **Body Type** — **Static** never moves; **Dynamic** falls and is pushed around; **Kinematic** is moved by your scripts or animation and pushes dynamic bodies, but nothing pushes it.
- **Mass**, **Linear Drag** and **Angular Drag**.
- **Disable Gravity**, **Is Trigger** (detects overlaps without colliding), locked axes, and **Collision Detection** (use continuous for fast, small objects).
- **Layer ID** — which [physics layer](physics-layers) the body is on, to choose what it collides with.

## Joints

A **Joint** ties this entity's body to another body, or to a fixed point in the world. Add it to the entity that should be held, pick **Connected Body** (empty means the world), and make sure at least one of the two has a **Dynamic** Rigidbody. Both need a 3D collider; a Character Controller cannot be jointed.

| Type | What it does |
|---|---|
| **Fixed** | Keeps the two exactly as they are to each other |
| **Hinge** | Turns around **Axis** through **Anchor**: doors, wheels. Optional limits in degrees and a motor |
| **Slider** | Moves along **Axis** without turning: lifts, pistons. Optional limits in meters and a motor |
| **Spring** | Pulls the two anchors toward a length, with **Stiffness** and **Damping** |
| **Distance** | Keeps the two anchors a length apart, like a rod |

- **Anchor** and **Axis** are in this body's local space. Limits are measured from the pose the joint was made in, so the lower one is 0 or less and the upper one 0 or more.
- **Connected Anchor** (Spring and Distance) is a point on the connected body, or a world point when there is none. **Auto Length** uses the distance at the start.
- Jointed bodies pass through each other unless **Collide Connected** is on.
- **Show Physics Colliders** also draws the anchors and axes.

From a script:

```
JointComponent hinge = GetComponent<JointComponent>();
hinge.MotorSpeed = 90.0f;
hinge.EnableMotor = true;
```

## Character Controller

For a player that walks: a **Character Controller** climbs steps (**Step Offset**) and slopes up to **Slope Limit**, and is moved from a script with `Move` and `Jump`.

- Its shape is the entity's Box, Sphere or Capsule Collider (a 2 m capsule if it has none). That collider does not also become a rigid body.
- It stands on the ground, slides along walls, rides moving platforms, and pushes dynamic bodies it walks into. It does not slide down a walkable slope while standing still.
- `Move(displacement)` moves it that far by the next physics step; call it every frame with speed × `ts`. On the ground only the horizontal part counts. In the air it is ignored unless **Control Movement In Air** is on.
- `Jump(speed)` jumps from the ground with that upward speed in m/s. Gravity comes from Project Settings > Physics.
- Setting `LinearVelocity` replaces its velocity once; gravity and ground contact take over from there.

## From a script

```
RigidBodyComponent body = GetComponent<RigidBodyComponent>();
body.AddForce(new Vector3(0.0f, 10.0f, 0.0f), ForceMode.Impulse);

CharacterControllerComponent controller = GetComponent<CharacterControllerComponent>();
if (controller.IsGrounded && Input.IsKeyPressed(KeyCode.Space))
	controller.Jump(5.0f);
```

`OnCollisionBegin` and `OnCollisionEnd` tell a [script](../scripting/csharp-scripts) when its entity touches another. A body with **Is Trigger** on does not collide; instead `OnTriggerBegin` and `OnTriggerEnd` tell both scripts when something enters and leaves it, character controllers included.

# Gameplay API

The calls most scripts need beyond moving an entity: time, maths, switching things off, finding entities, asking the physics world questions, changing scenes, waiting, and reacting to the window. Each section is short; the [C# API Reference](../api/index) has every member.

## Time

`Time.DeltaTime` is the seconds since the last frame, the value `OnUpdate` also receives. It follows `Time.TimeScale`: 1 is normal, 0.5 is slow motion, 0 freezes scripts, physics and animation. `Time.UnscaledDeltaTime` ignores the scale, which is what a pause menu or a UI animation wants. `Time.ElapsedTime` and `Time.UnscaledTime` count seconds since Play started, `Time.FrameCount` counts frames, and `Time.FixedDeltaTime` is the physics step. Inside `OnFixedUpdate`, `Time.DeltaTime` is that step.

```csharp
void OnUpdate(float ts)
{
	if (Input.IsKeyPressed(KeyCode.T))
		Time.TimeScale = Time.TimeScale < 1.0f ? 1.0f : 0.25f;
}
```

## Maths

`Mathf` has the everyday functions (`Clamp`, `Lerp`, `MoveTowards`, `SmoothDamp`, `DeltaAngle`, `Approximately`, ...). `Vector2`, `Vector3` and `Vector4` have the usual operators plus `Length()`, `Normalized()`, `Dot`, `Cross`, `Distance` and `Lerp`. `Quaternion` composes with `*` (the right rotation applies first) and rotates a vector with `rotation * vector`; `Quaternion.Euler`, `AngleAxis`, `LookRotation` and `Slerp` build and blend them, and `Entity.RotationQuaternion` is the same rotation as `Entity.Rotation`. `Color` converts to and from `Vector4`, so it fits every color property (`sprite.Color = Color.Red`). `Random.Value`, `Random.Range` and `Random.InsideUnitSphere` give random numbers; `Random.InitState(seed)` repeats a sequence.

`Entity.WorldTranslation`, `Entity.Forward` (-Z), `Entity.Right` and `Entity.Up` are in world space, through every parent.

> A script with both `using System;` and `using Lux;` must write `Lux.Random` or `System.Random` in full.

`Entity.WorldTranslation` and `WorldRotationQuaternion` can also be set, and `LookAt(target)` turns the entity towards a world position. A dynamic body is moved by physics, so move it through its body component.

## Switching things off

`Entity.Active = false` switches an entity and all its children off: renderers, lights, audio sources and scripts skip it, at once. `ActiveInHierarchy` says whether it is on in effect. `Component.Enabled` switches one component off and keeps its settings (`GetComponent<PointLightComponent>().Enabled = false`); a component with no switch, such as a collider, always reads as enabled. `Entity.ScriptEnabled = false` stops this entity's script from getting `OnUpdate`.

## Copying entities and reaching into them

`entity.Duplicate()` copies an entity and its children beside it; while the game runs the copy gets its physics and scripts at once. `GetComponentInChildren<T>()` and `GetComponentInParent<T>()` look down or up the hierarchy.

## Languages

`Localization.Language` is the game's language and `Localization.Get("key")` the text of a string table key in it. UI and world text that is a key is translated by itself. See [Localization](../editor/localization).

## Finding entities

Give an entity a **Tag** in the Properties panel (the field under its name), or set `Entity.Tag` in code, then find groups of entities by it. Results come in the order the entities were created, and skip switched-off entities unless you pass `includeInactive: true`.

```csharp
Entity player = Entity.Find("Player");
Entity[] coins = Entity.FindAllWithTag("coin");
Entity boss = Entity.FindWithComponent<CharacterControllerComponent>();
foreach (Entity enemy in Entity.FindAllWithTag("enemy"))
	enemy.Active = false;
```

## Joints

`JointComponent` joins two 3D bodies, or one body to the world. Change the motor, limits or connected body while the game runs:

```
JointComponent door = GetComponent<JointComponent>();
door.MotorSpeed = 90.0f;   // degrees per second
door.EnableMotor = true;
```

See [Physics](../components/physics) for the joint types.

## Physics queries

`Physics` answers questions about the physics world while the game plays. Rays and sweeps report a `RaycastHit` with the entity, the point, the surface normal and the distance. Pass `ignore` to leave out one entity (usually yourself), a layer mask to choose which physics layers count (`Physics.GetLayerMask("Ground", "Props")`; the bit of a layer is its position in the project's layer list), and `includeTriggers` to count trigger volumes, which are skipped by default.

```csharp
if (Physics.Raycast(Translation, Vector3.Down, out RaycastHit hit, 2.0f, Physics.AllLayers, this))
	Log.Info($"standing on {hit.Entity.Name}, {hit.Distance:F2} m below");

foreach (Entity near in Physics.OverlapSphere(Translation, 5.0f, Physics.AllLayers, this))
	near.Tag = "seen";
```

`Raycast`, `RaycastAll` (every body along the ray, nearest first), `SphereCast`, `BoxCast`, `CapsuleCast` (a shape swept along a direction), `OverlapSphere`, `OverlapBox`, `OverlapCapsule` and `CheckSphere` are there.

`Physics.Gravity` and `Physics2D.Gravity` change the fall of every body until the scene stops. `RigidBodyComponent` sets its `BodyType`, `Layer`, drag, `UseGravity`, `IsTrigger`, `LockedAxes`, top speeds and `CollisionDetection` while the game runs, and the 3D colliders set `Friction` and `Restitution`. A character has `SlopeLimit` and `StepOffset`.

## 2D shapes and joints

`PolygonCollider2DComponent` and `EdgeCollider2DComponent` take a new `Points` array (assign the whole array), and `CapsuleCollider2DComponent` its radius, height and direction. `Joint2DComponent` connects, drives and limits a joint.

```csharp
var wheel = GetComponent<Joint2DComponent>();
wheel.MotorSpeed = 180.0f;     // degrees per second on a hinge
wheel.MotorEnabled = true;
```

## Picking with the camera

`CameraComponent.Main` is the camera the game renders from. `ScreenPointToRay` turns a point of the game view into a ray, and `WorldToScreenPoint` does the opposite, for a label that follows an enemy. Screen points are pixels from the top left, which is what `Input.ViewMousePosition` gives, in the editor and in the exported game.

```csharp
Ray ray = CameraComponent.Main.ScreenPointToRay(Input.ViewMousePosition);
if (Physics.Raycast(ray.Origin, ray.Direction, out RaycastHit hit, 100.0f))
	Log.Info($"clicked {hit.Entity.Name}");
```

## Lights, cameras and meshes

`GetComponent<PointLightComponent>()` (and the directional, spot, area and sky lights) exposes `Color`, `Intensity`, `Range` and the other settings. `CameraComponent` has `FieldOfView`, `NearClip`, `FarClip` and the orthographic settings. `StaticMeshComponent` swaps the mesh, assigns a material to a slot (`SetMaterial`) and changes a slot's color or values for that entity alone (`SetMaterialColor`, `SetMaterialValue`): the first change gives the entity its own copy of the material, so other entities that share it keep theirs.

```csharp
var mesh = GetComponent<StaticMeshComponent>();
mesh.SetMaterialColor(0, Color.Red);                      // a hit flash, for this entity only
mesh.SetMaterialValue(0, MaterialValue.Roughness, 0.2f);
```

## Exposure, color and fog

`PostProcess` sets the running scene's exposure and color grading, `Fog` its height fog. A change lasts until the scene is left. Bloom and depth of field follow the graphics settings and the camera, and are not set from scripts.

```csharp
PostProcess.Saturation = 0.2f;   // a near-death look
Fog.Enabled = true;
Fog.Density = 0.1f;
```

## Changing scenes

A **Scene** field in the Properties panel takes a scene asset. `scene.Load()` replaces the running scene when the frame ends: everything in the old scene ends with its scripts' `OnDestroy`, except entities with `Persistent = true`, which move to the new scene with their children and scripts (without a second `OnCreate`). `Time.TimeScale` carries over. `scene.LoadAdditive()` adds a scene's entities to the running one, and `scene.Unload()` removes what it added. `Scene.Current` is the running scene, so `Scene.Current.Load()` restarts it.

```csharp
public Scene NextLevel;

void OnCreate() => Persistent = true;          // this script and its entity survive the load
void OnTriggerBegin(Entity other) => NextLevel.Load();
```

### Loading screens

The exported game keeps its splash image up until its shaders are ready and the first frames are drawn. A change of scene happens in one frame, and the last picture stays on screen while it loads, so for a long level show your loading canvas first and load a moment later:

```csharp
loadingCanvas.Active = true;
Timer.After(0.1f, () => NextLevel.Load());
```

## Timers and coroutines

```csharp
Timer.After(2.0f, () => Log.Info("two seconds later"));
Timer flash = Every(0.5f, ToggleLight);        // an entity's timer stops when the entity is destroyed
flash.Cancel();

IEnumerator Blink()
{
	var mesh = GetComponent<StaticMeshComponent>();
	mesh.Enabled = false;
	yield return new WaitForSeconds(3.0f);      // game time: a Time.TimeScale of 0 holds it
	mesh.Enabled = true;
}
void OnCollisionBegin(Entity other) => StartCoroutine(Blink());
```

`yield return null` waits a frame; `WaitForSeconds` counts game time and `WaitForSecondsRealtime` real time; `WaitUntil`, `WaitWhile` and `WaitForFixedUpdate` wait for a condition or the next physics step; yielding another `Coroutine` or `IEnumerator` waits for it. Timers and coroutines owned by an entity end when it is destroyed and wait while it is switched off.

## Player options

`GameSettings` sets fullscreen, resolution, VSync, the frame rate limit and graphics quality from an options menu, and `Save()` keeps them for the next launch. See [Exporting a Game](../editor/export).

## The application

`Application.IsFocused`, `Width` and `Height` describe the window (in the editor, the Game View). `Application.Paused = true` pauses scripts, physics and animation; timers started with `unscaled: true` and `WaitForSecondsRealtime` keep counting, which is how a paused game un-pauses itself. The events `FocusChanged`, `PauseChanged`, `Resized` and `Quitting` report changes; `Quitting` fires when the game ends (and when Play stops in the editor), before scripts get `OnDestroy`. Remove handlers you added in `OnDestroy`.

# C# API Reference

Everything a script can use from the `Lux` namespace, generated from the scripting assembly the editor ships with. For how scripts fit together, start with [C# Scripts](../scripting/csharp-scripts).

## Entities and assets

- [AssetRef](AssetRef) — The base of script fields that reference an asset.
- [Entity](Entity) — An object in the running scene, and the base class of every entity script.
- [Material](Material) — A material asset.
- [Mesh](Mesh) — A mesh asset.
- [Prefab](Prefab) — A prefab asset, for [`Entity.Instantiate`](Entity).
- [Scene](Scene) — A scene asset.
- [StaticMesh](StaticMesh) — A static mesh asset.
- [Texture2D](Texture2D) — A texture asset.

## Components

- [AreaLightComponent](AreaLightComponent) — A light with a surface: a rectangle, disk, sphere or tube, set in the inspector.
- [AudioListenerComponent](AudioListenerComponent) — Where the game hears from.
- [AudioPortalComponent](AudioPortalComponent) — Acoustic shutter and optional link between two AudioZone components.
- [AudioSourceComponent](AudioSourceComponent) — Plays a Sound from the entity.
- [AudioSurfaceComponent](AudioSurfaceComponent) — Overrides the acoustic material and surface sounds of the entity's colliders.
- [AudioZoneComponent](AudioZoneComponent) — Scene-owned ambience and snapshot zone.
- [BoxCollider2DComponent](BoxCollider2DComponent) — A box shape for the entity's 2D rigid body.
- [BoxColliderComponent](BoxColliderComponent) — A box shape for the entity's 3D rigid body or character.
- [CameraComponent](CameraComponent) — A camera the game can render from.
- [CapsuleCollider2DComponent](CapsuleCollider2DComponent) — A 2D capsule collider: a box with rounded ends.
- [CapsuleColliderComponent](CapsuleColliderComponent) — A capsule shape (along Y) for the entity's 3D rigid body or character.
- [CharacterControllerComponent](CharacterControllerComponent) — A character that walks on the world instead of being pushed around by it (a Jolt virtual character): it climbs steps and slopes, rides moving platforms and stops at walls.
- [CircleCollider2DComponent](CircleCollider2DComponent) — A circle shape for the entity's 2D rigid body.
- [CircleRendererComponent](CircleRendererComponent) — Draws a circle or ring (2D).
- [CloudLayerComponent](CloudLayerComponent) — The clouds across the whole sky, on the scene's Environment Clouds entity.
- [Component](Component) — The base of the component classes scripts read and change.
- [DirectionalLightComponent](DirectionalLightComponent) — A light like the sun: parallel rays from the direction the entity faces.
- [EdgeCollider2DComponent](EdgeCollider2DComponent) — A 2D collider made of a line through points, for ground and walls.
- [GrassPusherComponent](GrassPusherComponent) — Pushes blade grass over as the entity moves through it.
- [Joint2DComponent](Joint2DComponent) — Joins this entity's 2D body to another one, or to a fixed point of the world.
- [JointComponent](JointComponent) — Joins this entity's 3D body to another body, or to the world.
- [LightComponent](LightComponent) — The base of the lights that shine from an entity: [`DirectionalLightComponent`](DirectionalLightComponent), [`PointLightComponent`](PointLightComponent), [`SpotLightComponent`](SpotLightComponent) and [`AreaLightComponent`](AreaLightComponent).
- [MeshColliderComponent](MeshColliderComponent) — A collider shaped like a mesh; also acoustic geometry.
- [MusicDirectorComponent](MusicDirectorComponent) — The scene's music director as authored in the inspector: what plays when the game starts.
- [ParticleSystemComponent](ParticleSystemComponent) — Releases many small quads (smoke, sparks, dust) from this entity: play it, stop it, burst it.
- [PointLightComponent](PointLightComponent) — A light that shines in every direction from a point.
- [PolygonCollider2DComponent](PolygonCollider2DComponent) — A convex 2D collider with up to eight corners.
- [RigidBody2DComponent](RigidBody2DComponent) — A 2D physics body (Box2D).
- [RigidBodyComponent](RigidBodyComponent) — A 3D physics body (Jolt).
- [SkeletonComponent](SkeletonComponent) — A skinned mesh's animation: playback of a clip or an animation graph, graph parameters, bone transforms and bone attachments.
- [SkyLightComponent](SkyLightComponent) — The light and reflections from the sky, the environment the scene sits in.
- [SphereColliderComponent](SphereColliderComponent) — A sphere shape for the entity's 3D rigid body or character.
- [SpotLightComponent](SpotLightComponent) — A cone of light.
- [SpriteAnimatorComponent](SpriteAnimatorComponent) — Plays the sprite sheet's animation clips on this entity's [`SpriteRendererComponent`](SpriteRendererComponent).
- [SpriteRendererComponent](SpriteRendererComponent) — Draws a textured or colored quad (2D).
- [StaticMeshComponent](StaticMeshComponent) — A mesh drawn at the entity.
- [TagComponent](TagComponent) — The entity's name.
- [TerrainComponent](TerrainComponent) — The ground: a heightmap, sculpted in the editor or generated from a seed.
- [TextComponent](TextComponent) — Draws text in the world with an MSDF font.
- [TilemapComponent](TilemapComponent) — A grid of tiles from a sprite sheet, in layers.
- [TransformComponent](TransformComponent) — Position, rotation and scale relative to the parent.
- [TreeComponent](TreeComponent) — A tree grown from a seed at the entity.
- [UICanvasComponent](UICanvasComponent) — The root of a user interface: the elements under it are drawn over the game, scaled to the screen.
- [UIElementComponent](UIElementComponent) — A rectangle in a user interface, placed inside its parent by anchors and offsets.
- [UIImageComponent](UIImageComponent) — Fills an element with a color or a texture.
- [UITextComponent](UITextComponent) — Text inside an element.
- [UIWidgetComponent](UIWidgetComponent) — Behaviour of an element: a button, toggle, slider, progress bar, text input or scroll list.
- [VolumetricCloudComponent](VolumetricCloudComponent) — A cloud placed in the world.
- [WaterComponent](WaterComponent) — A lake, sea or river.
- [WindComponent](WindComponent) — The scene's wind, which grass sways in.

## Input

- [GamepadAxis](GamepadAxis) — A gamepad axis.
- [GamepadButton](GamepadButton) — A gamepad button in the standard layout, the same on every mapped controller.
- [Input](Input) — Keyboard, mouse and gamepad input, read from scripts.
- [KeyCode](KeyCode) — A keyboard key, by its position on a US layout.
- [MouseButton](MouseButton) — A mouse button.

## Math

- [Vector2](Vector2) — A 2D vector of floats: a 2D position, size or direction.
- [Vector3](Vector3) — A 3D vector of floats: a position, direction, scale or Euler rotation.
- [Vector4](Vector4) — A 4D vector of floats, most often an RGBA color with components from 0 to 1.

## Audio

- [Accessibility](Accessibility) — Player audio preferences.
- [AcousticGeometryMode](AcousticGeometryMode) — How a mesh takes part in ray-traced acoustics.
- [AcousticMaterial](AcousticMaterial) — What a surface is made of, for ray-traced acoustics and surface sounds.
- [Audio](Audio) — Gameplay audio.
- [AudioCategory](AudioCategory) — A volume category the player can set, mapped to a mixer bus in Project Settings.
- [AudioDynamicRange](AudioDynamicRange) — How much the mix's loud and quiet parts are evened out.
- [AudioZoneShape](AudioZoneShape) — The shape of an [`AudioZoneComponent`](AudioZoneComponent).
- [Dialogue](Dialogue) — Scene-owned dialogue.
- [DialogueHandle](DialogueHandle) — A line of dialogue that was asked to play.
- [DialogueQueueMode](DialogueQueueMode) — What [`Dialogue.Speak`](Dialogue) does while another line is playing.
- [Music](Music) — Scene-owned interactive music.
- [MusicSync](MusicSync) — When [`Music.QueueTransition`](Music) switches to the new music.

## Debugging

- [Gizmos](Gizmos) — Debug lines drawn in the world while the game runs, in the editor and in the player (not in Dist builds).
- [Log](Log) — Writes messages to the editor's Log panel and the log file.

## Attributes

- [EditorAssignableAttribute](EditorAssignableAttribute) — Marks a class whose fields the engine stores as an ID (an entity or an asset).
- [HeaderAttribute](HeaderAttribute) — Draws a bold label above the field, to group the fields that follow.
- [RangeAttribute](RangeAttribute) — Draws a numeric field as a slider clamped to [[`RangeAttribute.Min`](RangeAttribute), [`RangeAttribute.Max`](RangeAttribute)].
- [ShowInEditorAttribute](ShowInEditorAttribute) — Shows a private or protected field in the inspector (public fields show already).
- [TooltipAttribute](TooltipAttribute) — Shows help text when the field's label is hovered in the inspector.

## Other

- [Application](Application) — The running game: quitting it, pausing it, and being told when the window gains or loses focus, the view is resized, or the game ends.
- [CapsuleDirection2D](CapsuleDirection2D) — The long axis of a 2D capsule.
- [CloudHeight](CloudHeight) — Which sheet of the sky clouds.
- [CloudSheet](CloudSheet) — One layer of the sky clouds, as [`CloudLayerComponent.Layer`](CloudLayerComponent) returns it.
- [CollisionDetection](CollisionDetection) — How a fast 3D body looks for what it hits.
- [Color](Color) — A linear RGBA color with components from 0 to 1.
- [Coroutine](Coroutine) — A routine started with [`Entity.StartCoroutine`](Entity): a method that returns `System.Collections.IEnumerator` and pauses at each `yield return`.
- [CursorMode](CursorMode) — How the mouse cursor behaves over the game window, for [`Input.SetCursorMode`](Input).
- [EventInstance](EventInstance) — An owned Sound instance.
- [ExposureMode](ExposureMode) — How the scene's exposure is decided.
- [Fog](Fog) — The running scene's height fog.
- [ForceMode](ForceMode) — How [`RigidBodyComponent.AddForce`](RigidBodyComponent) treats its vector.
- [GameSettings](GameSettings) — What the player chooses in an options menu: fullscreen, resolution, VSync, frame rate limit and graphics quality.
- [GamepadTrigger](GamepadTrigger) — The left or right trigger, for adaptive trigger effects.
- [GamepadType](GamepadType) — Which family a gamepad belongs to, to pick its button prompts.
- [HorizontalAlignment](HorizontalAlignment) — Where UI text sits across its element.
- [InputActions](InputActions) — The game's named inputs, edited in Project Settings > Input, such as "Jump" or "MoveX".
- [Joint2DType](Joint2DType) — How a 2D joint holds two bodies.
- [JointType](JointType) — How a [`JointComponent`](JointComponent) holds its two bodies.
- [Localization](Localization) — The game's language and the text of its string tables (.lstrings).
- [LockedAxes](LockedAxes) — The movements a 3D body is not allowed to make.
- [MaterialValue](MaterialValue) — The scalar values of a material that [`StaticMeshComponent.GetMaterialValue`](StaticMeshComponent) reads and writes.
- [Mathf](Mathf) — Single-precision maths helpers for gameplay: clamping, interpolation, angles and smoothing.
- [Physics](Physics) — Questions about the physics world: what a ray or a moving shape would hit, and what overlaps a shape.
- [Physics2D](Physics2D) — Questions about the 2D physics world: what a ray hits and which colliders overlap a shape.
- [PostProcess](PostProcess) — The running scene's exposure and color grading.
- [QualityCategory](QualityCategory) — A part of the graphics a player can set a tier for.
- [QualityLevel](QualityLevel) — A graphics quality tier.
- [Quaternion](Quaternion) — A rotation in 3D.
- [Random](Random) — Random numbers for gameplay.
- [Ray](Ray) — A line starting at a point, as [`CameraComponent.ScreenPointToRay`](CameraComponent) returns it.
- [RaycastHit](RaycastHit) — What a [`Physics`](Physics) ray or shape cast hit.
- [RaycastHit2D](RaycastHit2D) — What a [`Physics2D`](Physics2D) ray hit.
- [RigidBodyType](RigidBodyType) — Which motion a 3D body has.
- [SaveGame](SaveGame) — One save slot: named values of any plain type (numbers, text, [`Vector3`](Vector3), your own classes, lists, `byte[]` blobs), kept in the player's user folder.
- [Sound](Sound) — A Sound asset (.lsound), played by the native audio backend.
- [SoundAttenuation](SoundAttenuation) — How a 3D Sound gets quieter with distance.
- [SoundBank](SoundBank) — A Sound Bank asset (.lbank): Sounds that load and unload together.
- [SoundCue](SoundCue) — A sound playing near the listener, for drawing visual sound cues.
- [Subtitle](Subtitle) — A subtitle, caption or description line, for drawing your own subtitle UI.
- [Time](Time) — The game clock.
- [Timer](Timer) — A callback set to run later, or every so often, by [`Timer.After`](Timer), [`Timer.Every`](Timer), [`Entity.After`](Entity) or [`Entity.Every`](Entity).
- [Tonemapper](Tonemapper) — The curve that turns the scene's light into the screen's colors.
- [TreeCondition](TreeCondition) — Whether a [`TreeComponent`](TreeComponent) stands in leaf, stands dead, or lies fallen.
- [TreeSpecies](TreeSpecies) — The species a [`TreeComponent`](TreeComponent) can grow.
- [TriggerEffect](TriggerEffect) — A DualSense adaptive-trigger effect, built with [`TriggerEffect.Resistance`](TriggerEffect), [`TriggerEffect.Weapon`](TriggerEffect), [`TriggerEffect.Vibration`](TriggerEffect) or [`TriggerEffect.Off`](TriggerEffect).
- [TriggerEffectType](TriggerEffectType) — The kind of a [`TriggerEffect`](TriggerEffect).
- [UI](UI) — Game UI events that are not about one widget.
- [VerticalAlignment](VerticalAlignment) — Where UI text sits from the top to the bottom of its element.
- [WaitForFixedUpdate](WaitForFixedUpdate) — Waits for the next physics step, then continues just before the next `OnFixedUpdate` round has finished.
- [WaitForSeconds](WaitForSeconds) — Waits for a number of seconds of game time.
- [WaitForSecondsRealtime](WaitForSecondsRealtime) — Waits for a number of seconds of real time, whatever [`Time.TimeScale`](Time) is.
- [WaitUntil](WaitUntil) — Waits until a condition becomes true.
- [WaitWhile](WaitWhile) — Waits while a condition is true.
- [WaterShape](WaterShape) — The outline of a body of water.
- [YieldInstruction](YieldInstruction) — Something a coroutine can `yield return` to wait: [`WaitForSeconds`](WaitForSeconds), [`WaitForSecondsRealtime`](WaitForSecondsRealtime), [`WaitUntil`](WaitUntil), [`WaitWhile`](WaitWhile), [`WaitForFixedUpdate`](WaitForFixedUpdate), or another [`Coroutine`](Coroutine).


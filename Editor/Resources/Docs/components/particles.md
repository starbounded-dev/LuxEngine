# Particles

A **Particle System** releases many small quads (smoke, sparks, dust, rain) from an entity. Add one with **Create > Create Effects > Particle System**, or **Add Component > Particle System**. Everything about it is on the component, so it is saved in the scene, copied with the entity and kept in prefabs.

A system plays when the scene plays. Turn on **Preview In Editor** to watch it without pressing Play.

## Emission

- **Looping** and **Duration**: a looping system starts over when its duration ends; a one-shot system stops releasing at its duration and its particles live out their lifetime. **Prewarm** starts a looping system as if one whole duration had already played.
- **Rate**: particles released per second. **Bursts** release a number of particles at once at a time, repeated for a number of cycles. Up to four.
- **Max Particles**: a release past this many live particles is dropped. No system goes past 20 000.

## Where particles run

3D particles are simulated on the GPU. 2D particles run on the CPU unless the project turns on [GPU 2D Particles](../editor/gpu-options). GPU systems share about a million particle slots; a system takes one to four times its Max Particles, more when its shortest and longest lifetime are far apart. When the buffers grow, some systems are missing for one frame. Past a million, the last systems are not drawn and the log says so.

A very large 3D system whose lifetimes are far apart (Max Particles times longest over shortest lifetime above 80 000) runs on the CPU instead: it does not collide, and a frame draws at most 50 000 such particles.

## Shape and start values

**Shape** picks where particles start and which way they go: a **Cone** (angle from straight up, +Y), a **Sphere**, or a **Box**. The selected system's shape is drawn in the viewport in blue. **Lifetime**, **Speed**, **Size**, **Rotation** and **Angular Velocity** are each a minimum and a maximum; every particle takes a random value in between. **Start Color** is multiplied by the color over life; values above 1 glow when Bloom is on.

## Motion

**Gravity** is in units per second squared (a positive Y rises, like smoke). **Drag** slows particles down, towards the **Wind** when there is one. **Attraction** pulls particles towards a point set by **Attractor Offset** (negative pushes them away). **Mass** makes drag, wind and attraction move a particle less. With **World Space** on, particles stay where they were released when the entity moves; off, they travel with it.

## Collision

Turn on **Collision** to make particles bounce. **Bounce** is how much speed they keep (0 stops them against the surface, 1 keeps it all) and **Friction** slows the ones sliding on it.

- **Colliders**: box, sphere and capsule colliders stop particles everywhere, on screen or not, and a moving rigid body pushes them. 2D systems use 2D box and circle colliders. Up to 128 colliders.
- **What the camera sees**: 3D particles also bounce off visible surfaces, which covers mesh colliders and scenery without a collider.

Particles do not push objects back. A very fast particle can cross a very thin wall.

## Over life

**Size**, **Speed** and **Color** change from a particle's birth to its death, drawn as two curves and a gradient with up to eight keys. By default the color fades out. Drag a key to move it (the first and last keys move up and down only), double-click an empty place to add one, right-click a key to remove it. A curve is a multiplier on the start value; the gradient is multiplied by the start color.

## The Particle Editor

**Open Particle Editor** on the component (or **View > Particle Editor**) opens a panel for the selected system. With **Preview** on, the system plays in the editor without pressing Play: **Pause** and **Play** freeze and resume it, **Restart** starts it over, **Step** moves it one frame while paused, **Clear** removes the particles in the air. It shows how many particles are alive against Max Particles, how far into its duration the system is, and how many releases were dropped because the limit was reached. The panel holds the over-life curves and gradient with more room; the inspector keeps every other setting.

## Particle graph

A **particle graph** (`.lpgraph`) drives particles with math and noise, for effects the settings above cannot make: turbulence, swirls, pulsing emitters, colors that depend on speed. Make one with **New Graph** in the Particle Editor, or **New > Particle Graph** in the Content Browser, and set it as the component's **Graph**. **Open Graph** shows it in the Node Canvas; the particles follow while you edit.

The **Particle Output** node has two kinds of pins. Only connected ones change anything.

| Pin | What it does |
|---|---|
| Spawn Rate x | Multiplies Rate, read every step |
| Spawn Offset, Spawn Velocity + | Added when a particle is born, in the emitter's axes |
| Lifetime 0-1 | Picks the lifetime between the Lifetime minimum (0) and maximum (1) |
| Spawn Size x | Multiplies the start size |
| Acceleration | Added to the velocity during the particle's life |
| Size x, Color x | Multiply size and color over its life |

Inputs are the particle's **Age**, **Life 0-1**, **Lifetime**, **Position**, **Velocity** and **Random** (a fixed number per particle), and the emitter's **Time**. **Noise** gives smooth noise from -1 to 1 on x, y and z at a point; connect it to Acceleration for turbulence. Right-click or press Space to add a node. Each stage (spawn rate, birth, motion, look) holds at most 32 values.

The sample scene **ParticlesPhysicsGraph** has mesh particles bouncing on colliders, a graph of swirling sparks and sparks with trails.

## Trails

Set **Trail Length** above 0 to draw the path each particle has taken over that many seconds, up to 10, behind it. The trail takes the particle's size, color and texture, and narrows and fades to its tail. It follows the real path, including bounces, wind and graph motion, and it ends when its particle dies. Billboard and Sprite systems draw trails; Mesh systems do not. A very large 3D system that runs on the CPU (see above) draws none. A trail costs up to 16 quads a particle, and a CPU system's segments count against the 50 000 particles a frame.

## Texture sheet

A texture with **Tiles X** by **Tiles Y** frames (frame 0 is the top left) plays over each particle's life (**Cycles** times) or picks a random frame per particle.

## Renderer

- **Render Mode**: **Mesh (3D)** draws a static mesh for each particle (**Mesh**, **Roughness**, **Metalness**), lit and shadowed like the scene, with ambient occlusion; particles tumble with Rotation and Angular Velocity, Size scales the mesh and color above 1 glows. Mesh particles are opaque and cast shadows from the sun, spot lights, point lights and area lights. The path tracer shows them with the same colour, texture and surface; it holds up to 131,072 particle slots (each system's **Max Particles**, more when its **Lifetime** range is wide, times its mesh's submeshes) and leaves out whole systems beyond that. A moving system restarts its accumulation. Exported Dist games have no ray tracing. **Billboard (3D)** draws camera-facing quads in the 3D scene; **Sprite (2D)** draws sprites in the 2D draw order, so **Sorting Layer** and **Order In Layer** apply.
- **Blend**: Alpha, Additive or Premultiplied, in 3D and in 2D.
- **Soft Distance** (3D): particles fade out over this distance where they meet geometry, so there is no hard line.
- **Seed**: the same seed gives the same particles every time.
- **Play On Awake**: off, nothing is released until a script plays the system.

3D particles are drawn after transparent meshes. A particle behind a glass pane is dimmed by the pane's opacity.

## From a script

```csharp
var sparks = FindEntityByName("Sparks").GetComponent<ParticleSystemComponent>();
sparks.Emit(30);          // a burst right now
sparks.Play();            // start releasing at the rate
sparks.Stop();            // stop releasing; the particles in the air finish their life
sparks.Pause();           // freeze everything; Play() resumes
sparks.Clear();           // remove every particle
sparks.EmissionRate = 80; // particles per second
sparks.StartColor = new Vector4(4, 2, 0.5f, 1);
sparks.Speed = new Vector2(2, 5);   // (min, max), like Size and Lifetime
sparks.Gravity = new Vector3(0, -3, 0);
sparks.Collision = true;
sparks.Wind = new Vector3(2, 0, 0);
sparks.TrailLength = 0.25f;
```

`IsPlaying` is true while the system releases particles or has some in the air, and is not paused. `ParticleCount` is how many are alive. With **Play On Awake** off, nothing is released until `Play()`, but `Emit` works at once. A one-shot system that has ended starts again with `Play()`. See the API reference for [ParticleSystemComponent](../api/ParticleSystemComponent).

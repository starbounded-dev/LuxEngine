# ParticleSystemComponent

`public class ParticleSystemComponent : Component`

Releases many small quads (smoke, sparks, dust) from this entity: play it, stop it, burst it.

## Properties

| Name | Type | Access | Description |
|---|---|---|---|
| `Attraction` | `float` | get, set | Force towards the attractor; negative pushes away. |
| `AttractorOffset` | `Vector3` | get, set | Where the attractor is, from the emitter, in world axes. |
| `Bounce` | `float` | get, set | Part of the speed kept by a bounce, 0 to 1. |
| `Collision` | `bool` | get, set | Whether particles bounce off colliders (and, for 3D particles, off what the camera sees). |
| `EmissionRate` | `float` | get, set | Particles released per second. |
| `Friction` | `float` | get, set | How much a surface slows a sliding particle, 0 to 1. |
| `Gravity` | `Vector3` | get, set | Acceleration in units per second squared. |
| `IsPlaying` | `bool` | get | True while the system is releasing particles or has some in the air, and is not paused. |
| `Lifetime` | `Vector2` | get, set | Seconds a particle lives, as (min, max); each takes a random value in between. Changing it starts a 3D system over. |
| `Looping` | `bool` | get, set | Whether the system starts over when its duration ends. |
| `Mass` | `float` | get, set | A heavier particle is moved less by drag, wind and attraction. |
| `MaxParticles` | `int` | get, set | The most particles alive at once; releases past it are dropped. Changing it starts a 3D system over. |
| `ParticleCount` | `int` | get | How many particles are alive. |
| `Size` | `Vector2` | get, set | Start size in units, as (min, max). |
| `Speed` | `Vector2` | get, set | Start speed in units per second, as (min, max). |
| `StartColor` | `Vector4` | get, set | Color (RGBA) multiplied by the color over life; above 1 glows with Bloom. |
| `TrailLength` | `float` | get, set | Seconds of its path drawn behind each particle, narrowing to the tail; 0 is no trail, 10 the most. Billboard and sprite systems. |
| `Wind` | `Vector3` | get, set | The air's velocity in world space, felt through drag. |

## Methods

```
public void Clear()
```

Removes every particle at once. It does not stop the system releasing more.

```
public void Emit(int count)
```

Releases `count` particles right now, whatever the rate says (a burst from a script). Past the system's Max Particles the rest are dropped.

```
public void Pause()
```

Freezes every particle where it is. [`ParticleSystemComponent.Play`](ParticleSystemComponent) resumes.

```
public void Play()
```

Starts releasing particles, from the beginning of the system's duration when it had stopped or a one-shot system had ended, and resumes a paused one.

```
public void Stop()
```

Stops releasing particles. Those already in the air live out their life; [`ParticleSystemComponent.Clear`](ParticleSystemComponent) removes them.

[All types](index)

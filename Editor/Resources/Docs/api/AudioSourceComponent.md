# AudioSourceComponent

`public class AudioSourceComponent : Component`

Plays a Sound from the entity.

## Properties

| Name | Type | Access | Description |
|---|---|---|---|
| `Attenuation` | `SoundAttenuation` | get, set | How it gets quieter with distance. |
| `ConeInnerAngle` | `float` | get, set | Full volume inside this many degrees along the entity's forward (-Z); 360 is no cone. At most [`AudioSourceComponent.ConeOuterAngle`](AudioSourceComponent). |
| `ConeOuterAngle` | `float` | get, set | [`AudioSourceComponent.ConeOuterVolume`](AudioSourceComponent) beyond this many degrees, a blend in between. |
| `ConeOuterVolume` | `float` | get, set | Volume outside the cone, 0 to 1. |
| `DistanceCulling` | `bool` | get, set | Release instances beyond every listener's authored event range. Loops suspend and resume; inaudible one-shots are discarded. Default false. |
| `Doppler` | `float` | get, set | How much movement bends the pitch, 0 to 5: 1 is natural, 0 is off. |
| `Is3D` | `bool` | get, set | True: heard from the entity's position. False: 2D, the same everywhere. |
| `IsCulled` | `bool` | get | Whether [`AudioSourceComponent.DistanceCulling`](AudioSourceComponent) has released the event right now. Main thread only. |
| `IsPaused` | `bool` | get, set | Pauses or resumes the event from the script, on top of the scene's pause. |
| `IsPlaying` | `bool` | get | Whether the event is playing. |
| `MaxDistance` | `float` | get, set | Attenuation stops at this many meters. At least [`AudioSourceComponent.MinDistance`](AudioSourceComponent). |
| `MinDistance` | `float` | get, set | Full volume up to this many meters. Above 0 and at most [`AudioSourceComponent.MaxDistance`](AudioSourceComponent). |
| `OcclusionGain` | `float` | get | Low-frequency occlusion applied to this source's Occlusion parameter this frame: 1 is a clear path, 0 fully blocked. 1 outside Play and while culled. Read-only; useful for gameplay such as AI hearing. |
| `OverrideSpatial` | `bool` | get, set | Whether this source uses its own 3D settings instead of its Sound's. Setting any of the properties below turns it on, starting from the Sound's; false goes back to the Sound's. |
| `Pitch` | `float` | get, set | Pitch multiplier (1 is unchanged). |
| `Priority` | `int` | get, set | Voice priority: 0 is highest, 256 is lowest. |
| `Rolloff` | `float` | get, set | How quickly it falls off; 1 is natural. |
| `Sound` | `Sound?` | get, set | The Sound this source plays; setting it takes effect on the next [`AudioSourceComponent.Play`](AudioSourceComponent). |
| `TimelinePosition` | `int` | get, set | The event's timeline position in milliseconds; setting it seeks. |
| `Volume` | `float` | get, set | Volume multiplier on top of the event's authored volume (1 is unchanged). |

## Methods

```
public float GetParameter(string name)
```

Reads one of the event's parameters.

```
public void Play()
```

Starts the event.

```
public void Restart()
```

Stops the event at once and starts it again.

```
public void SetEvent(string guidOrPath)
```

FMOD events are gone; use [`AudioSourceComponent.SetSound`](AudioSourceComponent) or [`AudioSourceComponent.Sound`](AudioSourceComponent).

```
public void SetParameter(string name, float value)
```

Sets one of the event's parameters.

```
public void SetParameterLabel(string name, string label)
```

Sets a labeled parameter by its label.

```
public void SetSound(string soundPath)
```

Assigns a different Sound by its path relative to Assets (`"Audio/Sounds/Fart"`); it plays on the next [`AudioSourceComponent.Play`](AudioSourceComponent). An unknown path leaves the current Sound.

```
public void Stop(bool allowFadeOut = true)
```

Stops the event.

- `allowFadeOut`: True lets the event's authored fade-out play; false cuts it.

[All types](index)

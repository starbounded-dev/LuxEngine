# Audio

Sound is authored as **Sound** assets in the editor: a Sound carries its clips, variation, bus and 3D settings, so a component only places and triggers it. [Authoring Audio](../editor/audio-authoring) walks through it.

## Audio Source

Plays one Sound from an entity.

- **Sound** — the Sound to play.
- **Play On Awake** — start when the game starts.
- **Volume** and **Pitch** multipliers, and **Parameter Overrides** that set the Sound's own parameters for this source, so two entities can share one Sound and still sound different.
- **Priority** and **Distance Culling** keep busy scenes within the voice budget.
- **Override 3D Settings** gives this source its own 3D settings instead of its Sound's.
- Switching the component off stops the sound.

## 3D sound

A 3D sound is heard from its entity: left or right, near or far. Set it in the **3D Sound** section of the [Sound Editor](../editor/audio-authoring), or on one source with **Override 3D Settings**.

- **3D** — off plays the sound in 2D, the same everywhere (music, menus).
- **Attenuation**, **Min Distance**, **Max Distance**, **Rolloff** — how it fades. It is at full volume up to the minimum. Linear is silent at the maximum; Inverse fades like a real source and stops fading there.
- **Doppler** — how much movement bends the pitch, like a passing car. 1 is natural, 0 is off (the default).
- **Cone Inner Angle**, **Cone Outer Angle**, **Cone Outer Volume** — for a sound that points somewhere, like a loudspeaker. It points along the entity's forward (-Z).

Select the entity to see its range in the Scene View: the inner sphere is the minimum distance, the outer one the maximum, plus the cone if there is one.

Speakers can only place a sound left or right. With headphones, the player can turn on **3D sound for headphones** in the **F10** menu to also tell above, below and behind apart. It uses one average head shape, so it works better for some people than others.

The **Sound Tour** [sample](../getting-started/sample-games) lets you hear each of these.

## Audio Listener

The ears of the scene. Put it on the camera or on the player. A scene without one is heard from its primary camera.

## Music Director

The scene's music, set up in one place. Add a **Music Director** component to any entity and give it a music Sound. **Play On Awake** starts it with the game, **Initial State** picks the State label it starts in and **Intensity** (0 to 1) its starting intensity. During the game, scripts change the music with [`Music`](../api/Music). See [Authoring Audio](../editor/audio-authoring).

## Acoustics

The engine can trace how sound travels through the level: walls muffle, rooms reverberate and doorways let sound through. **Audio Zone**, **Audio Portal** and **Audio Surface** components describe rooms, openings and what surfaces are made of. The **Audio Debugger** panel shows what the listener hears and why. A detailed prop up to 4 m across is traced as its bounding box; add a **Mesh Collider** to have its exact shape traced.

## From a script

```
AudioSourceComponent source = GetComponent<AudioSourceComponent>();
source.SetParameter("Speed", 3.0f);
if (!source.IsPlaying)
	source.Play();

// 3D settings of this source only; they start from its Sound's.
source.Is3D = true;
source.MaxDistance = 40.0f;
source.Doppler = 1.0f;

// For players on headphones.
Accessibility.Headphones = true;
```

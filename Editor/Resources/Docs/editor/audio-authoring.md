# Authoring Audio

Sound in LuxEngine is authored in the editor, with nothing else to install. An **audio file** (`.wav`, `.ogg`, `.mp3`, `.flac`) becomes a **Sound** (`.lsound`): which clips play, with what variation, how loud, where in the mix, and how it behaves in 3D. **Sound Banks** (`.lbank`) group Sounds that load together, and the **Audio Mixer** shapes the mix.

## Make a Sound

- Drop an audio file into the Content Browser. Right-click it and choose **Create Sound** (several selected files make one Random Sound that plays a different one each time), or use **New › Sound**.
- Double-click the Sound to open the **Sound Editor**: a tree of clips and containers (Random, Sequence, Layer, Switch), volume and pitch with random variation, looping and loop regions, streaming for long music, 3D sound, parameters with curves, an instance limit, and the bus it plays on. **Play** auditions it in edit mode.

The Sound Editor keeps **Save**, **Revert**, **Play/Stop**, **Loop** and **Tree** above its
scrolling content. Choose Node, Sound, Parameters or Banks from the section selector. Drag the
splitter beside the tree when there is room; at narrow widths, **Tree** switches between the
full-width tree and details. Selecting a node opens its Node section. Revert is undoable.

**Ctrl+S** saves, **Ctrl+W** closes the current Sound, and **Space** auditions it outside text
fields. Failed saves keep your edits and show an error for retry. Closing a dirty document asks
for Save, Discard or Cancel. Hiding the panel retains documents and stops audition; switching
Sounds also stops the previous audition. The Banks section's **Refresh banks** updates membership
shown after edits in other tools; a failed bank write leaves membership unchanged.

## Use Sounds in the scene

- An [Audio Source](../components/audio) plays a Sound from an entity: pick the **Sound**, and tick **Play On Awake** to start it with the game.
- To place a Sound in the world, tick **3D** in the Sound Editor's **3D Sound** section and set its distances. One source can differ from its Sound with **Override 3D Settings**. See [3D sound](../components/audio).
- An **Audio Listener** on the camera or player is where the game hears from. Without one, it is the primary camera.
- Scripts play Sounds with `Audio.PlayOneShot(sound)` or by path, `Audio.PlayOneShot("Audio/Sounds/Click")`, or keep one with `Audio.CreateInstance` to start, move and stop it. See the [Audio API](../api/Audio).

## Load Sounds with Sound Banks

A Sound that no loaded bank holds decodes when it first plays, which can stall that frame. Put each scene's Sounds in a Sound Bank:

- **New › Sound Bank** (with Sounds selected, they go in), or the Sound Editor's **Sound Banks** section.
- Double-click a bank to open the **Sound Bank Editor**: its Sounds, the memory it holds, and **Resident** for Sounds every scene uses.
- List the bank under **View › Audio Mixer › Scene Sound Banks**. The scene loads it before it plays and frees its clips when it stops. Scripts can also call `Audio.LoadBank` and `Audio.UnloadBank`.

Bank membership and Resident changes save automatically and support undo. If saving fails, the
change is rejected and an error appears; fix the reported file problem and retry the change.
**Refresh estimates** updates decoded-memory and unbanked-Sound snapshots after edits in other
tools. Narrow banks stack their asset pickers and removal actions. Missing or unreadable banks
are reported so the inventory cannot appear complete without them.

## Parameters the engine drives

Add a parameter with this name to a Sound and the engine sets it. Each is optional.

| Parameter | Set by | Values |
|---|---|---|
| `Speed`, `Weight`, `Surface` | Footsteps played by `Audio.PlayFootstep` | Walking speed, character weight in kg, and the surface's acoustic material (a Switch picks the clip). |
| `Impulse`, `Surface` | Physics impact sounds | The collision's impulse and the surface. |
| `State` | `Music.SetState` | A labeled parameter: one label per musical state (`Explore`, `Combat`...). |
| `Intensity` | `Music.Intensity` | 0 to 1. |
| `Layer_<name>` | `Music.SetLayerEnabled("<name>", ...)` | 0 or 1, to fade a layer in and out. |

Walls and closed doors muffle every 3D Sound on their own (a low-pass and a gain), and the space's reverb sends it to the mixer's reverb return; no parameter is needed.
The Audio Debugger shows whether listener reverb is using GPU rays or a CPU worker. If GPU preparation or readback fails, the CPU worker continues the measurement and the debugger shows a warning; the Log has the cause.

## Mixing for the player

**View › Audio Mixer** holds the project's buses, effects, reverb, snapshots and VCAs. **Project Settings › Audio › Audio Accessibility** maps the player's volume sliders (Master, Music, SFX, Dialogue, UI, Ambience) to those buses, sets captions and visual cues per Sound, and gives speakers subtitle colours. Players change their own settings in the **F10** menu while the game runs.

Choose Buses, Reverb return, Snapshots, VCAs or Scene Sound Banks from the Mixer page selector.
**Save project** and **Apply** stay above the scrolling content. Buses use a resizable list/details
split when there is room. Narrow panels keep volume, dB and mute in stacked rows; select a bus
for its name, children and effects, then use **All buses** to return.

Volume and mute apply live. Structural edits, effects, reverb and snapshots require **Apply**,
which restarts the audio engine and is unavailable during Play. Save writes the authored mixer
to the project; a failed save retains the edits for retry. Snapshot preview uses the applied
snapshot and stops when you leave its page, change its structure, hide the Mixer or switch project.

## Budgets and checks

**Voice and Performance Budgets** sets the real-voice limit and the clip memory and CPU levels that log a warning. **View › Audio Debugger** shows live voices, meters, the loaded Sound Banks and clips, and the problems the engine found, such as a Sound in no bank or a source with no Sound.

The Audio Debugger has Overview, Sound Banks and clips, Acoustics, Sources, Validation and
Visualisation pages. Readings update at 4 Hz while the panel is visible. **Pause** freezes those
readings while audio keeps playing; **Refresh readings** takes one new reading even while paused.
The caption shows its age. Selecting a source, bank or clip reveals complete details when narrow.
Source search matches entity names, Sound paths and UUIDs. Missing listener distances or acoustic
results are shown as unavailable. **Validate project audio** runs a separate explicit check;
rerun it after authored edits. Visualisation controls affect the editor view, not scene data.

## Projects from before FMOD

A project made with the FMOD version of the engine opens and plays its Sounds; its FMOD events never play. **Project Settings › Audio › Legacy FMOD Data** lists what is left (*Scan for FMOD Data*) and removes it in one step (*Remove FMOD Data*). Each Audio Source that names an FMOD event but no Sound needs a Sound assigned.

### Caustic focus

Set **Caustic Focus** in Project Settings → Audio to let smoothly curved parts of an acoustic
mesh concentrate or spread reflected energy. Set it to 0 for planar spreading or to 1 for the
full estimate. Keep the reflector faces in one mesh instance, with shared edge positions.
The Audio Debugger shows LF/HF focus gains on each retained reflection. Added energy reaches
the source through the built-in reverb return and leaves dry occlusion unchanged.

The Acoustics page reports whether source propagation uses the GPU, its most recent GPU
time, completed batches and fallback warnings. Geometry and candidate preparation remain on
workers. Sources retain their last valid result while asynchronous work completes.

## Editing a Sound as a node graph

**Node Graph** in the Sound Editor's toolbar opens the Sound as a tab in the Node Canvas: the same tree, root on the left. **Add Node** adds a child or wraps the selection, **Up** and **Down** change the play order, dragging from a node's **Children** pin to another node moves it there, and Delete removes a node with its children. Drop an audio file from the Content Browser on a clip. Waveforms, curves and parameters stay in the Sound Editor. Both edit the same asset; node positions are laid out automatically and not saved.

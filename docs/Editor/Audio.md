# Audio in the Editor

Everything the editor exposes for the audio stack: the **Audio Debugger** panel, the **Audio**
section of Project Settings, the five audio components in the Inspector, and the acoustics
visualisation drawn into the viewport.

> Scope: the editor-facing surface. The runtime design — `AudioEngine`, `AudioEventInstance`,
> `AudioAcoustics` / Soundwave, bank lifetime, zones, music, dialogue, budgets — is documented in
> `.claude/docs/Architecture-LuxEngine.md` §2.10. The sample project's demo and authoring walkthrough
> lives in `Editor/LuxSampleProject/AUDIO_DEMO.md`.

The stack is the **built-in audio engine** (miniaudio, Sound assets authored in the Sound Editor, the
Audio Mixer) for playback and **Soundwave**, the engine's own acoustic kernel, for occlusion, sound
around corners and through doorways, and room reverb. Both are built in and need nothing installed.

---

## The map

| Where | What it covers |
|---|---|
| **View → Audio Debugger** | Read-only runtime state: backends, banks, events, voices, acoustics, budgets, validation |
| **Project Settings → Audio** | Budgets, desktop profiles, surface/dialogue tables, accessibility, acoustics, removing old FMOD data |
| **Inspector → Add Component → Audio** | Audio Source, Portal, Zone, Surface, Listener |
| **Viewport** | Sound paths, emitters, zone/portal wireframes, room readout |

---

## Audio Debugger

### What it is

A read-only window onto the live audio stack. It is **pure visualisation** — it reads data the two
backends already publish (`AudioEngine::GetStats` / `GetReverbSnapshot`, and the scene's
`AudioAcoustics` diagnostics, results and reverb) and adds no instrumentation of its own. Nothing you
do here changes what you hear.

Registered in `EditorLayer.cpp:393` under `PanelCategory::View` as `"AudioDebugPanel"`. It is
**closed by default**; the default layout docks it to the bottom region (`EditorLayer.cpp:1025`).

### How to use it

Open it with **View → Audio Debugger**. Most of it only has content in Play mode — outside Play the
acoustics sections report `Idle (enter Play)`.

Sections, in draw order:

| Section | What it tells you |
|---|---|
| **Backends** | Whether the audio engine (miniaudio) initialised, its version and sample rate; the acoustics backend (Soundwave) and whether it is running |
| **Playback** | Sound instances playing |
| **Sound Banks and Clips** | Every loaded Sound Bank (loads, ready or decoding, resident) and every clip in memory (size, streaming, bank and voice references) |
| **Soundwave Acoustics** | Static/moving triangle and mesh-instance counts, pending geometry, source solves and failures; GPU source-solve batches, GPU time and CPU fallback warnings; GPU or CPU reverb mode and a warning if GPU reverb failed; the listener's reverb — 60 dB decay, send, energy outside, mean free path |
| **Sources** | Per-source table: entity, Sound, distance, playback state, and the acoustics Soundwave resolved for it — occlusion, gain LF/HF, muffle, and *Paths* (`3R 1O x2`: reflections, openings, deepest bounce; `!` when a work or path budget ran out) |
| **Budgets and Bus Meters** | Real/virtual voices against budget, CPU, clip memory, per-bus input peak/RMS in dBFS |
| **Audio Validation** | The project's validation results — missing Sounds or clips, wrong playback kinds, Sounds in no Sound Bank |

**Audio Validation is the one to check before exporting.** It reports the same failures that make
an exported game silent, and it is much easier to read here than in the log.

### Visualisation — "See the Sound"

The **3D Visualisation** section draws the acoustics into the viewport. The quickest way in is
**See the Sound**, also in the viewport's options popup (the gear), which works during Play. It
turns on the showcase set below and restores your previous settings when you turn it off.

| Control | Default | What it shows |
|---|---|---|
| Show Occlusion Paths | off | Each source's line from the listener, green (clear) to red (blocked), with every wall it crosses marked and labelled `Brick 0.30 m -9.0 dB`, plus the source's total, and the reflection and doorway routes Soundwave found, fainter. Drawn through walls so the blocked part stays visible. *Wall Labels* and *Selected Source Only* refine it. Reuses the solve's results; costs nothing extra |
| All Zones and Portals | off | Every zone and portal, brightened by its live weight (zones) or how open it is (portals), labelled with the number |
| Room Acoustics Readout | off | Top-left of the viewport: the listener room's 60 dB decay, reverb send, escaping energy and mean free path, as Soundwave measures it |
| Draw Emitters | off | Rings at the listener and every source (radius 0.35) |

**Acoustic Materials** (viewport options popup, edit mode and Play) tints every surface the acoustics
see — non-Disabled mesh colliders and closed portal shutters — by its effective acoustic material,
with a legend of the materials in the scene. It replaces the physics collider view while on.

### How it was built

Two decisions are worth knowing before you change anything:

**The visualisation settings live in the panel, but the panel does not draw them.**
`AudioVisualisationSettings` is owned by `AudioDebugPanel` because that is where it is edited, and
read by `EditorLayer::DrawAudioVisualisation`, called from `OnOverlayRender`, which owns the only
`Renderer2D` with a camera already set up for the frame. The panel is the editing half; the
overlay is the drawing half.

**Everything the overlay reads was published on the main thread.** Soundwave's worker jobs hand
finished snapshots and measurements back to main, so the panel and overlay never see work in
progress.

### How to modify

- **Add a readout:** extend the relevant backend's stats struct first, then add a row. Do not reach
  into miniaudio or Soundwave from the panel — that would put instrumentation in the editor, where it cannot be
  reused by the runtime or the tests.
- **Add a visualisation mode:** add the field to `AudioVisualisationSettings`, a control in the
  panel's visualisation table, and the drawing in `EditorLayer::OnOverlayRender`.

---

## Audio Mixer

View → Audio Mixer edits the project's mixer. Defaults: Music, SFX, Dialogue and Ambience
under the master.

| Control | What it does |
|---|---|
| Bus table | Every bus by depth, with a linear volume (0–4, its dB beside it) and Mute. Both apply live while the native engine runs |
| Add Child / Rename / Remove | Act on the selected bus. Rename moves the buses below it too; Remove deletes them. Sounds on a missing bus play through the master |
| Effects | The selected bus's chain: low-pass, high-pass, peaking EQ, delay and compressor, applied top to bottom after the bus volume. Add (up to 8), reorder, bypass and remove; changes need Apply |
| VCAs | Name bus groups for `Audio.SetVCAVolume("vca:/Name", volume)`; tick the buses each one scales |
| Reverb Return | Room size, damping, width and return volume of the built-in reverb every voice sends to (Soundwave's ReverbSend plus Send curves) |
| Snapshots | Add, rename and remove named mix changes; each has a priority and per-bus volume overrides. Preview Intensity auditions the selected one live |
| Apply | Restarts the audio engine so bus layout, reverb and snapshot changes take effect; disabled during Play |
| Save Project | Writes the mixer to the `.luxproj` (`Audio.Mixer`) |

Each completed edit is one undo step. A Sound picks its bus in the Sound Editor (`Bus`). An Audio Zone's
Snapshot picker lists these snapshots in the native build; the zone's weight is the snapshot's intensity.

**Scene Sound Banks** (bottom of the panel) lists the Sound Banks the open scene loads before it plays and
unloads when it stops. Drop a bank on *Add Bank* or pick one; *Remove* drops a row. It is part of the
scene: edits go on the scene's undo stack and are saved with the scene. Disabled during Play.

## Sound Editor

Saving a Sound reaches the instances playing now, in Play and in previews: volume, pitch, curves,
parameters, 3D settings and the bus change in place; a change to the node tree, its clips or loops,
or streaming restarts them. The **Music** section draws the first clip's waveform under its
bar and beat lines and markers; drag a marker to move it (one undo step).

## Sound Banks

A Sound Bank (`.lbank`, Content Browser **New › Sound Bank**, seeded with the selected Sounds) lists
Sounds that load together. Double-click one to open the
**Sound Bank Editor**:

| Control | What it does |
|---|---|
| Resident | Load it when the game starts and never unload it: for Sounds every scene uses |
| Sounds | Drop a Sound on *Add Sound* or pick one; *Remove* drops a row. A Sound may be in several banks |
| Memory when loaded | The decoded size of its non-streaming Sounds' clips; streamed Sounds hold only stream pages |
| Sounds in no bank | Every Sound no bank holds, with *Add* to put it in this one |

Edits save at once and are undoable. The Sound Editor's **Sound Banks** section shows which banks hold
the open Sound and adds it to another. A Sound in no loaded bank still plays: it loads when it first
plays, which can stall that frame, and a Debug build warns once. Export validation warns about each Sound
a scene plays that no bank holds, and reports banks or scenes that name missing assets.

## Project Settings → Audio

Open with **View → Project Settings**, then the **Audio** section. Settings are saved with the
project and most take effect on reopen.

**Surface Table** and **Dialogue Table** — the project's shared footstep/impact Sounds and its
localized speech (each line a Sound, with a recording per language).

**Voice and Performance Budgets** — Real Voices, CPU warning %, Acoustics warning (ms of Soundwave's
main-thread update), clip memory (MiB), per-bus voice limits, and *Mute When Unfocused*. These drive the warnings
the Audio Debugger's budget section reports.

**Desktop Audio Profiles** — optional per-OS overrides (*Windows*, *Linux*). Each has *Override
defaults* and its own budgets. *Copy Default Budgets* seeds a profile from the project defaults.
The host OS selects its enabled profile for Play, validation and export.

**Legacy FMOD Data** — for projects made before FMOD was removed. *Scan for FMOD Data* lists every
FMOD reference still in the project's files (file and line, field, value): event GUIDs, paths and
banks on sources, zones, music directors and surface overrides, dialogue audio-table keys, the old
Studio settings, GUID-keyed accessibility entries, and FMOD bank entries in the asset registry. They
never play. *Remove FMOD Data* asks first, then deletes them from every file and leaves every other
line as it was; the open scene is cleared too, as one undo step. Studio project folders on disk are
left alone. Not available during Play.

**Zone Reverb** — how zone reverb and Soundwave's reverb combine: *Layer zones and Soundwave*,
*Prefer zones*, or *Prefer Soundwave*.

**Soundwave acoustics** — what muffles a source behind a wall (a low-pass and gain on its voice)
and how wet the room sounds (its send to the mixer's reverb return). Soundwave walks the direct path through acoustic geometry
and closed portals, costing each wall 30 dB per its material's transmission distance (a 0.3 m brick
wall is about 18 dB), and adds reflection and doorway routes so a source around a corner stays
audible. *Transmission Strength* scales every wall; *Acoustic Rate* and *Sources per Frame* bound the
cost; *Maximum Bounces*, *Reflection Depth*, *Opening Samples* and the work budgets bound the search.
*Reverb Rays*, *Reverb Bounces* and *Reverb Reference Decay* control the listener reverb
measurement. Each active zone also caches timed ray arrivals; *Echogram Window* bounds their
duration and *Echogram Smoothing* spreads them across nearby bins without changing total energy.
The Audio Debugger shows the measured zone send, decay, arrival count and window-limit warning.
*Air Absorption LF/HF* (dB per 100 m) darken reflected and doorway sound over their
extra length and shorten the reverb; the Sound's distance attenuation still owns how a source fades with
distance, so nothing is faded twice. *Compare Engine Ray* also runs the old physics-ray occlusion as a diagnostic. Applies on
the next Play. Projects saved with the old *Engine raycasts / VA (raytraced)* choice load unchanged
and play on Soundwave.

**Surface Sounds** — the `.lsurfaces` *Surface Table* plus impact cooldown, minimum impulse (in
Jolt's estimated kg·m/s) and minimum motion speed, with Footstep / Impact / Scrape / Roll event
slots per material. Edited in place and written with *Save Surface Table*.

**Dialogue Lines** — the `.ldialogue` *Dialogue Table*, default language, bark cooldown and radius,
then per-line speech Sound, priority, interruptibility and per-language subtitle text and *Clip*
(drop an audio file on it). *Play* auditions the line in that language. *Save Dialogue Table* writes it.

**Audio Accessibility** — the built-in caption/cue overlay, the runtime menu, default player
preferences and the caption fallback language.

**File Streaming Threshold** — audio longer than this many seconds (0–600) streams from disk
instead of loading into memory.

> Both table assets are size-capped (surface 1 MiB, dialogue 8 MiB). Exceeding the cap logs an
> error and saves nothing, leaving the previous file intact — so a "save did nothing" symptom on a
> very large table is this limit, not a bug.

---

## Audio components

**Add Component → Audio** offers all five, in this order:

| Component | What it does |
|---|---|
| **Audio Source** | Plays a Sound asset from the entity |
| **Audio Portal** | A rectangular acoustic shutter that opens between two zones |
| **Audio Zone** | A region contributing to listener zone weights |
| **Audio Surface** | Overrides the acoustic material tag from the mesh collider |
| **Audio Listener** | The listening position (index 0–7, weighted). A scene without one uses the primary camera |

### Audio Source

The **Sound** asset picker is the main control. Create a Sound from an audio file in the Content
Browser, assign it here, and use **Edit Sound** to open its authoring graph. Include the Sound in a
Sound Bank for predictable loading; the Audio Debugger shows loaded banks and clips.

**Parameter Overrides** set parameters authored on the Sound when its instance is created. They
are serialized with the component; a missing parameter is reported in the Audio log.

Play On Awake, volume and pitch are on the same component. Looping is authored on the Sound, and so
are the 3D settings (3D on/off, attenuation, distances, rolloff, doppler, cone) unless **Override 3D
Settings** is ticked, which starts from the Sound's and then belongs to this source. Selecting a 3D
source draws its minimum and maximum distance and its cone in the Scene View.

### Audio Surface, Zone, Portal

`AudioSurfaceComponent` overrides the acoustic tag that `MeshColliderComponent` otherwise supplies;
without a mesh collider it is metadata only. A mesh collider's tag can come from its render material:
set **Material Editor → Acoustics → Acoustic Material** on the material (e.g. Bricks → Brick) and
keep **Inherit From Material** on the collider (new colliders default to it; colliders from older
scenes keep their explicit tag until you tick it). The collider shows the **Effective Acoustics**
tag actually in use. `AudioZoneComponent` and `AudioPortalComponent` feed
the zone-weight system — a portal can link two zone entities, and its selected wireframe is drawn
in the viewport. The engine-side rules for all three are in `Architecture-LuxEngine.md` §2.10.

---

## Where to go next

- [Panels](Panels.md) — every other panel
- [Viewport & Camera](Viewport-and-Camera.md) — the overlay the acoustics visualisation draws into
- `Editor/LuxSampleProject/AUDIO_DEMO.md` — the demo scene and authoring your own Sounds
- `.claude/docs/Architecture-LuxEngine.md` §2.10 — the runtime audio architecture

### Caustic focus

Set **Caustic Focus** in Project Settings → Audio to let smoothly curved parts of an acoustic
mesh concentrate or spread reflected energy. Set it to 0 for planar spreading or to 1 for the
full estimate. Keep the reflector faces in one mesh instance, with shared edge positions.
The Audio Debugger shows LF/HF focus gains on each retained reflection. Added energy reaches
the source through the built-in reverb return and leaves dry occlusion unchanged.

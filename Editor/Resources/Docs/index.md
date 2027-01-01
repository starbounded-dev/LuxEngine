# LuxEngine Manual

Welcome. This manual ships with the editor, so it works offline and always matches the version you are running. Press **F1** or use **Help → Manual** to come back here.

> New to LuxEngine? Start with [Your First Game](getting-started/first-game): it takes you from an empty project to a scene you can play and export.

## Getting started

- [Sample Games](getting-started/sample-games) — Coin Run (3D), Pixel Hop (2D) and Sound Tour (3D sound), made only with the editor.
- [Your First Game](getting-started/first-game) — build, play and export a small physics scene.
- [Your First 2D Game](getting-started/2d-game) — sprites, 2D physics and a score.
- [Prefabs, Step by Step](getting-started/prefab-walkthrough) — make, place, override and spawn a prefab.

## The editor

- [The Editor at a Glance](editor/interface) — the windows, Play and Simulate.
- [Scene View and Camera](editor/viewport) — moving around, selecting and the transform gizmos.
- [Ray Tracing and Path Tracing](editor/ray-tracing) — the path tracer, ray-traced effects, lightmaps and what the terms mean.
- [Game View](editor/game-view) — the game as the player sees it.
- [Content Browser and Assets](editor/content-browser) — importing meshes and textures, creating materials and scenes.
- [Materials](editor/materials) — surfaces, textures and transparency.
- [Node Canvas](editor/material-editor) — the node editor: materials and animation graphs today.
- [Material Graphs](editor/material-graphs) — procedural materials from nodes.
- [Inspecting CPU and GPU Timings](editor/diagnostics) — live charts, paused history and GPU passes.
- [Render Scale](editor/render-scale) — supersampling, upscaling and sharpening.
- [GPU Options](editor/gpu-options) — mesh shaders, async compute, GPU particles, picking and culling.
- [Simulation Thread](editor/simulation-thread) — run the game update while the previous frame is drawn.
- [Prefabs](editor/prefabs) — reusable entity hierarchies, overrides, Apply and Revert.
- [Authoring Audio](editor/audio-authoring) — Sounds, Sound Banks, the mixer and the parameters the engine drives.
- [Project Versions and Upgrades](editor/project-versions) — what happens when you open a project made by another Lux.
- [Localization](editor/localization) — the game's text in several languages.
- [Exporting a Game](editor/export) — building a standalone player, and its settings.
- [Tool Shelf](editor/tool-shelf) — select, move, sculpt and paint from the Scene View, with a key for each tool.
- [Keyboard Shortcuts](editor/shortcuts)

## Components

- [Transform](components/transform)
- [Terrain](components/terrain) — sculpt and paint a landscape.
- [Static Mesh](components/static-mesh)
- [Skeleton](components/skeleton)
- [Animation Graph](components/animation-graph)
- [Animation Events](components/animation-events)
- [Camera](components/camera)
- [Lights](components/lights)
- [Reflection Probes and Decals](components/probes-and-decals)
- [Volumetric Clouds](components/volumetric-clouds)
- [Water](components/water)
- [Tree](components/tree) — procedural trees from a seed.
- [Environment Panel](components/environment) — one-click weather and sky, and brushes for grass, meshes, rivers and mist.
- [Physics](components/physics)
- [Physics Layers](components/physics-layers)
- [Audio](components/audio)
- [2D: Sprites, Circles and Text](components/2d)
- [Game UI](components/ui)
- [Particles](components/particles)

## Scripting

- [C# Scripts](scripting/csharp-scripts) — writing, building and reloading game code.
- [Input](scripting/input) — input actions, keyboard, mouse and gamepads.
- [Save Games](scripting/saves) — keeping the player's progress.
- [Gameplay API](scripting/gameplay-api) — time, maths, finding entities, physics queries, scenes, timers and coroutines.
- [C# API Reference](api/index) — every class, property and method a script can use.

Every component in the Properties panel has a **?** button next to its settings gear that opens its page here.

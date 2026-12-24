# Simulation Thread

**Project Settings → Simulation Thread** runs the game update (scripts, physics, animation, audio, particles) on its own thread while the previous update is being drawn. It is **off by default**, is saved with the project, and applies to Play in the editor and to exported games.

## When it helps

It saves at most the shorter of the two: the game update or the drawing work on the main thread. A scene where one of them is small gains nothing. Measure with the [profiler](diagnostics) on your own game before keeping it.

## What it costs

- **One frame of input delay.** The picture on screen is the update before the one that is running.
- A script that changes a material, or loads an asset that is not loaded yet, waits for the drawing work to finish first. A script that does this every frame gets little of the gain.
- `Input.SetCursorMode` and `Input.SetMousePosition` apply at the start of the next frame.

## When it stays off

The first update of a scene, a paused or stepped game, VR, Simulate mode, and the **Single** threading policy always run in order, as with the setting off.

## Scripts

Your scripts run on a different thread from the first frame after Play. Do not keep values in `[ThreadStatic]` fields.

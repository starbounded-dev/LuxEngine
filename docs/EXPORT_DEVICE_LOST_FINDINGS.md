# GPU device lost in exported games: findings, 2026-12-31

A point-in-time record. Related: issue #276. Windows, RTX 4070 Ti, branch `feature/procedural-terrain`.

## Symptom

A Dist export whose script generates a world at start loses the device about 15 s after launch
(`QueueSubmit2` returns -4, exit 0xC0000409), in roughly half of launches.

## Reproduce

Copy `Editor/Samples/Wilds` to another folder under `Editor/Samples`, set `StartInMenu = false` in
`Explorer.cs`, export as Dist, and launch the player about 12 times with `LUX_RUNTIME_CAPTURE` set and
`LUX_RUNTIME_CAPTURE_FRAME=1500`.

## Runs

| Variant | Device lost |
|---|---|
| Dist, as exported | about half (all batches without rivers or async compute changes) |
| Dist, script creates no river water | 7 of 13 |
| Dist, project `AsyncCompute: false` | 5 of 13 |
| Dist, `UseAsyncPipelines` forced to false | 1 of 9 |
| Release export (Aftermath on) | 0 of 8, so no GPU dump |
| Editor Play, Release | 0 of 8 |
| Dist, CPU waits after every `RHIQueueTimeline::Submit` | **0 of 13** |

The wait was `RHIDevice::API().Wait(*timeline.Fence, value)` right after a successful `QueueSubmit`.

## What it says

It is a CPU/GPU timing bug: a resource changed or freed while the GPU still uses it, or a missing
synchronisation between submissions. The wait hides it; it does not say which. Background pipeline
compiles make it more frequent but are not required. Not rivers, not async compute.

## Not checked

Plain `dev` (generated worlds do not exist there, so it needs the #276 recipe with `tests/play`, about
1 in 8, so 30 or more launches and a full rebuild of dev).

## Next

Wait after only one kind of submission at a time (frame, upload batch, copy) to find which one
matters, then check what that submission uses.

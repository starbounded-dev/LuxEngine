# Water plan

Point-in-time record (2026-12-30). The last part of the Red Dead Redemption 2 atmosphere work.

## What is built now

- A **Water** component: a flat, rectangular body of water at the entity's height. Up to 8 per scene.
- One compute pass after screen-space reflections and before clouds and fog: analytic ray and plane, waves as a
  sum of sines (normals, with a small parallax correction), refraction of the opaque scene with depth absorption,
  screen-space reflections with the sky (and height fog) behind them, a sun glint, shoreline foam and a soft edge.
- The volumetric fog ends at the water surface, not at the lake bed.

A compute pass was chosen over the glass refraction path: that one needs a mesh, a material and vertex
displacement for waves, and has no shoreline depth or screen-space reflections.

## Not built

Rivers and flow, geometric waves and an FFT ocean, planar reflections, caustics, seeing the surface from below,
buoyancy, C# access, water over transparent objects (they draw on top), water in the path tracer.

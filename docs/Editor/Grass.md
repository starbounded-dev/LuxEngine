# Blade grass

An early version of the method in Sucker Punch's talk "Procedural Grass in Ghost of Tsushima" (GDC 2021).

## Use it

Tick **Blade Grass** on a Terrain component. Blades grow where the first ground layer is painted, shorter where
it is only partly painted.

## How it works

| Step | Where |
|---|---|
| Pick the 8 m tiles around the camera that the view sees, upload terrain heights | `Core/Source/Lux/Renderer/GrassRenderer.cpp` |
| One compute thread per possible blade (6.25 cm apart): random offset, distance and view culling, height and mask from the terrain, 16 floats per blade | `Editor/Resources/Shaders/GrassGenerate.glsl` |
| One indirect draw per tile into the G-buffer: a cubic Bezier blade of 15 vertices, rounded normals, edge-on widening | `Editor/Resources/Shaders/Grass.glsl` |

One difference from the talk: the compute pass counts blades straight into the draw arguments, with no second pass.

## Not there yet

Grass types, clumping, textures, wind, distance levels and occlusion culling, shadows, pushing and tracks, flowers,
painting tools and C#. Only the first terrain with Blade Grass on is drawn. Screen-space ambient occlusion and
reflections use a depth pyramid without the blades.

## Test field

```
python tests/rendering/make_grass_project.py
python tests/rendering/golden_run.py --label grass --project bin/LuxGrassProject/LuxGrass.luxproj --scenes Grass_Close,Grass_Low,Grass_Bare
```

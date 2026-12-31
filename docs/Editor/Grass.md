# Blade grass

An early version of the method in Sucker Punch's talk "Procedural Grass in Ghost of Tsushima" (GDC 2021).

## Use it

1. Tick **Blade Grass** on a Terrain component. The first ground layer grows the built-in meadow, shorter where it
   is only partly painted.
2. To use another grass, make one in the Content Browser (right click, **Grass Type**) and drop it on a layer's
   **Grass** slot, under Layers. A layer without one grows nothing, except the first. Painted layers mix blade by
   blade where they overlap.

## Distance

Blades reach 72 m. From 20 m and again from 40 m a tile is twice as wide with the same number of blades; the ones
that will be dropped shrink first and the rest widen, and the blades that stay do not move. Beyond the blades the
ground takes each grass type's colour.

## Wind

Add a **Wind** component to any entity (Add Component, **Wind**). Without one the air is still.

| Setting | What it does |
|---|---|
| Direction | Degrees from world +x towards +z, where the wind blows to |
| Speed | Metres per second. 2 is a breeze, 8 flattens the grass |
| Gust Size, Gustiness | How far apart gusts are, and how much they differ from the steady speed |

C# can change these (`WindComponent`) and read the wind anywhere with `WindComponent.Sample(position)`. Shaders
include `Wind.glslh` and call `LuxWindSpeed(worldXZ)`; only grass moves with it today. Waves, clouds, fog and
particles keep their own wind settings.

## Grass types (.lgrass)

A text file; there is no editor for it yet. Lengths in metres, angles in radians, colours linear.

| Value | What it changes |
|---|---|
| `Height`, `HeightRandomness`, `Width` | Blade size |
| `Tilt`, `Bend`, `SideCurve` | How far a blade leans (min, max), how much it curves, sideways curl |
| `ClumpSize`, `ClumpPull`, `ClumpFacing`, `ClumpOutward`, `ClumpHeightRandomness`, `FacingRandomness` | How blades gather in clumps and which way they face |
| `VertexBias` | Above 1 puts more of the 15 vertices near the tip |
| `RootColor`, `TipColor`, `ClumpColor` | Colour from root to tip; some clumps take `ClumpColor` at the tip |
| `VeinStrength`, `Roughness`, `Specular`, `RootOcclusion`, `Translucency` | Shading |

## How it works

| Step | Where |
|---|---|
| Pick the 8 m tiles around the camera that the view sees, upload terrain heights | `Core/Source/Lux/Renderer/GrassRenderer.cpp` |
| One compute thread per possible blade (6.25 cm apart): kind from the painted weights, clump, distance and view culling, height from the terrain, 16 floats per blade | `Editor/Resources/Shaders/GrassGenerate.glsl` |
| One indirect draw per tile into the G-buffer: a cubic Bezier blade of 15 vertices, rounded normals, edge-on widening; far blades take their clump's normal and lose their highlight, so they do not sparkle | `Editor/Resources/Shaders/Grass.glsl` |

One difference from the talk: the compute pass counts blades straight into the draw arguments, with no second pass.

## Shadows

The sun's shadow map never holds the blades. As in the talk, it holds the ground raised to the grass's height,
drawn with half its pixels missing, so it shades by about half: the ground and the foot of the grass darken and the
tips stay lit. A short screen-space trace towards the sun (0.5 m, out to 25 m from the camera) adds the fine detail
on grass and terrain. Both need the sun's **Cast Shadows**.

The raised ground does not sway, so it is kept with the shadows of objects that do not move: it costs nothing while
the view is still, and is drawn again only when a shadow cascade is. It reaches the first two cascades, within about
24 m of the camera. With ray-traced sun shadows the shadow map is not read, and grass has the screen-space trace
alone.

## Not there yet

Painted colour, vein and gloss textures (they are computed from the grass type), a grass type editor, occlusion culling, pushing and tracks, flowers,
painting tools and C#. Only the first terrain with Blade Grass on is drawn. Screen-space ambient occlusion and
reflections use a depth pyramid without the blades.

## Test field

```
python tests/rendering/make_grass_project.py
python tests/rendering/golden_run.py --label grass --project bin/LuxGrassProject/LuxGrass.luxproj --scenes Grass_Close,Grass_Low,Grass_Bare
```

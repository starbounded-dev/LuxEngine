# Blade grass

An early version of the method in Sucker Punch's talk "Procedural Grass in Ghost of Tsushima" (GDC 2021).

## Use it

1. Tick **Blade Grass** on a Terrain component. The first ground layer grows the built-in meadow, shorter where it
   is only partly painted.
2. To use another grass, make one in the Content Browser (right click, **Grass Type**) and drop it on a layer's
   **Grass** slot, under Layers. A layer without one grows nothing, except the first. Painted layers mix blade by
   blade where they overlap.

## Distance

Grass reaches 500 m. Near the camera the tiles are 5 m wide with blades of 15 vertices; from 20 m, 40 m, 80 m and
so on they are twice as wide with the same number of blades, of 7 vertices. The blades a wider tile does not have
shrink away before it begins, the rest widen, and none of them moves. Far blades take the colour and lighting of the
ground beneath them and are never thinner than about a pixel and a half, so the field stays calm in motion.

The ground under blade grass takes the grass's colour at every distance (darker near the camera), so nothing brown
shows between blades or from high above. Patches and dry blades break it up.

**Smoother edges.** Set **MSAA** to 4x in **Scene Renderer** and keep **SMAA** on. On a test meadow at 1080p
(RTX 4070 Ti), 4x cut the pixels that jump from frame to frame to a half or less, for about 0.9 ms. MSAA is off
by default. 8x, where the graphics card has it, helps a little more for about another 0.8 ms; raising Render Scale on top
costs far more and does not reduce the flashing.

**Show Grass Tiles** (Scene Renderer, debug views) colours the blades by their tile's level.

A meadow is not one flat colour: broad patches, tens of metres across, are lusher or drier, and with a Wind
component the gusts show as lighter bands sweeping over it, on the blades and on the ground beyond them.

**Ready-made plants.** `Editor/Samples/GrassPlants` has two grass types to copy into a project as
`Assets/Meshes/Source/Plants`: `MeadowMix.lgrass` (short grass with sorrel and a broad-leaved weed) and
`ForestFloor.lgrass` (ferns). See its `CREDITS.md`.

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

A text file. Its main values are edited under the terrain layer that uses it (**Edit Grass Type**), and saved to the
file as you go; there is no undo for them. Lengths in metres, angles in radians, colours linear.

| Value | What it changes |
|---|---|
| `Height`, `HeightRandomness`, `Width` | Blade size |
| `Tilt`, `Bend`, `SideCurve` | How far a blade leans (min, max), how much it curves, sideways curl |
| `ClumpSize`, `ClumpPull`, `ClumpFacing`, `ClumpOutward`, `ClumpHeightRandomness`, `FacingRandomness` | How blades gather in clumps and which way they face |
| `VertexBias` | Above 1 puts more of the 15 vertices near the tip |
| `RootColor`, `TipColor`, `ClumpColor` | Colour from root to tip; some clumps take `ClumpColor` at the tip |
| `VeinStrength`, `Roughness`, `Specular`, `RootOcclusion`, `Translucency` | Shading |
| `Mesh`, `MeshDensity` | Flowers, plumes or any mesh scattered over the layer, and how many a square metre (up to 8) |

A `Mesh` is a static mesh or an imported model (its path under Assets), modelled upright with its foot at the
origin. It is placed by compute wherever the layer is painted, out to 40 m, turned and sized at random, sways in
the wind and lies down where something pushes. Its materials give it colour and albedo texture (with alpha cut-out);
other material settings are not used. Keep an imported model and its textures under the project's mesh source
folder (`Meshes/Source`): textures elsewhere are loaded upside down for a model's UVs. Within about
24 m it casts a shadow, at rest (the shadow does not sway). Up to 4 submeshes and 8192 instances a layer.

## How it works

| Step | Where |
|---|---|
| Pick the tiles (5 m to 320 m) around the camera that the view sees, upload terrain heights | `Core/Source/Lux/Renderer/GrassRenderer.cpp` |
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

## Pushing and tracks

Characters and moving rigid bodies push the grass aside, and it springs back in about a second. Add a **Grass
Pusher** component to choose the size (**Radius**), how flat it presses (**Strength**, 0 leaves the grass alone)
and whether it **Leaves Tracks**: the grass then stays down, as under wheels or in footprints. It works on any
entity, so a scripted wheel needs no physics body.

Only what is within grass height of the ground counts, so jumps and bridges leave nothing. The tracks last as
long as the scene runs (up to 512 tiles of 8 m; past that, old ones are forgotten) and are not saved. They show
within 64 m of the camera and come back when it returns. In the editor, entities push where they stand.

## Painting and scripts

Grass grows where its terrain layer is painted, so the terrain's **Paint** brush paints it. C# scripts reach
`GrassPusherComponent` (Radius, Strength, LeavesTracks) and `WindComponent`.

## Not there yet

Painted colour, vein and gloss textures (they are computed from the grass type), per-blade occlusion culling (only whole tiles up to 20 m wide behind a hill are skipped),
Only the first terrain with Blade Grass on is drawn. Screen-space ambient occlusion and
reflections use a depth pyramid without the blades.

## Test field

```
python tests/rendering/make_grass_project.py
python tests/rendering/golden_run.py --label grass --project bin/LuxGrassProject/LuxGrass.luxproj --scenes Grass_Close,Grass_Low,Grass_Bare
```

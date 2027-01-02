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
shrink away before it begins, the rest widen, and none of them moves. Far blades keep their root-to-tip colour and
are never thinner than about a pixel and a half, so the field stays a meadow of blades rather than a flat sheet.
The renderer keeps every visible tile of that field, so a wide or downward view does not drop the far grass.

Under blade grass, a painted colour texture contributes 70% of the nearby ground colour before root shading.
From 40 to 160 metres the ground eases toward the grass colour while keeping texture detail. Colour-only grass layers use mirrored tiles with
gently curved boundaries. Layers with a **Surface (RHA)** map mirror the normal directions with the tiles. Normal maps without an RHA map keep their original UVs. See the
[Hillside meadow settings](../../Editor/Samples/GrassGround/Hillside.md) for three example textures.

**Smoother edges.** Set **MSAA** to 4x in **Scene Renderer** and keep **SMAA** on. On a test meadow at 1080p
(RTX 4070 Ti), 4x cut the pixels that jump from frame to frame to a half or less, for about 0.9 ms. MSAA is off
by default. 8x, where the graphics card has it, helps a little more for about another 0.8 ms; raising Render Scale on top
costs far more and does not reduce the flashing.

**Show Grass Tiles** (Scene Renderer, debug views) colours the blades by their tile's level.

A meadow is not one flat colour: broad patches, tens of metres across, are lusher or drier, and with a Wind
component the gusts show as lighter bands sweeping over it, on the blades and on the ground beyond them.

**Ready-made plants.** From Editor/Samples/GrassPlants copy the .lgrass presets and
*_Detail.png files into Assets/Grass. Put the .gltf, .bin, remaining PNGs and CREDITS.md
under Assets/Meshes/Source/Plants. WindMeadow, FineFescue and TallDry together give three
grasses with two flower species, fern and sorrel. MeadowMix and ForestFloor are alternatives.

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
origin. It is placed by compute wherever the layer is painted, out to 96 m, turned and sized at random, sways in
the wind and lies down where something pushes. The renderer uses albedo with alpha cut-out,
the enabled normal map, and roughness multiplied by the green channel of the roughness map.
Keep the model and textures together under Meshes/Source. From 28 to 55 m the renderer gradually
keeps fewer plants and enlarges the survivors. The limit is four submeshes and 8192 instances per layer.

The built-in blade texture carries vein brightness and roughness. VeinStrength adjusts its contrast.
A small share of blades grow taller with a pale seed head. Paint lighter strokes at a path edge to
thin the stand while retaining most of the height of the remaining blades.

## Painting blade textures

A grass type can use one **Blade Detail** texture. Leave it empty to use the engine's shared
64 × 128 vein and roughness texture. Each of the four terrain layers can use a different image.
The texture follows the blade, including the seed head. The blade geometry supplies the outline.

1. Export a 64 × 128 PNG with 8-bit RGBA channels. Fill the entire rectangle. Paint the root at
   the bottom, tip at the top and midrib down the centre. Under Assets/Grass the importer flips
   the image vertically so V=0 samples the bottom. Mesh source folders use a different UV convention.
2. Import under Assets/Grass, choose **Linear** colour space, linear filtering and uncompressed
   data. Leave size uncapped. Supply just the source image. The renderer builds the mip chain.
3. Assign a Grass Type to a painted terrain layer. Expand **Edit Grass Type** and select the
   image under **Blade Detail**. The saved .lgrass key is called BladeDetail, for example
   `BladeDetail: Grass/Meadow_Detail.png`. Reuse that file across colours if the vein pattern matches.

| Channel | Data |
|---|---|
| Red | Vein brightness. 128 is neutral. Near colour multiplier is 1 + VeinStrength × (R/255 − 0.5). |
| Green | Roughness offset. 128 is neutral. Add 0.3 × (G/255 − 0.5) to blade roughness, clamped to 0.16–1. |
| Blue | Unused. Fill with 0. |
| Alpha | Unused. Fill with 255. |

The seven generated mips are 64×128, 32×64, 16×32, 8×16, 4×8, 2×4 and 1×2. The mip count
uses the shorter side. Blade detail fades from 3 to 16 m. Seven terrain levels use 5, 10, 20,
40, 80, 160 and 320 m tiles with 15 vertices per close blade and 7 farther out. They share the art.

### Colour keys

Values below are linear RGB. Built-in colours are inherited wherever a preset omits the key.

| Grass type | RootColor | TipColor | ClumpColor | Plant meshes |
|---|---|---|---|---|
| Built-in | .018 .045 .008 | .21 .33 .05 | .24 .26 .06 | None |
| MeadowMix | .018 .045 .008 | .21 .33 .05 | .22 .27 .05 | Weed and sorrel |
| ForestFloor | .012 .025 .006 | .08 .15 .028 | .12 .09 .03 | Fern and sorrel |
| WindMeadow | .018 .045 .008 | .21 .33 .05 | .24 .26 .06 | Empodium and Gazania |
| FineFescue | .012 .032 .012 | .125 .265 .082 | .18 .285 .07 | Fern and sorrel |
| TallDry and the Dry test preset | .08 .06 .02 | .5 .36 .12 | .62 .48 .2 | None |
| Flowers test preset | .018 .045 .008 | .21 .33 .05 | .24 .26 .06 | Empodium and Gazania |

The dry-blade and dry-tip target is luminance × (1.7, 1.25, .55). Seed heads take tip colour
× (1.6, 1.05, .65). Broad patches vary between (.8, .85, .9) and (1.25, 1.16, .85), with
wind brightness applied afterward. The far ground and debug tile colours are computed.

### Scattered plant art

Keep the glTF, binary and maps together in Assets/Meshes/Source/Plants. Model the foot at the origin.
Use a complete upright silhouette per cutout material. Camera-facing cards sample its full UV square.
An atlas of separate leaves will show the entire atlas. Meshes with a missing albedo or a flat
horizontal part keep their mesh geometry. The renderer switches individual plants between 30 and
40 m using a stable placement hash, with identical card corners and sway in depth and shadows.

Recommended sizes are 1024² (11 mips) or 512² (10 mips), down to 1². Export mip zero as PNG.
Use sRGB RGBA8 for albedo, with coverage in alpha (cutoff .5) and colour bled into transparent
pixels. Use linear tangent-space RGB8 or RGBA8 normals, flat (128,128,255), and enable the normal map.
Use a linear RGB8 or RGBA8 roughness map with roughness in green. White preserves the material
roughness. Cards share these maps. No separate shadow or distance texture is required.

## How it works

| Step | Where |
|---|---|
| Pick the tiles (5 m to 320 m) around the camera that the view sees, upload terrain heights | `Core/Source/Lux/Renderer/GrassRenderer.cpp` |
| One compute thread per possible blade (6.25 cm apart): kind from the painted weights, clump, distance and view culling, height from the terrain, 16 floats per blade | `Editor/Resources/Shaders/GrassGenerate.glsl` |
| One indirect draw per tile into the G-buffer: a cubic Bezier blade of 15 vertices, rounded normals, edge-on widening; far blades take their clump's normal and lose their highlight, so they do not sparkle | `Editor/Resources/Shaders/Grass.glsl` |

One difference from the talk: the compute pass counts blades straight into the draw arguments, with no second pass.

## Shadows

Enable **Cast Shadows** on the sun. In the first two raster cascades, individual blade shadows fade between 10 and 22 m. Those blade shadows use the same widened silhouette as the visible blades. Canopy shadows fade between 18 and 40 terrain metres. Plants use the same sway for their visible and shadow geometry.
Beyond 48 m, off-camera plants can be culled. A dithered canopy also shades the ground
around the camera. Ray tracing traces the nearest blade cards around the camera and the nearest scattered plant meshes, so a path-traced or ray-traced view shows the grass. The cascades still draw blade and canopy shadows for transmission, and the screen-space contact trace remains, reaching 48 m.
Clump centres receive extra ambient occlusion near the roots.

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

Grass on arbitrary meshes is not supported.
The renderer checks individual distant blades against a terrain cross-section. It cannot skip
blades hidden by arbitrary meshes.
Only the first terrain with Blade Grass on is drawn. Screen-space ambient occlusion and
reflections use the depth pyramid built after the blades and plants. Ray tracing traces the
nearest simplified blade cards and the nearest plant meshes. Blade and canopy shadows still draw into the sun cascades for transmission.

## Test field

```
python tests/rendering/make_grass_project.py
python tests/rendering/golden_run.py --label grass --project bin/LuxGrassProject/LuxGrass.luxproj --scenes Grass_Close,Grass_Low,Grass_Bare
```

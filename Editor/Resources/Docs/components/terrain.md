# Terrain

A landscape you sculpt and paint in the Scene View. Create one from **Terrain** in the Scene Hierarchy's create menu, or add the **Terrain** component to an entity and press **New Terrain**. You can also make the asset in the Content Browser. A new terrain is flat, 1024 m across with one height sample per metre, and reaches 150 m up and 50 m down.

## Sculpt and paint

Pick **Sculpt Terrain** (T) or **Paint Terrain** (Y) on the Scene View's tool shelf, or press **Sculpt** / **Paint** in the terrain's Properties, then drag with the left mouse button. The mode, radius and strength sit beside the shelf; `[` `]` size the brush. A scene with one terrain selects it for you. While a terrain is selected with a brush, clicking does not select other objects.

| Mode | Does |
|---|---|
| **Raise**, **Lower** | Pushes the ground up or down. Hold **Shift** to swap them. |
| **Smooth** | Evens out bumps. |
| **Flatten** | Levels toward the height where the drag started. |
| **Paint** | Paints the chosen ground layer. |

**Radius** and **Strength** set the size and speed. **Ctrl+Z** undoes a whole drag.

## Layers

A terrain has four ground layers: grass, rock, dirt and snow colours to start with. Each has an **Albedo** and **Normal** texture, a **Tint** that multiplies the albedo, **Roughness**, and **Tile Size** (how many metres one repeat of the texture covers).

**Surface (RHA)** accepts a linear RGB texture. Red multiplies the **Roughness** slider, so set it to 1 to use the authored values. Green is height: where paint overlaps, the higher material covers the lower one instead of fading through it. Blue controls ambient occlusion, with white fully open. Use a separate tangent-space **Normal** map. For RGB or RGBA PNG surface maps the editor also filters the height channel into a 32 by 32 grid. This moves nearby terrain vertices up or down by at most 2.5 cm. The relief fades between 4 and 18 metres from the camera. Layers without a height map still blend by paint. A scanned layer whose albedo alpha holds height uses that height the same way. Texture tiles mix a second, world-locked scale so the ground does not read as one repeating stamp. Physics and brush picking keep the sculpted height field. Saving a terrain with surface maps requires a version 3 terrain reader.

## Blade grass

Tick **Blade Grass** in the Inspector to grow grass blades wherever the first ground layer is painted. Paint another layer to clear a path. Each layer under **Layers** can take its own grass type (Content Browser, **Grass Type**); layers mix where their paint overlaps. A **Wind** component makes it sway, with gusts that travel across the field. Blades reach 500 m. Lighter paint thins path edges. The built-in blade texture adds veins and roughness, with occasional taller seed heads. Clumps darken near the roots. Scattered meshes reach 64 m, with fewer, larger plants at distance. They use albedo, normal and roughness maps. Enable **Cast Shadows** on the sun for moving plant shadows and individual shadows on nearby grass in the first two raster cascades. Characters and moving bodies push it aside and it springs back.

## Grass Pusher

Sets how an entity pushes blade grass: **Radius** in metres, **Strength** (0 leaves the grass alone), and **Leaves Tracks**, which keeps the grass down, as under a wheel. Works on any entity, with or without physics. Tracks are not saved.

## Saving, physics and export

The sculpted terrain is saved in its `.lterrain` file when you save the scene. In Play and in exported games it is a static collider. Exporting includes the terrain and its textures.

## Generated worlds

A whole 10 km world from one number: mountains, lakes, rivers, forests, roads and caves. The same seed gives the same world.

**In the editor:** leave the **Terrain** field empty, set a **Seed** under **Generated World** and press **Generate World**. It takes about 20 seconds, and you can keep working meanwhile. Saving the scene keeps the seed and the recipe, and opening it builds the world again in the background: the ground appears after about 15 seconds, and Play waits for it. Sculpting and painting on a generated world are saved with the scene, and stay in the same places when you generate another seed.

Under **Seed** you can also shape the world:
- **Age**: young worlds have high sharp peaks and steep faces, old ones are worn down to gentle hills. Press **Generate World** to see the change.
- **Keep mountains** / **Keep low land**: keep that part of the current world while another seed changes the rest.
- **Sea**: one side of the world is a coast with beaches.
- **Real mountains**: the ground is pieced together from measured US mountain ranges (USGS 3DEP, public domain), chosen and joined by the seed. **Age** and the two keep options do not apply. It needs the source files under `Resources/Terrain/Exemplars`, written by `python tests/worldgen/fetch_real_terrain.py`; without them the noise generator is used.
- Near the camera, cliffs of a generated world get real depth from the rock scan `cliff_h.jpg` in the project's `World` folder. It is drawn only: collision stays on the smooth ground, up to 3 m away from what you see.
- **Height map**: a 16-bit grey PNG under Assets gives the shape of the ground; **White is** sets how high white stands. Erosion, water and roads are still made on it.
- **Find Seed**: looks for a seed with a lake under a mountain, a big lake, many lakes or a very high summit.
- **Why is this here?**: tick it and click the ground to read what made that spot.

**In a game:**

```csharp
TerrainComponent ground = GetComponent<TerrainComponent>();
// In OnUpdate, until it is true: the world is made in the background, in about ten seconds.
if (ground.Prepare(4217))
    ground.Generate(4217);
```

`Generate` on its own also works and freezes the game while it makes the world. After it, the ground and forest around the viewer appear at once and the rest fills in over the next seconds.

The biggest lakes and rivers are dug for water: add a `WaterComponent` where `TryGetLake` says, and a river one through the points of `TryGetRiverPoint`. `TryGetRoadPoint`, `TryGetCave` and `GetHeight` find places to stand. `AddTrack` and `CutTree` change the world; keep those in a `SaveGame` and apply them again after generating. The **Wilds** sample does all of this.

Rivers wander through valleys with flood plains and gravel banks. Lakes have shallow edges and low shores where the hills allow it. Some have islands or swampy shores, rivers leave sandbars where they enter them, and in places a river runs through a gorge. Some ranges are sharp, some old and rounded, some flat-topped. Snow is blown off the faces the wind hits and drifts behind ridges. A few rock towers stand near the roads, landslides leave broken rock under the steepest faces, and foot trails lead from the roads to the lakes. The longer caves open into a chamber where a stream pools. Ground beside water is wet and dark, and wide rivers run muddy. Some towers have a natural arch beside them, roads cross water on bridges and run through hills in tunnels (you can walk on both; bridge rails have no collision).

Past the edge of a generated world, hills and far mountains are drawn so the land does not stop; they are scenery, with nothing to walk on. Roads stay well inside the edge.

Far ground and far forest are drawn with coarser meshes, and ones left well behind are freed. Rock on steep ground is textured from the sides so it does not stretch, and broad colour patches and cliff bands break up the ground.

A project can give generated worlds its own scanned pictures in `Assets/World`: ground, rock, forest floor, snow, road, bark, branches, leaves, grass and fern. Without them the plants and ground are painted by the engine. A runtime export carries the folder. For the **Wilds** sample, `python tools/samples/fetch_wilds_assets.py` downloads and prepares them (CC0, needs Pillow and numpy).

## Ground Depth

On a generated world, **Ground Depth** gives clods and hollows within 40 m real parallax and shading. It reads a height picture next to each scanned layer (`Assets/World/ground_h.jpg`, `cliff_h.jpg`, `floor_h.jpg`, `snow_h.jpg`); without one the layer stays flat. Near the camera the drawn mesh also takes centimetre-scale shape from `ground_h.jpg` when that file is present, or from a world-locked noise field when it is not. `tools/samples/fetch_wilds_assets.py` writes the height pictures. Turn Ground Depth off in the Terrain component.

## Terrain recipes

A recipe reshapes generated worlds with noise and math nodes, before erosion weathers the result. Create a **Terrain Recipe** in the Content Browser, double-click it to edit, and put it in the Terrain component's **Recipe** field. The editor and the game both use it.

A new recipe passes the generator's **Height** straight to **Output**, which changes nothing. Try **Height** and a **Perlin** times a **Number** into **Add**, or **Height** through **Terrace**.

## Not there yet

Climates other than temperate mountain forest, digging, unloading distant ground, worlds past 10 km, sculpting that moves roads or trees, and layer blending in the path tracer and forward-lit views. In an exported game the scanned ground textures a script sets by path are not included.


## Custom blades and scattered plants

Select a grass type on the layer and open **Edit Grass Type**. Set **Blade Detail** to a linear
64 × 128 RGBA8 PNG under Assets/Grass. Paint the root at the bottom and the tip at the top.
Red brightens veins and green raises roughness, both neutral at 128. Leave blue at 0 and alpha
at 255. The editor generates the mips. Clear the field to use built-in detail. Set the root,
tip and clump colours separately. The terrain has four grass slots. An unassigned first layer
grows the default meadow and other unassigned layers stay bare.

Meshes with upright textured parts switch to camera-facing cards between 30 and 40 m.
Use a whole plant cutout per material. The cards use the same maps and sway as the meshes.
Screen-space AO and reflections include the visible grass and plants.

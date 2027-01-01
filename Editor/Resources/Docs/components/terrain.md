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

**Surface (RHA)** accepts a linear RGB texture. Red multiplies the **Roughness** slider, so set it to 1 to use the authored values. Green adds shallow relief and gives high areas more weight where paint overlaps. Blue controls ambient occlusion, with white fully open. Use a separate tangent-space **Normal** map. For RGB or RGBA PNG surface maps the editor also filters the height channel into a 32 by 32 grid. This moves nearby terrain vertices up or down by at most 2.5 cm. The relief fades between 2 and 8 metres from the camera. Physics and brush picking keep the sculpted height field. Saving a terrain with surface maps requires a version 3 terrain reader.

## Blade grass

Tick **Blade Grass** in the Inspector to grow grass blades wherever the first ground layer is painted. Paint another layer to clear a path. Each layer under **Layers** can take its own grass type (Content Browser, **Grass Type**); layers mix where their paint overlaps. A **Wind** component makes it sway, with gusts that travel across the field. Blades reach 500 m. Lighter paint thins path edges. The built-in blade texture adds veins and roughness, with occasional taller seed heads. Clumps darken near the roots. Scattered meshes reach 64 m, with fewer, larger plants at distance. They use albedo, normal and roughness maps. Enable **Cast Shadows** on the sun for moving plant shadows and individual shadows on nearby grass in the first two raster cascades. Characters and moving bodies push it aside and it springs back.

## Grass Pusher

Sets how an entity pushes blade grass: **Radius** in metres, **Strength** (0 leaves the grass alone), and **Leaves Tracks**, which keeps the grass down, as under a wheel. Works on any entity, with or without physics. Tracks are not saved.

## Saving, physics and export

The sculpted terrain is saved in its `.lterrain` file when you save the scene. In Play and in exported games it is a static collider. Exporting includes the terrain and its textures.

## Not there yet

Procedural generation, erosion, foliage, holes, streaming, very large worlds, editing from C#, and layer blending in the path tracer and forward-lit views.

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

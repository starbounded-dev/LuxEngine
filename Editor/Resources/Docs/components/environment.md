# Environment panel

**View > Environment.** Sky, weather, water and grass in one place. A row turns an effect on and creates what it
needs; a second use reuses it. The same tools are under **Create Environment** in the Scene Hierarchy's create menu
(new things go at the origin there, and where the camera looks from the panel).

## Weather

**Clear, Misty, Rainbow, Night, Storm** set the sun, sky, clouds and fog; Storm adds rain and lightning, Night adds
the moon and stars. They overwrite those settings; Undo brings them back.

## Rows

Clouds, Cloud Cover, Fog, Ground Mist, Stars, Moon Size, Rain, Lightning, Water (a pond) and Local Mist. Each
effect's full settings stay where they were: Properties for entities, the Clouds panel (F6), the Scene Renderer.
Rain is a particle system with **Follow Camera** on, so it stays around the player.

## Paint

Pick **Grass and Meshes** (G), **River** (V) or **Mist** (M) on the Scene View's tool shelf and drag. The settings sit
beside the shelf, and `[` `]` size the brush. Alt still orbits. It paints on terrain, else on the level plane at
height zero.

| Brush | Drag or click |
|---|---|
| Grass & Meshes | Fills the circle to **Density** copies per square metre. Shift erases. **Mesh** empty means grass; set it to paint trees or rocks, sized by Min and Max Size under **Advanced** |
| River | Each click adds a point; the river flows towards the last one. **New River** starts another |
| Mist | Each click places a mist patch |

Painted copies go under the **Painted Grass** and **Painted Meshes** folders.

## Grass scatter

**Scatter Grass** fills a circle around the point the camera looks at and replaces the **Grass** folder.

Every tuft or mesh copy is an entity; the tools stop at 8000.

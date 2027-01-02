# Tree

Add a **Tree** component to an entity to grow a tree on it. The tree is built from a few geometric rules and a
seed, so no model is needed. Every tree you add is its own: no two have the same height, branches or leaves. The entity's position, rotation and scale place it.

## Settings

| Setting | What it does |
|---|---|
| Species | Quaking Aspen, Black Tupelo, Weeping Willow, California Oak or Spruce |
| Seed | 0: this entity's own tree. Another number: that shape again wherever you use it |
| Age | 0 a sapling, 0.5 grown, 1 old: taller, thicker and more crooked |
| Condition | Living, Dead (bare standing wood) or Fallen (a log on the ground) |
| Quality | Below 1, fewer and larger leaves: cheaper, for background trees |
| Bark Material, Leaf Material | Your own materials. Empty uses the engine's. A leaf material should be a cutout |
| Visible | Hides the tree |

Trees switch directly between detail levels. With **Wind** in the scene, nearby living trees sway and cast
moving directional and spot shadows. The crown's shading turns with the bend. Distant trees and ray-traced
reflections stay still.

## Custom species and forests

Choose a species, adjust **Crown width**, **Trunk width** and **Leaf density**, then save the entity as a prefab.
Leave Seed at zero for different individuals. **Compete for light** shortens branches facing nearby living trees.
For a fixed specimen, choose a nonzero seed and disable competition.

Large woods reuse meshes within a memory budget. Automatic trees vary in proportions, lean and rotation.

## Collision

Click **Add trunk collision** for standing trees. This keeps an existing capsule or rigid body. Check the fit
under **Capsule Collider** after editing the tree. For a fallen log, add and orient a collider manually.

## From C#

`Entity.GetComponent<TreeComponent>()` has `Species`, `Seed`, `Quality` and `Visible`. Changing the seed or
species grows the new tree on the next frame.

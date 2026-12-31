# Tree

Add a **Tree** component to an entity to grow a tree on it. The tree is built from a few geometric rules and a
seed, so no model is needed: the same species and seed always give the same tree, and every seed is a different
one. The entity's position, rotation and scale place it.

## Settings

| Setting | What it does |
|---|---|
| Species | Quaking Aspen, Black Tupelo, Weeping Willow, California Oak or Spruce |
| Seed | Which tree of the species |
| Age | 0 a sapling, 0.5 grown, 1 old: taller, thicker and more crooked |
| Condition | Living, Dead (bare standing wood) or Fallen (a log on the ground) |
| Quality | Below 1, fewer and larger leaves: cheaper, for background trees |
| Bark Material, Leaf Material | Your own materials. Empty uses the engine's. A leaf material should be a cutout |
| Visible | Hides the tree |

Far trees switch to coarser levels by themselves. Add a **Wind** component to the scene and the trees sway in it.

## Forests

Each different species, seed and quality is a mesh of its own, kept in memory and in ray-traced scenes. For a
forest, use a handful of seeds per species and vary rotation and scale: trees with the same seed share one mesh.

## From C#

`Entity.GetComponent<TreeComponent>()` has `Species`, `Seed`, `Quality` and `Visible`. Changing the seed or
species grows the new tree on the next frame.

## Not there yet

Trees have no collider of their own (add a capsule for the trunk) and no flat stand-in for very long
distances. Their shadows and ray-traced reflections do not sway.

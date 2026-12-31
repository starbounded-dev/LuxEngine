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

Far trees switch to coarser levels by themselves. Add a **Wind** component to the scene and the trees sway in it.

## Forests

A tree of its own takes graphics memory. About 100 different shapes are kept; in a bigger wood the other trees
reuse one of their species, turned and sized differently. Lower Quality to fit more.

## From C#

`Entity.GetComponent<TreeComponent>()` has `Species`, `Seed`, `Quality` and `Visible`. Changing the seed or
species grows the new tree on the next frame.

## Not there yet

Trees have no collider of their own (add a capsule for the trunk) and no flat stand-in for very long
distances. Their shadows and ray-traced reflections do not sway.

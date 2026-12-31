# Trees

Procedural trees after Weber and Penn, *Creation and Rendering of Realistic Trees* (SIGGRAPH 1995). The user
guide is the in-editor manual page (`Editor/Resources/Docs/components/tree.md`).

## Parts

| Where | What |
|---|---|
| `Core/Source/Lux/Tree/TreeGenerator` | The paper's model: curved stems, splits, children, pruning envelope, vertical attraction, leaf orientation. No engine types beyond glm |
| `Core/Source/Lux/Tree/TreeMeshes` | Builds the `StaticMesh`: bark and leaf submeshes, four levels of detail, materials, a cache |
| `TreeComponent` | Species, seed, quality, two materials. `Scene::SyncRenderScene` submits it as a static mesh |
| `Editor/Resources/Trees` | ambientCG bark and leaves (CC0, `CREDITS.md`), rebuilt by `tools/samples/fetch_tree_textures.py` |

## How it differs from the paper

- Y up on output; the paper is Z up.
- The willow and black tupelo stop at three stem levels and the oak has fewer twigs, for real time. Each
  "leaf" is a card holding a forked twig of many small leaves (the spruce: sprays of needles), four variants
  painted from one photographed leaf in the species' colour (`TreeMeshes.cpp`, `Foliages`).
- A stem that forks shares its children and leaves between the halves at every fork.
- Levels of detail are whole regenerated meshes (fewer, larger leaves and fewer tubes) with the same shape, not
  the paper's section 5 masses of lines and points.
- Not done: helical stems (negative CurveV), fanned leaves (negative Leaves, palms).
- Wind sway is not section 4.7's stem deflection: the vertex shaders (`Sway.glslh`) lean the whole tree and
  flutter its tips with the scene's wind. Shadows, ray tracing and motion vectors use the resting mesh.
- The spruce is ours; the other four are the paper's appendix.

## Levels of detail

`MeshSource` has a constructor taking authored levels, because mesh simplification strips leaf cards. A level is
chosen by distance in bounding-sphere radii (3.5, 9, 22). Meshlets are built for every level; with "Mesh Shaders" on,
forests of thin leaf cards draw slower than on the vertex path, which is the default. Leaf textures carry
their own mip chain that keeps the share of pixels passing the alpha test.

Near a switch distance the two levels are dithered into each other ("LOD Crossfade" in the renderer settings, for
every GPU-culled mesh).

## Swaying shadows: not done

Shadows are cast from the resting mesh. Redrawing every tree's shadow each frame added 14 ms to a 266-tree wood
(4070 Ti, 720p), so only trees near the camera could sway. That needs:

- a per-tree option (off by default) and a GPUScene instance flag for it;
- `LuxSway` in the directional and spot shadow shaders (plain, masked, meshlet) and `RendererData` bound to each
  of their passes;
- the near flagged trees classed as moving shadow casters in `SceneRenderer`, from a camera position snapped to
  a grid of a few metres;
- the kept GPU cull groups rebuilt when that class changes (they are not revisited when only the camera moves),
  and the static shadow cache redrawn with them.

The last two touch the shadow cache that the grass shadows also use.

## Age and dead wood

`GetTreeParameters(species, age, condition)` changes the preset before the tree is grown, so each combination is its
own mesh. Dead and fallen trees have no leaves and do not sway.

## No two alike

`TreeComponent::Seed` 0, the default, gives each entity its own seed from its UUID, so placing, duplicating or
spawning a tree always makes a new individual that keeps its shape across saves. `VaryTreeParameters` draws height,
girth, crown base and width, branch counts, lengths and angles, lean and leafage from the seed, one of six leaf tints
goes with it, and an automatic tree also gets its own turn and a slightly different size. A non-zero seed pins one
shape, for an artist who wants that tree again.

A tree of its own costs 8 to 23 MB of geometry (held on the CPU and the GPU). `TreeMeshes` grows missing ones in
parallel and keeps different shapes up to 768 MB, about 100 trees; past that a tree borrows a shape of its kind
(species, age, condition), still with its own turn and size, and the log says so. Shapes unused for a while are freed.

## Testing

```
python tests/tree/run_tree_checks.py Release
python tests/rendering/make_tree_project.py
python tests/rendering/golden_run.py --label trees --project bin/LuxTreeProject/LuxTree.luxproj --scenes Tree_Species,Tree_Close,Tree_Wood
```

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
- The wind shader bends the trunk, moves lateral branches and flutters the leaf submesh. Directional and spot
  shadow maps follow the same motion. Ray tracing and motion vectors still use the resting mesh.
- The spruce is ours; the other four are the paper's appendix.

## Levels of detail

`MeshSource` has a constructor taking authored levels, because mesh simplification strips leaf cards. A level is
chosen by distance in bounding-sphere radii (5, 14, 34). Meshlets are built for every level; with "Mesh Shaders" on,
forests of thin leaf cards draw slower than on the vertex path, which is the default. Leaf textures carry
their own mip chain that keeps the share of pixels passing the alpha test.

With LOD Crossfade on, tree levels dither between each other over the last tenth of each switch distance,
including in the depth prepass. Shadows still pick one level. The leaf atlas stores its sRGB mip chain
directly. Each sprig keeps its own coverage after bilinear filtering. The smallest level retains 32 texels per
cell axis so thin willow strands remain distinct. Check rendered coverage as well as triangle area.

## Wind and neighbours

A living tree within 18 metres of the view position rounded to a four-metre grid moves with scene wind.
Generated-world trees, ferns, bushes, weeds and grass tufts use the same range. Generated-world
tree crowns also take the tree underside roughness. They have no baked crown light. Only moving plants
bypass the static shadow cache.
Near the boundary a plant can start or stop moving abruptly. The 266-tree wood needs a GPU timing
check when tuning this range.

**Compete for light** lets nearby living trees shorten and suppress primary branches facing them.
A spatial grid limits the search to 12 metres. Turn this off for specimens that must keep an exact shape.
Use **Crown width**, **Trunk width** and **Leaf density** to customize a species and save its entity as a prefab.
**Add trunk collision** adds a capsule for a standing tree and a static rigid body if needed. Adjust the capsule
after changing growth parameters. Use a manually oriented collider for fallen wood.

## Research adaptations

- [Cook et al.](https://graphics.pixar.com/library/StochasticPruning/paper.pdf) inspired seeded thinning with
  area compensation. Willow strands grow in width only.
- [Pałubicki et al.](https://algorithmicbotany.org/papers/selforg.sig2009.html) inspired competition for space.
  Eight directional sectors approximate exposure without simulating years of growth.
- [Habel et al.](https://repositum.tuwien.at/bitstream/20.500.12708/14697/2/Habel%20Ralf%20-%202009%20-%20Real-time%20rendering%20and%20animation%20of%20vegetation.pdf#page=51)
  motivated spatially varying transmission. A synthetic vein and thickness map modulates direct transmission,
  and the underside has a rougher finish.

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
parallel and keeps different shapes up to 768 MB, a count that varies with species and quality; past that a tree borrows a shape of its kind
(species, age, condition), still with its own turn, width, depth and lean, and the log says so. Shapes unused for a while are freed.

## Testing

```
python tests/tree/run_tree_checks.py Release
python tests/rendering/make_tree_project.py
python tests/rendering/golden_run.py --label willow --project bin/LuxTreeProject/LuxTree.luxproj --frame 30 --perf-frames 0 --scenes Range25,Range40,Range55,Range75,Range100,Range130,Range170
python tests/rendering/check_willow_coverage.py bin/golden/willow
python tests/rendering/golden_run.py --label trees --project bin/LuxTreeProject/LuxTree.luxproj --scenes Tree_Species,Tree_Close,Tree_Wood
```

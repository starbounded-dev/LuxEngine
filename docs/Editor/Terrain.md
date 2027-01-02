# Terrain

The Terrain component's in-editor manual page (`Editor/Resources/Docs/components/terrain.md`) covers sculpting, painting, generated worlds and terrain recipes. This page says where the code is.

| Piece | Where |
|---|---|
| Heights, layers, brushes, file format | `Core/Source/Lux/Terrain/Terrain.cpp` |
| World generation (heights, lakes, roads, caves) | `WorldMap.cpp`, `WorldRoads.cpp`, `WorldCaves.cpp` |
| Recipe node graph (`.ltrecipe`) | `TerrainRecipe.cpp`; editor `Editor/Source/Panels/NodeCanvas/TerrainRecipeDocument.cpp` |
| Chunk meshes, roads, caves, plants, far forest | `TerrainRender.cpp`, `TerrainPlants.cpp`, `TerrainFoliage.cpp` |
| Drawn ground height, including near relief | `Terrain::GetDrawnHeight` in `TerrainRender.cpp`. `GetHeight` stays on the sculpted field. Blade grass still samples the heightfield until its placement reads `GetDrawnHeight`. |
| Inspector section "Generated World" | `Core/Source/Lux/Editor/SceneHierarchyPanel.cpp` |
| C# API | `ScriptCore/Source/Lux/Scene/Components.cs`, `TerrainComponent` |

Checks: `python tests/terrain/run_terrain_checks.py Release`, and `python tests/worldgen/run_world_preview.py <seed>` for a top-down picture of a seed.

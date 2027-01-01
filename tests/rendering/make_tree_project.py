#!/usr/bin/env python3
"""Write a test project for procedural trees: each species side by side, one close up and a wood seen far off.

    python tests/rendering/make_tree_project.py
    python tests/rendering/golden_run.py --label trees --project bin/LuxTreeProject/LuxTree.luxproj \\
        --scenes Tree_Species,Tree_Close,Tree_Wood,Tree_Far
"""
import math
import random
import re
import shutil

from make_grass_project import height, write_terrain
from make_look_project import ROOT, SAMPLE, Scene

SPECIES = ["QuakingAspen", "BlackTupelo", "WeepingWillow", "CaliforniaOak", "Spruce"]


def tree(scene, species, seed, x, z, scale=1.0, age=0.5, condition=0):
    scene.add(f"{SPECIES[species]} {seed}", (x, height(x, z) - 0.15, z), (0, (seed * 2.399 + x) % (2 * math.pi), 0), (scale, scale, scale), f"""    TreeComponent:
      Species: {species}
      Seed: {seed}
      Quality: 1
      Age: {age}
      Condition: {condition}
      Visible: true
""")


def write_scene(scenes, name, camera, pitch, place, sun=125, elevation=34, sweep=False):
    scene = Scene(name)
    scene.sun(elevation, sun)
    scene.sky()
    scene.add("Terrain", body="""    TerrainComponent:
      Terrain: Terrain/Field.lterrain
      BladeGrass: true
""")
    scene.add("Wind", body=f"""    WindComponent:
      Direction: 35
      Speed: {0 if sweep else 6}
""")
    place(scene)
    eye = camera[1] if sweep else camera[1] + height(camera[0], min(camera[2], 127.0))
    scene.camera((camera[0], eye, camera[2]), (pitch, 0, 0))
    scene.write(scenes)


def species_row(scene):
    for i in range(len(SPECIES)):
        tree(scene, i, 3 + i, (i - 2) * 13.0, 0.0)


def one(species, seed=7):
    return lambda scene: tree(scene, species, seed, 0.0, 0.0)


def meadow(scene):
    """Side-lit oak clear of the path, then broken groups across the next two LOD distances."""
    tree(scene, 3, 7, -16.0, 0.0)
    for seed, x, z in [(2, -58, -39), (11, -45, -55), (4, 14, -44), (18, 21, -52),
                       (12, 34, -65), (6, -33, -96), (9, -11, -110), (15, 52, -112)]:
        tree(scene, 3, seed, x, z)


def wood(scene):
    """A mixed wood of different seeds, mostly spruce and aspen."""
    rng = random.Random(1)
    for row in range(14):
        for column in range(-9, 10):
            species = rng.choices(range(5), weights=[30, 8, 3, 9, 50])[0]
            # A few seeds each: trees of one seed share their mesh.
            tree(scene, species, 0 * rng.randrange(1, 5), column * 8.0 + rng.uniform(-3, 3), -row * 8.0 + rng.uniform(-3, 3),
                 rng.uniform(0.7, 1.15))


def forest(scene):
    """A few thousand trees to time: 56 x 56, a few seeds of each species."""
    rng = random.Random(2)
    for row in range(56):
        for column in range(-28, 28):
            species = rng.choices(range(5), weights=[30, 8, 3, 9, 50])[0]
            tree(scene, species, 0 * rng.randrange(1, 5), column * 4.4 + rng.uniform(-1.5, 1.5), 122 - row * 4.4 + rng.uniform(-1.5, 1.5),
                 rng.uniform(0.6, 1.0))


def ages(scene):
    """A sapling, a grown tree, an old one, a dead one and a fallen one, of one species."""
    for i, (age, condition) in enumerate([(0.0, 0), (0.5, 0), (1.0, 0), (0.6, 1), (0.6, 2)]):
        tree(scene, 3, 5, (i - 2) * 11.0, 0.0, age=age, condition=condition)


def mixed(scene):
    """A wood with every age and some dead wood, several seeds each."""
    rng = random.Random(4)
    for row in range(9):
        for column in range(-7, 8):
            species = rng.choices(range(5), weights=[30, 8, 3, 9, 50])[0]
            condition = rng.choices(range(3), weights=[88, 7, 5])[0]
            tree(scene, species, 0 * rng.randrange(1, 7), column * 8.0 + rng.uniform(-3, 3), -row * 8.0 + rng.uniform(-3, 3),
                 rng.uniform(0.8, 1.15), age=rng.choice([0.0, 0.25, 0.5, 0.5, 0.5, 1.0]), condition=condition)


def main():
    output = ROOT / "bin/LuxTreeProject"
    assets = output / "Assets"
    scenes = assets / "Scenes"
    for folder in (scenes, assets / "Terrain"):
        folder.mkdir(parents=True, exist_ok=True)
    write_terrain(assets / "Terrain/Field.lterrain")
    shutil.copytree(ROOT / "Editor/Samples/GrassGround", assets / "Terrain/Ground", dirs_exist_ok=True)
    shutil.copytree(SAMPLE / "Assets/Meshes/Source/Default", assets / "Meshes/Source/Default", dirs_exist_ok=True)
    project = (SAMPLE / "LuxSample.luxproj").read_text(encoding="utf-8")
    project = re.sub(r"(?m)^  Name: .*$", "  Name: LuxTree", project)
    project = re.sub(r"(?m)^  StartScene: .*$", "  StartScene: Scenes/Tree_Species.luxscene", project)
    project = re.sub(r"(?m)^  ScriptModulePath: .*\n", "", project)
    project = re.sub(r"(DOF:\n\s+Enabled: )true", r"\1false", project)
    (output / "LuxTree.luxproj").write_text(project, encoding="utf-8", newline="\n")

    write_scene(scenes, "Tree_Species", (0, 8, 40), 0.02, species_row)
    # Fixed eye height and still air isolate distance from changes in terrain and wind.
    for distance in (25, 40, 55, 75, 100, 130, 170):
        write_scene(scenes, f"Range{distance}", (0, 7.73065, distance), 0, species_row, sweep=True)
    write_scene(scenes, "Tree_Close", (0, 4.5, 11), 0.12, one(0))
    write_scene(scenes, "Tree_Bark", (0, 1.7, 1.8), 0.05, one(0))
    write_scene(scenes, "Tree_Oak", (0, 5, 17), 0.02, one(3))
    write_scene(scenes, "Tree_Oak_Front", (0, 5, 17), 0.02, one(3), sun=-30)
    write_scene(scenes, "Tree_Leaves", (0, 3.5, 7.5), 0.1, one(3), sun=-30)
    write_scene(scenes, "Tree_Meadow", (-16, 1.6, 14), 0.19, meadow, sun=-65, elevation=29)
    write_scene(scenes, "Tree_Meadow_Far", (-16, 10, 54), -0.12, meadow, sun=-65, elevation=29)
    write_scene(scenes, "Tree_Willow", (0, 7, 24), 0.02, one(2))
    write_scene(scenes, "Tree_Spruce", (0, 6, 20), 0.04, one(4))
    write_scene(scenes, "Tree_Wood", (0, 9, 30), -0.08, wood)
    write_scene(scenes, "Tree_Far", (0, 45, 230), -0.17, wood)
    write_scene(scenes, "Tree_None", (0, 9, 30), -0.08, lambda scene: None) # Tree_Wood without its trees
    write_scene(scenes, "Tree_Forest", (0, 22, 128), -0.14, forest)
    write_scene(scenes, "Tree_Ages", (0, 8, 34), -0.05, ages, sun=-30)
    write_scene(scenes, "Tree_Mixed", (0, 16, 34), -0.2, mixed)
    # One species a scene, near and at middle distance, at noon and with a low evening sun; and all of them far off.
    for light, (elevation, yaw) in {"noon": (60, -30), "gold": (9, -55)}.items():
        for i, height_m in enumerate([14, 24, 13, 9.4, 13]):
            for place, distance in (("near", 0.6), ("mid", 2.2), ("far", 7.0)):
                away = max(height_m * distance, 7.0)
                eye = 2.0 if place == "near" else height_m * 0.45
                pitch = math.atan2(height_m * 0.55 - eye, away)
                write_scene(scenes, f"Look_{SPECIES[i]}_{place}_{light}", (0, eye, away), pitch, one(i), sun=yaw, elevation=elevation)
        write_scene(scenes, f"Look_All_far_{light}", (0, 14, 115), -0.07, species_row, sun=yaw, elevation=elevation)
    # Six individuals of each species side by side, each with its entity's own seed.
    for i, height_m in enumerate([14, 24, 13, 9.4, 13]):
        def row(scene, i=i, height_m=height_m):
            for k in range(6):
                tree(scene, i, 0, (k - 2.5) * height_m * 0.75, (k % 2) * -2.0)
        away = height_m * 3.3
        write_scene(scenes, f"Seeds_{SPECIES[i]}", (0, height_m * 0.45, away), math.atan2(height_m * 0.05, away), row, sun=-30)
    print(f"Wrote {output / 'LuxTree.luxproj'}")


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Writes a plain map for judging the world generator: sun, sky, clouds, an empty terrain and a camera.

    python tests/rendering/make_world_project.py [--grass]
    LUX_GOLDEN_WORLD_VIEW=aerial python tests/rendering/golden_run.py --label world \\
        --project bin/LuxWorldProject/LuxWorld.luxproj --scenes World --options GenerateWorld=4217

--grass turns on blade grass with the Wilds sample's grass types, to judge the ground beside it.
Views: road (default), forest, lake, river, cave, cavenear, high (90 m up), aerial (500 m up),
summit (the highest peak) and edge (out past the border).
The ground textures of tools/samples/fetch_wilds_assets.py are used when they have been fetched.
"""
import re
import shutil
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SAMPLE = ROOT / "Editor/Samples/Wilds"


def entity(number, tag, body):
    return f"""  - Entity: {number}
    TagComponent:
      Tag: {tag}
    Parent: 0
    Children:
      []
    TransformComponent:
      Position: [0, 0, 0]
      Rotation: [0, 0, 0]
      Scale: [1, 1, 1]
{body}"""


def main():
    output = ROOT / "bin/LuxWorldProject"
    assets = output / "Assets"
    (assets / "Scenes").mkdir(parents=True, exist_ok=True)
    project = (SAMPLE / "Wilds.luxproj").read_text(encoding="utf-8")
    project = re.sub(r"(?m)^  Name: .*$", "  Name: LuxWorld", project)
    project = re.sub(r"(?m)^  ScriptModulePath: .*\n", "", project)
    (output / "LuxWorld.luxproj").write_text(project, encoding="utf-8", newline="\n")

    # The sample's light, sky and post-processing, so the map looks as a game would.
    sample = (SAMPLE / "Assets/Scenes/World.luxscene").read_text(encoding="utf-8")
    head, post = sample.split("PostProcess:", 1)
    light = [block for block in re.split(r"(?m)^(?=  - Entity:)", head)
             if re.search(r"Tag: (Sun|Sky|Clouds)\n", block)]
    grass = ""
    if "--grass" in sys.argv:
        grass = "      BladeGrass: true\n      GrassType1: Grass/Meadow.lgrass\n      GrassType3: Grass/Forest.lgrass\n"
        for folder in ("Grass", "Meshes/Source/GrassPlants"):
            shutil.copytree(SAMPLE / "Assets" / folder, assets / folder, dirs_exist_ok=True)
    ground = entity(1, "Ground", "    TerrainComponent:\n      Terrain: 0\n" + grass)
    camera = entity(2, "Camera", """    CameraComponent:
      Camera:
        ProjectionType: 0
        PerspectiveFOV: 65
        PerspectiveNear: 0.1
        PerspectiveFar: 20000
        OrthographicSize: 10
        OrthographicNear: -1
        OrthographicFar: 1
      Primary: true
      FixedAspectRatio: false
""")
    scene = "FormatVersion: 1\nScene: World\nEntities:\n" + "".join(light) + ground + camera + "PostProcess:" + post
    (assets / "Scenes/World.luxscene").write_text(scene, encoding="utf-8", newline="\n")
    if (SAMPLE / "Assets/World").is_dir():
        shutil.copytree(SAMPLE / "Assets/World", assets / "World", dirs_exist_ok=True)
    print(f"Wrote {output / 'LuxWorld.luxproj'}")


if __name__ == "__main__":
    main()

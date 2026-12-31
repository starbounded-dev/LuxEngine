#!/usr/bin/env python3
"""Write a test project for blade grass: a rolling terrain with grass everywhere but a bare path.

    python tests/rendering/make_grass_project.py
    python tests/rendering/golden_run.py --label grass --project bin/LuxGrassProject/LuxGrass.luxproj \\
        --scenes Grass_Close,Grass_Low,Grass_Bare
Grass_Bare is Grass_Close with the grass off, so the difference in their timings is what the grass costs.
"""

import math
import re
import shutil
import struct

from make_look_project import ROOT, SAMPLE, Scene, write_material

RESOLUTION, SIZE, MAX_HEIGHT = 257, 256.0, 40.0


def height(x, z):
    return 1.6 * math.sin(x / 17.0) * math.cos(z / 23.0) + 0.5 * math.sin((x + z) / 7.0)


DRY_GRASS = """GrassType:
  Height: 0.85
  Width: 0.014
  Tilt: [0.1, 0.5]
  Bend: [0.2, 0.45]
  ClumpSize: 0.5
  ClumpPull: 0.55
  RootColor: [0.08, 0.06, 0.02]
  TipColor: [0.5, 0.36, 0.12]
  ClumpColor: [0.62, 0.48, 0.2]
  Translucency: 0.45
  Roughness: 0.65
"""


def write_terrain(path):
    data = struct.pack("<IIIff", 0x5252544C, 1, RESOLUTION, SIZE, MAX_HEIGHT)
    for _ in range(4):
        data += 2 * struct.pack("<I1s", 1, b"0") + struct.pack("<fffff", 0.36, 0.29, 0.19, 0.95, 4.0)
    spacing = SIZE / (RESOLUTION - 1)
    heights, weights = [], []
    for j in range(RESOLUTION):
        for i in range(RESOLUTION):
            x, z = -SIZE / 2 + i * spacing, -SIZE / 2 + j * spacing
            heights.append(round((height(x, z) + MAX_HEIGHT / 4) / MAX_HEIGHT * 65535))
            # Layer 1 grows the meadow, layer 3 a tall dry grass that fades into it, a winding strip of layer 2 is
            # the bare path.
            dry = round(255 * min(max((x - 6.0 - 2.0 * math.sin(z / 5.0)) / 3.0, 0.0), 1.0))
            weights.append(0x0000FF00 if abs(x - 3.0 * math.sin(z / 9.0)) < 1.0 else (dry << 16) | (255 - dry))
    data += struct.pack(f"<{len(heights)}H", *heights) + struct.pack(f"<{len(weights)}I", *weights)
    path.write_bytes(data)


def write_scene(scenes, name, eye, pitch, grass=True, x=4.0, wind=5.0):
    scene = Scene(name)
    scene.sun(32, 120)
    scene.sky()
    scene.add("Terrain", body=f"""    TerrainComponent:
      Terrain: Terrain/Field.lterrain
      BladeGrass: {str(grass).lower()}
      GrassType3: Grass/Dry.lgrass
""")
    scene.add("Wind", body=f"""    WindComponent:
      Direction: 35
      Speed: {wind}
""")
    z = 12.0
    scene.camera((x, height(x, z) + eye, z), (pitch, 0, 0))
    scene.write(scenes)


def main():
    output = ROOT / "bin/LuxGrassProject"
    assets = output / "Assets"
    scenes = assets / "Scenes"
    for folder in (scenes, assets / "Terrain"):
        folder.mkdir(parents=True, exist_ok=True)
    project = (SAMPLE / "LuxSample.luxproj").read_text(encoding="utf-8")
    project = re.sub(r"(?m)^  Name: .*$", "  Name: LuxGrass", project)
    project = re.sub(r"(?m)^  StartScene: .*$", "  StartScene: Scenes/Grass_Close.luxscene", project)
    project = re.sub(r"(?m)^  ScriptModulePath: .*\n", "", project)
    project = re.sub(r"(DOF:\n\s+Enabled: )true", r"\1false", project)
    (output / "LuxGrass.luxproj").write_text(project, encoding="utf-8", newline="\n")
    write_terrain(assets / "Terrain/Field.lterrain")
    (assets / "Grass").mkdir(exist_ok=True)
    (assets / "Grass/Dry.lgrass").write_text(DRY_GRASS, encoding="utf-8", newline="\n")
    write_scene(scenes, "Grass_Close", 1.4, -0.3)
    write_scene(scenes, "Grass_Low", 0.7, -0.08)
    # Grass_Low moved a centimetre: the far field's difference between the two is its shimmer.
    write_scene(scenes, "Grass_Low_Shift", 0.7, -0.08, x=4.01)
    write_scene(scenes, "Grass_Bare", 1.4, -0.3, grass=False)
    # The same field in still air, for what the wind costs.
    write_scene(scenes, "Grass_Calm", 1.4, -0.3, wind=0.0)
    # Higher up, for the far levels.
    write_scene(scenes, "Grass_Far", 7.0, -0.25)
    print(f"Wrote {output / 'LuxGrass.luxproj'}")


if __name__ == "__main__":
    main()

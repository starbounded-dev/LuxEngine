#!/usr/bin/env python3
"""Writes a small project for judging water, on top of make_look_project.py:

    python tests/rendering/make_water_project.py [--output bin/LuxWaterProject]
    python tests/rendering/golden_run.py --label water --project bin/LuxWaterProject/LuxLook.luxproj \\
        --scenes Water_None,Water_Lake,Water_Sunset,Water_Sea,Water_Under,Water_River
"""
import argparse
import subprocess
import sys
from pathlib import Path

import make_look_project as look


def water(scene, position, size=(60, 60), children=(), **values):
    """A water body; with children (world positions) a river through them."""
    values = {"Shape": 2 if children else 0, "Size": f"[{size[0]}, {size[1]}]", **values}
    scene.add("Water", position, body="    WaterComponent:\n" + "".join(f"      {k}: {v}\n" for k, v in values.items()))
    if not children:
        return
    parent = scene.next_id
    ids = []
    for i, point in enumerate(children):
        local = tuple(a - b for a, b in zip(point, position))
        scene.add(f"River Point {i}", local)
        ids.append(scene.next_id)
        scene.parts[-1] = scene.parts[-1].replace("    Parent: 0\n", f"    Parent: {parent}\n")
    index = len(scene.parts) - len(children) - 1
    scene.parts[index] = scene.parts[index].replace("    Children:\n      []\n", "    Children:\n" + "".join(f"      - Handle: {i}\n" for i in ids))


def shore(scene):
    """A sandy bed that slopes up to a beach on the left, rocks in the water and buildings behind."""
    scene.mesh("Bed", "Cube", "Sand", (0, -3.5, 0), (600, 1, 600))
    scene.mesh("Beach", "Cube", "Sand", (-16, -1.6, 0), (22, 1, 80), (0, 0, -0.17))
    scene.mesh("Bank", "Cube", "Ground", (-34, -0.2, 0), (20, 2, 120))
    for i, (x, y, z, s) in enumerate([(-4, -0.4, 2, 1.6), (-6.5, -0.2, -3, 2.4), (3.5, -0.9, -1, 1.8), (9, -0.3, -12, 3.0), (-1, -2.2, 6, 1.5), (2.5, -2.6, 9, 1.2)]):
        scene.mesh(f"Rock {i}", "Sphere", "Rock", (x, y, z), (s, s * 0.7, s))
    for i in range(7):
        scene.mesh(f"Post {i}", "Cube", "Box", (5.5, -0.8, 6 - 2.2 * i), (0.3, 4, 0.3))
    for i, (x, z, height) in enumerate([(-30, -40, 9), (-12, -55, 14), (10, -48, 7), (26, -60, 18), (44, -30, 11)]):
        scene.mesh(f"Box {i}", "Cube", "Box", (x, height / 2 - 1, z), (5, height, 5), (0, 0.4 * i, 0))


def build(name, elevation, yaw, extras, camera, fog=""):
    scene = look.Scene(name)
    scene.sun(elevation, yaw)
    scene.sky()
    extras(scene)
    scene.camera(*camera)
    post = "PostProcess:\n  VolumetricFog:\n    Enabled: true\n" + "".join(f"    {line}\n" for line in fog.split("; ")) if fog else ""
    return f"FormatVersion: 1\nScene: {name}\n{post}Entities:\n" + "".join(scene.parts)


def lake(scene, height=0.08):
    shore(scene)
    water(scene, (10, 0, 0), size=(68, 140), WaveHeight=height, WaveLength=5, Clarity=5, ShoreFoam=0.2)


def clouds(scene):
    lake(scene)
    scene.add("Environment Clouds", body="""    CloudLayerComponent:
      Enabled: true
      Low:
        Enabled: true
        CoverageMin: 0.45
        CoverageMax: 0.8
""")


def glass(scene):
    """Transparent panes above and through the surface."""
    lake(scene)
    for i, x in enumerate((-2.5, 0.5, 3.5)):
        scene.mesh(f"Pane {i}", "Cube", "Glass", (x, 0.7 - 0.6 * i, 8), (2, 2, 0.1))


def sea(scene):
    scene.mesh("Bed", "Cube", "Sand", (0, -20.5, 0), (900, 1, 900))
    for i, (x, z, s) in enumerate([(-8, -20, 5), (14, -34, 9), (-30, -70, 16)]):
        scene.mesh(f"Rock {i}", "Sphere", "Rock", (x, 0, z), (s, s * 0.8, s))
    water(scene, (0, 0, 0), size=(900, 900), WaveHeight=1.0, WaveLength=28, Clarity=9, CrestFoam=0.8, Roughness=0.08,
          Colour="[0.01, 0.09, 0.14]")


def river(scene):
    scene.mesh("Bed", "Cube", "Sand", (0, -3.5, 0), (600, 1, 600))
    for i in range(14):
        z = 14 - 5 * i
        bend = [0, 0.5, 1.6, 3, 4, 4.2, 3.4, 2, 0.4, -1.2, -2.4, -3, -3, -3][i]
        height = 0.06 * max(i - 4, 0)
        for side in (-1, 1):
            scene.mesh(f"Bank {i} {side}", "Cube", "Ground", (bend + side * 8.5, -1.3 + height, z), (7, 3, 5.6))
        scene.mesh(f"Stone {i}", "Sphere", "Rock", (bend + (-4.2 if i % 2 else 4.4), height - 0.1, z), (1.6, 1.1, 1.6))
    points = [(0, 0, 20), (0.5, 0, 9), (3.2, 0, -2), (4, 0.15, -12), (1.2, 0.35, -22), (-2.6, 0.5, -34), (-3, 0.55, -50)]
    water(scene, (0, 0, 0), children=list(reversed(points)), RiverWidth=11, FlowSpeed=1.4, WaveHeight=0.07, WaveLength=2.5,
          Clarity=2.5, CrestFoam=0.6, ShoreFoam=0.25, Colour="[0.05, 0.14, 0.09]")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--output", type=Path, default=look.ROOT / "bin/LuxWaterProject")
    args = parser.parse_args()
    subprocess.run([sys.executable, str(Path(look.__file__)), "--output", str(args.output)], check=True)
    # An export of this project starts on the lake.
    project = args.output / "LuxLook.luxproj"
    project.write_text(project.read_text(encoding="utf-8").replace("Scenes/Look_Noon.luxscene", "Scenes/Water_Lake.luxscene"), encoding="utf-8", newline="\n")
    materials = args.output / "Assets/Materials"
    look.write_material(materials, "Sand", (0.55, 0.45, 0.3), 0, 0.9)
    look.write_material(materials, "Rock", (0.22, 0.2, 0.18), 0, 0.75)
    look.write_material(materials, "Glass", (0.9, 0.3, 0.2), 0, 0.1)
    pane = materials / "Glass.lmat"
    pane.write_text(pane.read_text(encoding="utf-8").replace("Transparent: false", "Transparent: true\n  Transparency: 0.5"), encoding="utf-8", newline="\n")

    view = ((2, 3.2, 17), (-0.17, 0.05, 0))
    scenes = {
        "Water_None": build("Water_None", 35, 215, shore, view),
        "Water_Lake": build("Water_Lake", 35, 215, lake, view),
        "Water_Sunset": build("Water_Sunset", 6, 185, lambda s: lake(s, 0.14), view),
        "Water_Sea": build("Water_Sea", 14, 195, sea, ((0, 6, 20), (-0.12, 0, 0))),
        "Water_Under": build("Water_Under", 55, 200, lambda s: lake(s, 0.15), ((0, -1.6, 13), (0.3, 0.1, 0))),
        "Water_Fog": build("Water_Fog", 8, 195, lake, view, fog="Density: 0.02; HeightFalloff: 0.08"),
        "Water_Clouds": build("Water_Clouds", 30, 200, clouds, view),
        "Water_Glass": build("Water_Glass", 35, 215, glass, view),
        "Water_UnderFog": build("Water_UnderFog", 55, 200, lambda s: lake(s, 0.15), ((0, -1.6, 13), (0.3, 0.1, 0)), fog="Density: 0.05; HeightFalloff: 0.05"),
        "Water_Line": build("Water_Line", 35, 215, lambda s: lake(s, 0.15), ((0, 0.02, 14), (0, 0.1, 0))),
        "Water_River": build("Water_River", 40, 150, river, ((0, 5, 24), (-0.22, 0, 0))),
    }
    for name, text in scenes.items():
        (args.output / "Assets/Scenes" / f"{name}.luxscene").write_text(text, encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main()

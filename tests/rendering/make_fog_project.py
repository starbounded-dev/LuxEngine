#!/usr/bin/env python3
"""Writes a small project for judging the volumetric fog, on top of make_look_project.py:

    python tests/rendering/make_fog_project.py [--output bin/LuxFogProject]
    python tests/rendering/golden_run.py --label fog --project bin/LuxFogProject/LuxLook.luxproj \\
        --scenes Fog_Off,Fog_Shafts,Fog_Lights,Fog_Volumes,Fog_Map,Fog_Far,Fog_Aerial,Fog_Rainbow
"""
import argparse
import subprocess
import sys
from pathlib import Path

import make_look_project as look


def lamp(scene, tag, position, colour, intensity, reach, rotation=None):
    """A point light, or with a rotation a spot light along the entity's -Z."""
    extra = "      Angle: 45\n      AngleAttenuation: 2\n      Range: {0}\n" if rotation else "      Radius: {0}\n"
    scene.add(tag, position, rotation or (0, 0, 0), body=f"""    {"SpotLightComponent" if rotation else "PointLightComponent"}:
      Radiance: [{colour[0]}, {colour[1]}, {colour[2]}]
      Intensity: {intensity}
      Unit: 0
      CastsShadows: true
      SoftShadows: true
""" + extra.format(reach))


def volume(scene, tag, position, size, shape, density, albedo=(0.9, 0.9, 0.9), noise=0.0):
    scene.add(tag, position, body=f"""    FogVolumeComponent:
      Shape: {shape}
      Blend: 0
      Size: [{size[0]}, {size[1]}, {size[2]}]
      Albedo: [{albedo[0]}, {albedo[1]}, {albedo[2]}]
      Density: {density}
      Softness: 0.4
      NoiseStrength: {noise}
      NoiseScale: 1.2
""")


def build(name, elevation, yaw, fog="", extras=None, camera=((0, 2.0, 7.5), (0.03, 0, 0))):
    scene = look.Scene(name)
    scene.sun(elevation, yaw)
    scene.sky()
    scene.mesh("Ground", "Cube", "Ground", (0, -0.5, 0), (600, 1, 600))
    for i in range(len(look.ROUGHNESS)):
        x = (i - 2.5) * 1.6
        scene.mesh(f"Plastic {i}", "Sphere", f"Plastic{i}", (x, 0.6, 1.5), (1.2, 1.2, 1.2))
    for i, (x, z, height) in enumerate([(-9, -8, 7), (-4, -14, 9), (2, -12, 8), (7, -20, 11), (0, -45, 16), (-28, -60, 22)]):
        scene.mesh(f"Box {i}", "Cube", "Box", (x, height / 2, z), (2.5, height, 2.5), (0, 0.4 * i, 0))
    # A colonnade, so that the sun has gaps to shine through.
    for i in range(9):
        scene.mesh(f"Pillar {i}", "Cube", "Box", ((i - 4) * 2.2, 3, -6), (0.9, 6, 0.9))
    scene.mesh("Lintel", "Cube", "Box", (0, 6.5, -6), (20, 1, 1.2))
    if extras:
        extras(scene)
    scene.camera(*camera)
    text = f"FormatVersion: 1\nScene: {name}\n"
    if fog:
        text += "PostProcess:\n  VolumetricFog:\n    Enabled: true\n" + "".join(f"    {line}\n" for line in fog.split("; "))
    return text + "Entities:\n" + "".join(scene.parts)


def night_lamps(scene):
    lamp(scene, "Warm", (-4, 3, -3), (1, 0.55, 0.2), 120, 14)
    lamp(scene, "Cool", (4.5, 2, -4), (0.3, 0.55, 1), 90, 14)
    lamp(scene, "Spot", (0, 7, -3), (1, 0.95, 0.85), 900, 18, rotation=(-1.5708, 0, 0))


def volumes(scene):
    volume(scene, "Steam", (-3.5, 1.5, -2), (4, 3, 4), 1, 0.9, noise=1.0)
    volume(scene, "Mist", (1, 0.4, 0), (14, 0.8, 6), 0, 0.5, noise=0.6)
    volume(scene, "Smoke", (4, 2, -3), (3, 4, 3), 1, 0.8, albedo=(0.5, 0.3, 0.2), noise=0.8)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--output", type=Path, default=look.ROOT / "bin/LuxFogProject")
    args = parser.parse_args()
    subprocess.run([sys.executable, str(Path(look.__file__)), "--output", str(args.output)], check=True)

    haze = "Density: 0.035; HeightFalloff: 0.08"
    scenes = {
        "Fog_Off": build("Fog_Off", 22, 195),
        "Fog_Shafts": build("Fog_Shafts", 22, 195, haze),
        "Fog_Lights": build("Fog_Lights", -8, 180, "Density: 0.05; HeightFalloff: 0.05", night_lamps),
        "Fog_Volumes": build("Fog_Volumes", 30, 140, "Density: 0.004", volumes),
        "Fog_Map": build("Fog_Map", 12, 205, "Density: 0.001; MapDensity: 0.08; MapHeight: 1.5; MapFalloff: 1.5; MapScale: 25; MapCoverage: 0.55",
            camera=((0, 9.0, 30), (-0.2, 0, 0))),
        "Fog_Far": build("Fog_Far", 9, 195, "Density: 0.006; HeightFalloff: 0.01; Distance: 40", camera=((0, 6.0, 40), (-0.05, 0, 0))),
        "Fog_Aerial": build("Fog_Aerial", 4, 195, "Density: 0.0; AerialPerspective: 250", camera=((0, 6.0, 40), (-0.05, 0, 0))),
        "Fog_Rainbow": build("Fog_Rainbow", 18, 0, "Density: 0.012; WaterDroplets: 1.0; HeightFalloff: 0.02"),
    }
    for name, text in scenes.items():
        (args.output / "Assets/Scenes" / f"{name}.luxscene").write_text(text, encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main()

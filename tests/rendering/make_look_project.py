#!/usr/bin/env python3
"""Writes a small project for judging how the renderer looks: sky, sun, shadows and reflections.

Every scene has the same rough ground, a row of plastic and metal spheres from smooth to rough, and a few
boxes; only the sun, the sky and the camera change. Capture them with golden_run.py:

    python tests/rendering/make_look_project.py [--output bin/LuxLookProject]
    python tests/rendering/golden_run.py --label look --project bin/LuxLookProject/LuxLook.luxproj \\
        --scenes Look_Noon,Look_Afternoon,Look_Sunset,Look_Dusk,Look_Side,Look_Wet,Look_Far,Look_Hdr
"""
import argparse
import math
import re
import shutil
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SAMPLE = ROOT / "Editor/LuxSampleProject"
ROUGHNESS = [0.0, 0.15, 0.3, 0.5, 0.75, 1.0]
HDR = "rooitou_park_4k.hdr"


class Scene:
    def __init__(self, name):
        self.name, self.next_id, self.parts = name, 18000000000000000, []

    def add(self, tag, position=(0, 0, 0), rotation=(0, 0, 0), scale=(1, 1, 1), body=""):
        self.next_id += 1
        vec = lambda v: "[" + ", ".join(f"{x:g}" for x in v) + "]"
        self.parts.append(f"""  - Entity: {self.next_id}
    TagComponent:
      Tag: {tag}
    Parent: 0
    Children:
      []
    TransformComponent:
      Position: {vec(position)}
      Rotation: {vec(rotation)}
      Scale: {vec(scale)}
{body}""")

    def mesh(self, tag, mesh, material, position, scale, rotation=(0, 0, 0)):
        self.add(tag, position, rotation, scale, f"""    StaticMeshComponent:
      AssetID: Meshes/Source/Default/{mesh}.gltf
      MaterialTable:
        0: Materials/{material}.lmat
      Visible: true
""")

    def sun(self, elevation, yaw):
        """Elevation above the horizon and yaw in degrees; yaw 180 puts the sun ahead of the camera."""
        self.add("Sun", rotation=(-math.radians(elevation), math.radians(yaw), 0), body="""    DirectionalLightComponent:
      Intensity: 9.4248
      Radiance: [1, 0.95, 0.88]
      Unit: 0
      ColorTemperature: 6500
      UseColorTemperature: false
      CastShadows: true
      SoftShadows: true
      LightSize: 0.5
      ShadowAmount: 1
      ShadowDistance: 0
      ShadowResolutionTier: 2
""")

    def sky(self, environment="0"):
        self.add("Sky", body=f"""    SkyLightComponent:
      EnvironmentMap: {environment}
      Intensity: 1
      Lod: 0
      Rotation: 0
      DynamicSky: {str(environment == "0").lower()}
      TurbidityAzimuthInclination: [2, 0.25, 0.9]
""")

    def camera(self, position, rotation):
        self.add("Camera", position, rotation, body="""    CameraComponent:
      Camera:
        ProjectionType: 0
        PerspectiveFOV: 60
        PerspectiveNear: 0.1
        PerspectiveFar: 600
        OrthographicSize: 10
        OrthographicNear: -1
        OrthographicFar: 1
      Primary: true
      FixedAspectRatio: false
""")

    def write(self, scenes):
        (scenes / f"{self.name}.luxscene").write_text(
            f"FormatVersion: 1\nScene: {self.name}\nEntities:\n" + "".join(self.parts), encoding="utf-8", newline="\n")


def write_material(folder, name, albedo, metalness, roughness):
    (folder / f"{name}.lmat").write_text(f"""FormatVersion: 1
Material:
  Transparent: false
  AlbedoColor: [{albedo[0]}, {albedo[1]}, {albedo[2]}]
  Emission: 0
  UseNormalMap: false
  Metalness: {metalness}
  Roughness: {roughness}
  AlbedoMap: 0
  NormalMap: 0
  MetalnessMap: 0
  RoughnessMap: 0
  MaterialFlags: 6
""", encoding="utf-8", newline="\n")


def write_scene(scenes, name, elevation, yaw, camera=((0, 2.0, 7.5), (-0.03, 0, 0)), environment="0", origin=(0, 0, 0), ground="Ground"):
    scene = Scene(name)
    at = lambda x, y, z: (x + origin[0], y + origin[1], z + origin[2])
    scene.sun(elevation, yaw)
    scene.sky(environment)
    scene.mesh("Ground", "Cube", ground, at(0, -0.5, 0), (600, 1, 600))
    for i, _ in enumerate(ROUGHNESS):
        x = (i - 2.5) * 1.6
        scene.mesh(f"Plastic {i}", "Sphere", f"Plastic{i}", at(x, 0.6, 1.5), (1.2, 1.2, 1.2))
        scene.mesh(f"Metal {i}", "Sphere", f"Metal{i}", at(x, 0.6, -1.5), (1.2, 1.2, 1.2))
    for i, (x, z, height) in enumerate([(-9, -8, 4), (-4, -14, 7), (5, -12, 3), (11, -20, 9), (0, -45, 14), (-28, -60, 20)]):
        scene.mesh(f"Box {i}", "Cube", "Box", at(x, height / 2, z), (2.5, height, 2.5), (0, 0.4 * i, 0))
    scene.camera(at(*camera[0]), camera[1])
    scene.write(scenes)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--output", type=Path, default=ROOT / "bin/LuxLookProject")
    args = parser.parse_args()

    assets = args.output / "Assets"
    scenes, materials = assets / "Scenes", assets / "Materials"
    for folder in (scenes, materials, assets / "Environment"):
        folder.mkdir(parents=True, exist_ok=True)
    shutil.copytree(SAMPLE / "Assets/Meshes/Source/Default", assets / "Meshes/Source/Default", dirs_exist_ok=True)
    shutil.copy2(SAMPLE / "Assets/Environment" / HDR, assets / "Environment" / HDR)

    # The sample's renderer settings, without its scripts, its start scene and depth of field (which blurs what this is for).
    project = (SAMPLE / "LuxSample.luxproj").read_text(encoding="utf-8")
    project = re.sub(r"(?m)^  Name: .*$", "  Name: LuxLook", project)
    project = re.sub(r"(?m)^  StartScene: .*$", "  StartScene: Scenes/Look_Noon.luxscene", project)
    project = re.sub(r"(?m)^  ScriptModulePath: .*\n", "", project)
    project = re.sub(r"(DOF:\n\s+Enabled: )true", r"\1false", project)
    (args.output / "LuxLook.luxproj").write_text(project, encoding="utf-8", newline="\n")

    write_material(materials, "Ground", (0.32, 0.31, 0.29), 0, 0.8)
    write_material(materials, "WetGround", (0.12, 0.12, 0.13), 0, 0.12)
    write_material(materials, "Box", (0.6, 0.58, 0.55), 0, 0.6)
    for i, roughness in enumerate(ROUGHNESS):
        write_material(materials, f"Plastic{i}", (0.55, 0.08, 0.06), 0, roughness)
        write_material(materials, f"Metal{i}", (0.95, 0.8, 0.5), 1, roughness)

    write_scene(scenes, "Look_Noon", 65, 150)
    write_scene(scenes, "Look_Afternoon", 30, 170)
    write_scene(scenes, "Look_Sunset", 5, 175)
    write_scene(scenes, "Look_Dusk", -4, 180)
    write_scene(scenes, "Look_Side", 35, 60)
    write_scene(scenes, "Look_Wet", 35, 60, ground="WetGround")
    write_scene(scenes, "Look_Far", 30, 170, origin=(4000, 0, 3000))
    write_scene(scenes, "Look_Hdr", 35, 60, environment=f"Environment/{HDR}")
    print(f"Wrote {args.output / 'LuxLook.luxproj'}")


if __name__ == "__main__":
    main()

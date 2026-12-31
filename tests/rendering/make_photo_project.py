#!/usr/bin/env python3
"""Create the isolated LuxPhoto renderer fixture under bin/ (Pillow, one-time 1K model downloads).

    python tests/rendering/make_photo_project.py

Use golden_run.py with --size 1920x1080 and the exact project, scenes and options printed below.
No editor or game is launched. See PHOTO_CREDITS.md for input sources and licences.
"""
import hashlib
import json
import math
import shutil
from pathlib import Path

import fetch_showcase_assets as provider
from make_look_project import ROOT, SAMPLE, Scene
from make_water_project import water

PROJECT = ROOT / "bin/LuxPhoto"
CACHE = ROOT / "bin/photo-inputs"
VIEWS = ("Interior", "Noon", "Sunset", "Overcast", "Night", "Materials", "Foliage", "LongView")
OPTIONS = "Quality=2,PathTracer=0,RTShadows=1,RTAO=1,GTAO=0,SSR=1,SMAA=1,DOF=0"

# Pin URLs and checksums for each glTF, all its dependencies and the fern's separate alpha.
MODELS = {
    "fern_02": "5ca0c13f46fa0ab9b8581557a83ac4cba7a9779fd343a0cd67ea8590a8be6566",
    "mid_century_lounge_chair": "8606791cd39e37fe3a7483d64ee8756ba7581f53d5b49d56591a35290524559d",
    "modern_coffee_table_01": "2c2ca0b9979c6707a84c418d90ece72663e692b855b8d9267e8412349dab6de8",
    "marble_bust_01": "7abf2f60385ab647da4c08227e7b53dc11e02e67a4e5df8f91bfd790a2cc3740",
    "outdoor_table_chair_set_01": "cf591c8ae196bc09a1367a1541bae6bfa563980599001bf296cc595488dcef46",
    "street_lamp_01": "f60f5044c1f88aa0e92aecb2a4ce62a130024eb13a76b89dd5af30661dda3e57",
    "planter_pot_clay": "d35d47263269d08c57d16ac050a94b3c7f7409255712a01e9e7d934a7ac14d05",
}


def prepare_models(destination):
    CACHE.mkdir(parents=True, exist_ok=True)
    for name, expected in MODELS.items():
        manifest = CACHE / f"{name}.json"
        if manifest.exists():
            files = json.loads(manifest.read_text(encoding="utf-8"))
        else:
            files = json.loads(provider.fetch(f"https://api.polyhaven.com/files/{name}"))
        gltf = files["gltf"]["1k"]["gltf"]
        alpha = files["Alpha"]["1k"]["png"] if name == "fern_02" else None
        if hashlib.sha256(json.dumps([gltf, alpha], sort_keys=True).encode()).hexdigest() != expected:
            raise ValueError(f"Poly Haven changed {name}. Check the asset before replacing the reference images.")
        manifest.write_text(json.dumps(files), encoding="utf-8")
        folder = CACHE / name
        provider.save(folder, f"{name}.gltf", gltf)
        for path, item in gltf["include"].items():
            provider.save(folder, path, item)
        if alpha:
            provider.save(folder, f"{name}_alpha.png", alpha)
        target = destination / name
        shutil.copytree(folder, target, dirs_exist_ok=True)
        if alpha:
            provider.cut_out(target, name, files)
            provider.split(target, name)


def material(name, color, roughness, texture=None, tile=1, **properties):
    fields = dict(AlbedoColor=list(color), Roughness=roughness, **properties)
    if texture:
        prefix = f"Textures/{texture}/{texture}_1K-JPG_"
        fields.update(AlbedoMap=prefix + "Color.jpg", NormalMap=prefix + "NormalGL.jpg",
                      UseNormalMap=True, RoughnessMap=prefix + "Roughness.jpg",
                      UVTiling=[tile, tile], Mapping="TriplanarWorld")
        if (SAMPLE / "Assets" / (prefix + "AmbientOcclusion.jpg")).exists():
            fields["OcclusionMap"] = prefix + "AmbientOcclusion.jpg"
    body = "".join(f"  {key}: {json.dumps(value)}\n" for key, value in fields.items())
    return name, "FormatVersion: 1\nMaterial:\n" + body


def materials():
    return dict([
        material("Stucco", (0.88, 0.78, 0.64), 1, "Plaster001", 0.6),
        material("Floor", (1, 1, 1), 0.87, "WoodFloor043", 0.44),
        material("Rug", (0.52, 0.19, 0.09), 1, "Carpet016", 0.78,
                 SheenColor=[0.65, 0.25, 0.12], SheenRoughness=0.65),
        material("Brick", (0.84, 0.8, 0.76), 1, "Bricks097", 0.55),
        material("Wet", (0.37, 0.34, 0.32), 0.25, "Bricks097", 0.55,
                 NormalStrength=0.34, Clearcoat=0.9, ClearcoatRoughness=0.09),
        material("Iron", (0.24, 0.26, 0.27), 0.85, "Metal049A", 1.2, Metalness=1),
        material("Copper", (0.92, 0.48, 0.24), 0.19, Metalness=1),
        material("Glaze", (0.035, 0.19, 0.17), 0.24, Clearcoat=0.7, ClearcoatRoughness=0.1),
        material("Glass", (0.94, 0.99, 1), 0.08, Transparent=True, Transparency=1, Transmission=1,
                 IOR=1.5, Thickness=0.09, AttenuationColor=[0.58, 0.85, 0.88], AttenuationDistance=0.25),
        material("Skin", (0.54, 0.25, 0.15), 0.49, SubsurfaceColor=[1, 0.32, 0.16], SubsurfaceThickness=0.35),
        material("Bulb", (1, 0.55, 0.21), 0.3, Emission=9, EmissiveColor=[1, 0.55, 0.21]),
    ])


def model(scene, name, pos, yaw=0, scale=1, override=None, slot=0, variant=""):
    mesh = f"Meshes/Source/PolyHaven/{name}/{name}{variant}.gltf"
    table = f"      MaterialTable:\n        {slot}: Materials/{override}.lmat\n" if override else ""
    scene.add(name, pos, (0, yaw, 0), (scale,) * 3,
              f"    StaticMeshComponent:\n      AssetID: {mesh}\n{table}      Visible: true\n")


def sun_and_sky(scene):
    # Only lighting changes between the four promenade weather views.
    elevation, yaw, power, tint, sky = {
        "Sunset": (5, 154, 5.5, [1, 0.46, 0.21], 0.85),
        "Overcast": (64, 75, 1.25, [0.85, 0.92, 1], 0.95),
        "Night": (-14, 154, 0.04, [0.42, 0.64, 1], 0.13),
        "Interior": (24, 64, 8, [1, 0.87, 0.69], 1),
        "Materials": (28, 56, 7, [1, 0.95, 0.87], 0.94),
        "Foliage": (26, 146, 8, [1, 0.84, 0.66], 1),
    }.get(scene.name, (64, 75, 9.4248, [1, 0.96, 0.9], 1))
    scene.add("Sun", rotation=(-math.radians(elevation), math.radians(yaw), 0), body=f"""    DirectionalLightComponent:
      Intensity: {power}
      Radiance: {tint}
      CastShadows: true
      SoftShadows: true
      LightSize: 0.53
""")
    scene.add("Sky", body=f"""    SkyLightComponent:
      EnvironmentMap: 0
      Intensity: {sky}
      DynamicSky: true
      SunFollowsLight: true
      Rotation: 0
      Stars: {1 if scene.name == 'Night' else 0}
""")
    if scene.name == "Overcast":
        scene.add("Overcast", body="""    CloudLayerComponent:
      Seed: 17
      Enabled: true
      Low:
        Enabled: true
        CoverageMin: 0.87
        CoverageMax: 1
        Wind: [0, 0, 0]
      Middle:
        Enabled: false
      High:
        Enabled: false
""")


def fern(scene, x, y, z, index=0, size=1.0):
    model(scene, "fern_02", (x, y, z), yaw=index * 1.2, scale=size, variant=f"_{index % 4}")


def point(scene, pos, power, radius):
    scene.add("Lamplight", pos, body=f"""    PointLightComponent:
      Radiance: [1, 0.54, 0.25]
      Intensity: {power}
      Radius: {radius}
      CastShadows: false
      LightSize: 0.12
""")


def bowl(scene, x, y, z, size=1):
    scene.mesh("Copper bowl", "Sphere", "Copper", (x, y + 0.23 * size, z),
               (1.28 * size, 0.46 * size, 0.88 * size))
    scene.mesh("Rim", "Torus", "Copper", (x, y + 0.4 * size, z), (size, size * 0.25, size * 0.68))
    fern(scene, x, y + 0.41 * size, z, size=size * 1.42)


def interior(scene):
    scene.camera((0.45, 1.18, 2.62), (-0.095, 0.10, 0))
    scene.mesh("Oak floor", "Cube", "Floor", (0, -0.1, 0), (6.4, 0.2, 6.4))
    scene.mesh("Ceiling", "Cube", "Stucco", (0, 3.2, 0), (6.4, 0.2, 6.4))
    for z in (-3.1, 3.1):
        scene.mesh("End wall", "Cube", "Stucco", (0, 1.55, z), (6.4, 3.1, 0.2))
    scene.mesh("West wall", "Cube", "Stucco", (-3.1, 1.55, 0), (0.2, 3.1, 6))
    for z in (-2.15, 2.15):
        scene.mesh("Return", "Cube", "Stucco", (3.1, 1.55, z), (0.2, 3.1, 1.7))
    scene.mesh("Sill", "Cube", "Stucco", (3.1, 0.24, 0), (0.2, 0.48, 2.6))
    for z in (-1.25, -0.4, 0.4, 1.25):
        scene.mesh("Mullion", "Cube", "Iron", (3.1, 1.79, z), (0.14, 2.62, 0.055))
    for x in (-2.6, 2.6):
        scene.mesh("Oak batten", "Cube", "Floor", (x, 1.55, -2.97), (0.09, 3.1, 0.06))
    scene.mesh("Woven rug", "Cube", "Rug", (0, 0.01, -0.45), (3.55, 0.02, 3.2))
    for x in (-0.94, 0.94):
        model(scene, "mid_century_lounge_chair", (x, 0.02, -1.32), -0.43 * x)
    model(scene, "modern_coffee_table_01", (0, 0.02, 0.05), math.pi / 2)
    model(scene, "marble_bust_01", (-0.26, 0.41, 0.05), 0.47)
    bowl(scene, 0.26, 0.41, 0.08, 0.29)
    bowl(scene, -2.1, 0, -0.8)


def close_up(scene):
    scene.camera((0, 0.46, 0.97), (-0.23, 0, 0))
    scene.mesh("Wet ground", "Cube", "Wet", (0, -0.1, 0), (7, 0.2, 6))
    scene.mesh("Studio wall", "Cube", "Stucco", (0, 1.6, -1.25), (7, 3.2, 0.1))
    scene.mesh("Oak", "Cube", "Floor", (-0.21, 0.055, -0.08), (1.3, 0.11, 0.59))
    scene.mesh("Cloth", "Sphere", "Rug", (0.65, 0.21, -0.21), (0.58, 0.42, 0.55))
    scene.mesh("Polished copper", "Sphere", "Copper", (-0.49, 0.235, 0.06), (0.54, 0.25, 0.32))
    scene.mesh("Glazed ceramic", "Sphere", "Glaze", (-0.7, 0.31, -0.21), (0.25, 0.4, 0.27))
    model(scene, "marble_bust_01", (0, 0.11, -0.12), 0.24, override="Skin")
    scene.mesh("Glass", "Sphere", "Glass", (0.29, 0.28, 0.04), (0.24, 0.34, 0.24))
    scene.mesh("Fold", "Cube", "Rug", (0.61, 0.02, 0.31), (0.48, 0.04, 0.41), (0, 0.32, 0))


def foliage(scene):
    scene.camera((0, 0.62, 1.35), (-0.11, 0, 0))
    scene.mesh("Terrace", "Cube", "Brick", (0, -0.1, 0), (15, 0.2, 15))
    scene.mesh("Parapet", "Cube", "Stucco", (0, 0.3, -1.9), (7, 0.6, 0.2))
    bowl(scene, -0.27, 0, 0, 0.87)
    for index, (x, z, size) in enumerate([(-1.1, -0.26, 2), (0.63, -0.28, 2.5), (1.12, 0.26, 1.55)]):
        model(scene, "planter_pot_clay", (x, 0, z), scale=size)
        fern(scene, x, 0.205 * size, z, index + 1, size * 0.64)


def promenade(scene):
    if scene.name == "LongView":
        scene.camera((-3.1, 8.8, 10), (-0.18, -0.26, 0))
    else:
        scene.camera((0, 1.46, 5.5), (-0.06, 0, 0))
    scene.mesh("Quay", "Cube", "Brick", (-4, -1, -58), (16, 2, 140))
    scene.mesh("Kerb", "Cube", "Stucco", (3.85, 0.08, -58), (0.3, 0.16, 140))
    scene.mesh("Sea bed", "Cube", "Brick", (120, -9, -190), (560, 1, 560))
    water(scene, (120, -0.65, -190), (560, 560), WaveSpeed=0, WaveHeight=0.08, WaveLength=5,
          Clarity=6, Roughness=0.09, ShoreFoam=0, CrestFoam=0, Caustics=0)
    night = scene.name == "Night"
    for i in range(16):
        z = 1 - 8 * i
        model(scene, "street_lamp_01", (3, 0, z), override="Bulb" if night else None, slot=2)
        if night:
            point(scene, (3, 3.23, z), 44, 8)
        if i < 6:
            model(scene, "outdoor_table_chair_set_01", (-2.22, 0, z), 0.35 * math.cos(i))
            bowl(scene, -2.22, 0, z - 2.36)
            if i < 3:
                bowl(scene, 2.8, 0, z + 1.68, 1.07)
        # The shaded arcade leaves a long silhouette to test light leaks, AO and edge shimmer.
        height = 4.55 + 0.59 * (i % 3)
        scene.mesh("Cafe", "Cube", "Stucco", (-7.2, height / 2, z), (5.6, height, 8))
        scene.mesh("Cornice", "Cube", "Brick", (-7.2, height, z), (6, 0.2, 8))
        scene.mesh("Canopy", "Cube", "Floor", (-3.18, 2.9, z), (2.6, 0.16, 8))
        for offset in (-2, 2):
            scene.mesh("Column", "Cylinder", "Stucco", (-2, 1.41, z + offset), (0.27, 2.82, 0.27))
            scene.mesh("Shutter", "Cube", "Floor", (-4.35, 1.15, z + offset), (0.1, 2.3, 1.65))
            scene.mesh("Sconce", "Sphere", "Bulb" if night else "Glaze",
                       (-4.18, 2.1, z + offset + 1.32), (0.27, 0.43, 0.27))
            if night:
                point(scene, (-4.0, 2.1, z + offset + 1.32), 7, 4.4)
    # A breakwater and distant lighthouse interrupt the horizon.
    scene.mesh("Breakwater", "Cube", "Brick", (35, -1, -181), (123, 4, 7))
    scene.mesh("Beacon", "Cylinder", "Stucco", (59, 8, -181), (4, 14, 4))
    scene.mesh("Lantern", "Cylinder", "Bulb" if night else "Glass", (59, 16, -181), (3.5, 2, 3.5))
    scene.mesh("Cap", "Cone", "Iron", (59, 18, -181), (5, 2, 5))


def build_scene(name):
    scene = Scene(name)
    sun_and_sky(scene)
    {"Interior": interior, "Materials": close_up, "Foliage": foliage}.get(name, promenade)(scene)
    # ManualEV bypasses the editor camera's linear exposure and adaptation. EV100 0 gives a
    # multiplier of 1/1.2 for these unitless test lights, including at night.
    head = f"""FormatVersion: 1
Scene: {name}
PostProcess:
  ExposureMode: 1
  ExposureEV100: 0
  ExposureCompensation: 0
  Tonemap: 0
"""
    if name == "LongView":
        head += """  VolumetricFog:
    Enabled: true
    Density: 0.003
    HeightFalloff: 0.04
    Distance: 240
    FarDistance: 600
    AerialPerspective: 2
    Wind: [0, 0, 0]
"""
    return head + "Entities:\n" + "".join(scene.parts)


def main():
    assets = PROJECT / "Assets"
    models = assets / "Meshes/Source"
    prepare_models(models / "PolyHaven")
    for folder in ("Materials", "Scenes", "Meshes/Source/Default"):
        (assets / folder).mkdir(parents=True, exist_ok=True)
    for primitive in ("Cube", "Sphere", "Cylinder", "Cone", "Torus"):
        for suffix in (".gltf", ".bin"):
            source = SAMPLE / "Assets/Meshes/Source/Default" / (primitive + suffix)
            shutil.copy2(source, models / "Default")
    for texture in ("WoodFloor043", "Bricks097", "Carpet016", "Metal049A", "Plaster001"):
        shutil.copytree(SAMPLE / "Assets/Textures" / texture, assets / "Textures" / texture, dirs_exist_ok=True)
    for name, text in materials().items():
        (assets / "Materials" / f"{name}.lmat").write_text(text, encoding="utf-8", newline="\n")
    for name in VIEWS:
        (assets / "Scenes" / f"{name}.luxscene").write_text(build_scene(name), encoding="utf-8", newline="\n")
    project = PROJECT / "LuxPhoto.luxproj"
    project.write_text("""FormatVersion: 1
Project:
  Name: LuxPhoto
  AssetDirectory: Assets
  AssetRegistry: Assets/AssetRegistry.lzr
  StartScene: Scenes/Noon.luxscene
  AutoSave: false
  SceneRenderer:
    Rendering:
      RenderScaleMode: Scale100
      FixedRenderWidth: 1920
      FixedRenderHeight: 1080
      SMAA: true
    PostFX:
      Bloom:
        Enabled: true
        Intensity: 0.15
        DirtIntensity: 0
      DOF:
        Enabled: false
""", encoding="utf-8", newline="\n")
    shutil.copy2(Path(__file__).with_name("PHOTO_CREDITS.md"), PROJECT / "CREDITS.md")
    print(f'--project "{project}" --scenes {",".join(VIEWS)} --size 1920x1080 --options {OPTIONS}')


if __name__ == "__main__":
    main()

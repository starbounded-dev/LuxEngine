#!/usr/bin/env python3
"""Write a test project for blade grass: a rolling terrain with grass everywhere but a bare path.

    python tests/rendering/make_grass_project.py
    python tests/rendering/golden_run.py --label grass --project bin/LuxGrassProject/LuxGrass.luxproj \\
        --scenes Grass_Close,Grass_Low,Grass_Bare,Grass_Reordered
Grass_Bare is Grass_Close with the grass off, so the difference in their timings is what the grass costs.
The two identical soil layers must render alike on a painted version-1 field. Check with
    python tests/rendering/golden_compare.py bin/golden/grass/Grass_Bare.lximg bin/golden/grass/Grass_Reordered.lximg

Exercise displacement, blade and cutout coverage while sculpting. Check the log for validation warnings as well as errors.
    python tests/rendering/golden_run.py --label sculpt --project bin/LuxGrassProject/LuxGrass.luxproj \\
        --config debug --sync-validation --scenes Grass_Surface --options SculptTerrain=3,MSAA=2

Refined terrain has no meshlets. Compare its ground without moving grass obscuring the displaced cells.
    python tests/rendering/golden_run.py --label mesh-on --project bin/LuxGrassProject/LuxGrass.luxproj --scenes Grass_Displacement,Grass_Surface --options MeshShaders=1,WindTime=1
    python tests/rendering/golden_run.py --label mesh-off --project bin/LuxGrassProject/LuxGrass.luxproj --scenes Grass_Displacement,Grass_Surface --options MeshShaders=0,WindTime=1
    python tests/rendering/golden_run.py --compare mesh-off mesh-on
"""

import math
import re
import shutil
import struct

from make_look_project import ROOT, SAMPLE, Scene, write_material

RESOLUTION, SIZE, MAX_HEIGHT = 1025, 1024.0, 40.0  # wide enough to see the grass run out to 500 m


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


def write_terrain(path, surfaced_path=None, reordered_path=None):
    data = struct.pack("<IIIff", 0x5252544C, 1, RESOLUTION, SIZE, MAX_HEIGHT)
    # ambientCG ground (Editor/Samples/GrassGround/CREDITS.md): meadow soil, the path's dirt, soil again.
    def ref(name):
        text = f"Terrain/Ground/{name}".encode() if name else b"0"
        return struct.pack("<I", len(text)) + text
    soil = ("meadow_soil.jpg", None)
    for albedo, normal in (soil, ("path_dirt.jpg", "path_dirt_normal.jpg"), soil, soil):
        data += ref(albedo) + ref(normal) + struct.pack("<fffff", *((1.0, 1.0, 1.0) if normal else (0.62, 0.56, 0.45)), 0.95, 2.5)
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
    elevation = struct.pack(f"<{len(heights)}H", *heights)
    paint = struct.pack(f"<{len(weights)}I", *weights)
    path.write_bytes(data + elevation + paint)
    if reordered_path:
        # Only move the paint between identical soil slots. World-specific shading on
        # layer 0 would change the colour and normals despite the identical materials.
        reordered = bytearray(paint)
        reordered[0::4], reordered[3::4] = paint[3::4], paint[0::4]
        reordered_path.write_bytes(data + elevation + reordered)
    if surfaced_path:
        # Version 2 has surface references. The editor bakes the displacement grids on load.
        surface = struct.pack("<IIIff", 0x5252544C, 2, RESOLUTION, SIZE, MAX_HEIGHT)
        for name, tile in (("meadow_green", 1.78), ("path_dirt", 2.5), ("meadow_clover", 1.43), ("meadow_straw", 2.07)):
            ext = ".jpg" if name == "path_dirt" else ".png"
            surface += ref(name + ext) + ref(name + "_normal" + ext)
            surface += ref(None if name == "path_dirt" else name + "_rha.png")
            surface += struct.pack("<fffff", 1.0, 1.0, 1.0, 1.0, tile)
        surfaced_path.write_bytes(surface + elevation + paint)


def write_scene(scenes, name, eye, pitch, grass=True, x=4.0, wind=5.0, extra=None, types=(None, "Dry"), terrain="Field"):
    scene = Scene(name)
    scene.sun(32, 120)
    scene.sky()
    scene.add("Terrain", body=f"""    TerrainComponent:
      Terrain: Terrain/{terrain}.lterrain
      BladeGrass: {str(grass).lower()}
{"".join(f"      GrassType{layer}: Grass/{kind}.lgrass{chr(10)}" for layer, kind in zip((1, 3), types) if kind)}""")
    scene.add("Wind", body=f"""    WindComponent:
      Direction: 35
      Speed: {wind}
""")
    if extra:
        extra(scene)
    z = 12.0
    scene.camera((x, height(x, z) + eye, z), (pitch, 0, 0))
    scene.write(scenes)


def pusher(scene, x, z, radius, tracks):
    scene.add("Pusher", (x, height(x, z) + 0.2, z), body=f"""    GrassPusherComponent:
      Radius: {radius}
      Strength: 1
      LeavesTracks: {str(tracks).lower()}
""")


def tracks(scene):
    """Two wheel tracks curving into the meadow, and one large body resting in the grass beside the path."""
    for wheel in (-0.8, 0.8):
        for step in range(70):
            z = 13.0 - 0.2 * step
            pusher(scene, -1.0 + wheel - 0.03 * (13.0 - z) ** 2, z, 0.3, True)
    pusher(scene, 6.0, 8.0, 1.2, False)


def ball(scene):
    """A ball rolled across the meadow in Play: it pushes the grass, which springs back behind it."""
    x, z = -5.0, 6.0
    scene.add("Ball", (x, height(x, z) + 0.65, z), scale=(1.2, 1.2, 1.2), body="""    StaticMeshComponent:
      AssetID: Meshes/Source/Default/Sphere.gltf
      MaterialTable:
        0: Materials/Ball.lmat
      Visible: true
    RigidBodyComponent:
      BodyType: 1
      Mass: 50
      LinearDrag: 0
      AngularDrag: 0
      InitialLinearVelocity: [2, 0, 0]
    SphereColliderComponent:
      Radius: 0.6
""")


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
    shutil.copytree(ROOT / "Editor/Samples/GrassGround", assets / "Terrain/Ground", dirs_exist_ok=True)
    write_terrain(assets / "Terrain/Field.lterrain", surfaced_path=assets / "Terrain/Surfaced.lterrain",
                  reordered_path=assets / "Terrain/Reordered.lterrain")
    shutil.copytree(SAMPLE / "Assets/Meshes/Source/Default", assets / "Meshes/Source/Default", dirs_exist_ok=True)
    (assets / "Materials").mkdir(exist_ok=True)
    write_material(assets / "Materials", "Ball", (0.6, 0.05, 0.03), 0, 0.4)
    (assets / "Grass").mkdir(exist_ok=True)
    (assets / "Grass/Dry.lgrass").write_text(DRY_GRASS, encoding="utf-8", newline="\n")
    for detail in (ROOT / "Editor/Samples/GrassPlants").glob("*_Detail.png"):
        shutil.copy2(detail, assets / "Grass" / detail.name)
    # Scanned CC0 flowers (Editor/Samples/GrassPlants/CREDITS.md).
    shutil.copytree(ROOT / "Editor/Samples/GrassPlants", assets / "Meshes/Source/Plants", dirs_exist_ok=True)
    (assets / "Grass/Flowers.lgrass").write_text("GrassType:\n  Height: 0.35\n  MeshDensity: 1.5\n  Mesh: Meshes/Source/Plants/Wildflowers.gltf\n",
                                                  encoding="utf-8", newline="\n")
    for kind in ("MeadowMix", "ForestFloor"):
        shutil.copy(ROOT / f"Editor/Samples/GrassPlants/{kind}.lgrass", assets / f"Grass/{kind}.lgrass")
    write_scene(scenes, "Grass_Meadow", 1.4, -0.3, types=("MeadowMix", "Dry"))
    write_scene(scenes, "Grass_Forest", 1.4, -0.3, types=("ForestFloor", "Dry"))
    # The flower clump alone and large, through the engine's ordinary mesh path.
    write_scene(scenes, "Grass_Plant", 1.4, -0.6, grass=False, extra=lambda scene: scene.add(
        "Plant", (4.0, height(4.0, 10.6) + 0.1, 10.6), scale=(3.0, 3.0, 3.0), body="""    StaticMeshComponent:
      AssetID: Meshes/Source/Plants/Wildflowers.gltf
      Visible: true
"""))
    write_scene(scenes, "Grass_Flowers", 1.4, -0.2, types=("Flowers", "Dry"))
    write_scene(scenes, "Grass_Close", 1.4, -0.3)
    for high, pitch in ((20, -0.6), (50, -0.7), (150, -0.8)):
        write_scene(scenes, f"Grass_High{high}", high, pitch)
    write_scene(scenes, "Grass_Low", 0.7, -0.08)
    # Grass_Low moved a centimetre: the far field's difference between the two is its shimmer.
    write_scene(scenes, "Grass_Low_Shift", 0.7, -0.08, x=4.01)
    write_scene(scenes, "Grass_Bare", 1.4, -0.3, grass=False)
    write_scene(scenes, "Grass_Reordered", 1.4, -0.3, grass=False, terrain="Reordered")
    write_scene(scenes, "Grass_Surface", 1.4, -0.3, types=("MeadowMix", "Dry"), terrain="Surfaced")
    write_scene(scenes, "Grass_Displacement", 1.4, -0.3, grass=False, terrain="Surfaced")
    # The same field in still air, for what the wind costs.
    write_scene(scenes, "Grass_Calm", 1.4, -0.3, wind=0.0)
    # Higher up, for the far levels.
    write_scene(scenes, "Grass_Far", 7.0, -0.25)
    write_scene(scenes, "Grass_Far_Shift", 7.0, -0.25, x=4.002)
    write_scene(scenes, "Grass_Tracks", 4.0, -0.55, x=1.0, extra=tracks)
    write_scene(scenes, "Grass_Roll", 4.0, -0.55, x=1.0, extra=ball)
    print(f"Wrote {output / 'LuxGrass.luxproj'}")


if __name__ == "__main__":
    main()

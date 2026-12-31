#!/usr/bin/env python3
"""Write a test project for blade grass: a rolling terrain with grass everywhere but a bare path.

    python tests/rendering/make_grass_project.py
    python tests/rendering/golden_run.py --label grass --project bin/LuxGrassProject/LuxGrass.luxproj \\
        --scenes Grass_Close,Grass_Low,Grass_Bare
Grass_Bare is Grass_Close with the grass off, so the difference in their timings is what the grass costs.
"""

import base64
import json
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


def write_gltf(path, parts):
    """A glTF of one mesh: `parts` are (colour, triangles), each triangle three (x, y, z) corners."""
    data, views, accessors, primitives, materials = b"", [], [], [], []

    def add(values, components, kind, extra=None):
        nonlocal data
        blob = struct.pack(f"<{len(values) * components}f", *[c for v in values for c in v])
        views.append({"buffer": 0, "byteOffset": len(data), "byteLength": len(blob)})
        accessors.append({"bufferView": len(views) - 1, "componentType": 5126, "count": len(values), "type": kind, **(extra or {})})
        data += blob
        return len(accessors) - 1

    for colour, triangles in parts:
        points = [p for t in triangles for p in t]
        normals = []
        for a, b, c in triangles:
            u, v = [b[i] - a[i] for i in range(3)], [c[i] - a[i] for i in range(3)]
            n = (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0])
            length = math.sqrt(sum(x * x for x in n)) or 1.0
            normals += [tuple(x / length for x in n)] * 3
        bounds = {"min": [min(p[i] for p in points) for i in range(3)], "max": [max(p[i] for p in points) for i in range(3)]}
        attributes = {"POSITION": add(points, 3, "VEC3", bounds), "NORMAL": add(normals, 3, "VEC3"),
                      "TEXCOORD_0": add([(0.5, 0.5)] * len(points), 2, "VEC2")}
        materials.append({"name": path.stem + str(len(materials)), "doubleSided": True,
                          "pbrMetallicRoughness": {"baseColorFactor": [*colour, 1.0], "metallicFactor": 0, "roughnessFactor": 0.7}})
        primitives.append({"attributes": attributes, "material": len(materials) - 1})
    gltf = {"asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0}],
            "meshes": [{"primitives": primitives}], "materials": materials, "accessors": accessors, "bufferViews": views,
            "buffers": [{"byteLength": len(data), "uri": "data:application/octet-stream;base64," + base64.b64encode(data).decode()}]}
    path.write_text(json.dumps(gltf), encoding="utf-8")


def quad(a, b, c, d):
    return [(a, b, c), (a, c, d)]


def cards(low, high, bottom, middle, turns):
    """Upright diamonds around the axis: a stem, or a plume."""
    triangles = []
    for turn in range(turns):
        x, z = math.cos(math.pi * turn / turns), math.sin(math.pi * turn / turns)
        half = low + 0.4 * (high - low)
        triangles += quad((0, low, 0), (x * middle, half, z * middle), (bottom * x, high, bottom * z), (-x * middle, half, -z * middle))
    return triangles


def write_meshes(folder):
    """A meadow flower and a pampas tuft, written here so that nothing is downloaded."""
    petals = []
    for petal in range(7):
        a, b = 2 * math.pi * petal / 7, 2 * math.pi * (petal + 0.7) / 7
        petals.append(((0, 0.44, 0), (0.07 * math.cos(b), 0.46, 0.07 * math.sin(b)), (0.07 * math.cos(a), 0.46, 0.07 * math.sin(a))))
    write_gltf(folder / "Flower.gltf", [((0.03, 0.09, 0.01), cards(0.0, 0.44, 0.004, 0.008, 2)), ((0.85, 0.82, 0.7), petals)])
    stems, plumes = [], []
    for stem in range(5):
        angle, lean = 2 * math.pi * stem / 5, 0.12 + 0.05 * (stem % 2)
        top = 1.25 + 0.12 * stem % 0.4
        move = lambda p: (p[0] + lean * math.cos(angle) * p[1], p[1], p[2] + lean * math.sin(angle) * p[1])
        stems += [tuple(map(move, t)) for t in cards(0.0, top, 0.004, 0.012, 2)]
        plumes += [tuple(map(move, t)) for t in cards(top - 0.08, top + 0.34, 0.01, 0.065, 3)]
    write_gltf(folder / "Pampas.gltf", [((0.2, 0.17, 0.06), stems), ((0.72, 0.62, 0.45), plumes)])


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


def write_scene(scenes, name, eye, pitch, grass=True, x=4.0, wind=5.0, extra=None, types=(None, "Dry")):
    scene = Scene(name)
    scene.sun(32, 120)
    scene.sky()
    scene.add("Terrain", body=f"""    TerrainComponent:
      Terrain: Terrain/Field.lterrain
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
    write_terrain(assets / "Terrain/Field.lterrain")
    shutil.copytree(SAMPLE / "Assets/Meshes/Source/Default", assets / "Meshes/Source/Default", dirs_exist_ok=True)
    (assets / "Materials").mkdir(exist_ok=True)
    write_material(assets / "Materials", "Ball", (0.6, 0.05, 0.03), 0, 0.4)
    (assets / "Grass").mkdir(exist_ok=True)
    (assets / "Grass/Dry.lgrass").write_text(DRY_GRASS, encoding="utf-8", newline="\n")
    (assets / "Meshes").mkdir(exist_ok=True)
    write_meshes(assets / "Meshes")
    (assets / "Grass/Flowers.lgrass").write_text("GrassType:\n  Height: 0.35\n  MeshDensity: 2.5\n  Mesh: Meshes/Flower.gltf\n",
                                                  encoding="utf-8", newline="\n")
    (assets / "Grass/Pampas.lgrass").write_text(DRY_GRASS + "  MeshDensity: 0.35\n  Mesh: Meshes/Pampas.gltf\n",
                                                 encoding="utf-8", newline="\n")
    write_scene(scenes, "Grass_Flowers", 1.4, -0.2, types=("Flowers", "Pampas"))
    write_scene(scenes, "Grass_Close", 1.4, -0.3)
    write_scene(scenes, "Grass_Low", 0.7, -0.08)
    # Grass_Low moved a centimetre: the far field's difference between the two is its shimmer.
    write_scene(scenes, "Grass_Low_Shift", 0.7, -0.08, x=4.01)
    write_scene(scenes, "Grass_Bare", 1.4, -0.3, grass=False)
    # The same field in still air, for what the wind costs.
    write_scene(scenes, "Grass_Calm", 1.4, -0.3, wind=0.0)
    # Higher up, for the far levels.
    write_scene(scenes, "Grass_Far", 7.0, -0.25)
    write_scene(scenes, "Grass_Tracks", 4.0, -0.55, x=1.0, extra=tracks)
    write_scene(scenes, "Grass_Roll", 4.0, -0.55, x=1.0, extra=ball)
    print(f"Wrote {output / 'LuxGrass.luxproj'}")


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Writes the showcase project: a mountain valley with clouds, fog, lights and particles, in four weathers.

    python tests/rendering/make_showcase_project.py [--output bin/LuxShowcase]
    python tests/rendering/golden_run.py --label showcase --project bin/LuxShowcase/LuxShowcase.luxproj \\
        --scenes Valley,Valley_Rainbow,Valley_Night,Valley_Storm --size 2560x1440

Terrain, sky and layout come from this script (needs numpy). Trees, rocks, plants and ground textures are CC0
scans from Poly Haven, fetched by fetch_showcase_assets.py into bin/showcase-assets and never committed.
"""
import argparse
import shutil
import struct
import subprocess
import sys
from pathlib import Path

import numpy as np

import make_look_project as look
from make_water_project import water

ASSETS = look.ROOT / "bin/showcase-assets"  # fetch_showcase_assets.py

SIZE, RESOLUTION, MAX_HEIGHT = 2048.0, 1025, 500.0
TERRAIN_Y = 0.0
LAKE_Y = 0.5  # fills the basin in heights()
STREAM = [(-60, 5.2, -240), (-55, 3.4, -218), (-49, 1.6, -195), (-43, LAKE_Y, -165)]  # x, water level, z
STREAM_WIDTH = 6.0


def stream_bed(x, z):
    """Height of the channel cut for the stream; 1e9 everywhere else."""
    sx, sy, sz = (np.array(v, dtype=float) for v in zip(*STREAM))
    off = np.abs(x - np.interp(z, sz, sx)) / (STREAM_WIDTH / 2)  # in half widths
    # A rounded bed that starts above the water and drops under it: the stream rises out of the ground in a point.
    depth = np.interp(z, [sz[0] + 4, sz[0] + 30], [-0.2, 1.0])
    return np.where((z >= sz[0]) & (z <= sz[-1]), np.interp(z, sz, sy) - depth + 1.2 * np.minimum(off, 1) ** 2 + 2.0 * np.maximum(off - 1, 0), 1e9)


def value_noise(x, z, seed):
    table = np.random.default_rng(seed).random((256, 256))
    xi, zi = np.floor(x).astype(int), np.floor(z).astype(int)
    fx, fz = x - xi, z - zi
    fx, fz = fx * fx * (3 - 2 * fx), fz * fz * (3 - 2 * fz)

    def at(dx, dz):
        return table[(zi + dz) & 255, (xi + dx) & 255]

    return (at(0, 0) * (1 - fx) + at(1, 0) * fx) * (1 - fz) + (at(0, 1) * (1 - fx) + at(1, 1) * fx) * fz


def heights():
    """Metres above the valley floor: a winding valley towards -z, ridged mountains around it, a basin for a lake."""
    line = np.linspace(-SIZE / 2, SIZE / 2, RESOLUTION)
    x, z = np.meshgrid(line, line)
    # Warp the lookup so that ridges bend instead of following the noise lattice.
    wx = x + 90 * (value_noise(x / 210, z / 210, 1) - 0.5)
    wz = z + 90 * (value_noise(x / 210, z / 210, 2) - 0.5)
    ridges, amplitude, frequency, weight = np.zeros_like(x), 1.0, 1 / 420.0, 1.0
    for octave in range(8):
        n = 1.0 - np.abs(value_noise(wx * frequency, wz * frequency, 10 + octave) * 2 - 1)
        n = n * n * weight
        weight = np.clip(n * 1.8, 0, 1)  # detail gathers on the crests, the gullies stay smooth
        ridges += n * amplitude
        amplitude *= 0.48
        frequency *= 2.07
    ridges /= 1.7
    centre = 90 * np.sin(z / 330.0)
    side = np.clip((np.abs(x - centre) - 70) / 520, 0, 1)
    side = side * side * (3 - 2 * side)
    rolling = 9 * value_noise(x / 75, z / 75, 3) + 0.8 * value_noise(x / 19, z / 19, 4)
    basin = 14 * np.exp(-(((x - centre) / 75) ** 2 + ((z + 120) / 130) ** 2))
    h = np.clip(6 + rolling - basin + side * (40 + 330 * ridges), -20, MAX_HEIGHT * 0.74)
    return np.minimum(h, stream_bed(x, z)), x, z


def write_terrain(path, layers):
    h, x, z = heights()
    dz, dx = np.gradient(h, SIZE / (RESOLUTION - 1))
    slope = np.sqrt(dx * dx + dz * dz)
    patch = value_noise(x / 34, z / 34, 5)
    rock = np.clip((slope - 0.55 + 0.25 * (patch - 0.5)) * 4, 0, 1)
    snow = np.clip((h - 205 + 60 * (patch - 0.5)) / 45, 0, 1) * np.clip((1.25 - slope) * 3, 0, 1)
    mud = np.clip((2 - h) / 3, 0, 1)
    rock, mud = rock * (1 - snow), mud * (1 - snow) * (1 - rock)
    ground = np.clip(1 - rock - snow - mud, 0, 1)
    weights = sum((np.round(w * 255).astype(np.uint32) << (8 * i)) for i, w in enumerate((ground, rock, mud, snow)))
    stored = np.round(np.clip(0.25 + h / MAX_HEIGHT, 0, 1) * 65535).astype(np.uint16)  # 0.25 is height zero

    data = struct.pack("<IIIff", 0x5252544C, 1, RESOLUTION, SIZE, MAX_HEIGHT)
    for albedo, normal, tint, roughness, tile in layers:
        for reference in (albedo, normal):
            data += struct.pack("<I", len(reference)) + reference.encode()
        data += struct.pack("<fffff", *tint, roughness, tile)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data + stored.tobytes() + weights.astype(np.uint32).tobytes())
    return lambda px, pz: float(h[int(round((pz / SIZE + 0.5) * (RESOLUTION - 1))), int(round((px / SIZE + 0.5) * (RESOLUTION - 1)))])


def place(scene, tag, model, position, scale, yaw, tilt=(0.0, 0.0)):
    model = model.replace(":whole", "")
    scene.add(tag, position, (tilt[0], yaw, tilt[1]), (scale, scale, scale), f"""    StaticMeshComponent:
      AssetID: PolyHaven/{model.rsplit(":", 1)[0]}/{model.replace(":", "_")}.gltf
      Visible: true
""")


def scatter(scene, height, rng, tag, models, count, area, scale, sink=0.0, keep=lambda x, z, y: True, gap=0.0, far=None):
    """Places `count` copies at random in `area` (x0, x1, z0, z1) on ground that is dry, not steep and not crowded."""
    placed, taken = 0, []
    variants = [f"{model}:{v.stem.rsplit('_', 1)[1]}" for model in models for v in sorted(ASSETS.glob(f"{model}/{model}_[0-9]*.gltf"))]
    for _ in range(count * 30):
        if placed == count:
            return
        x, z = rng.uniform(area[0], area[1]), rng.uniform(area[2], area[3])
        y = height(x, z)
        slope = np.hypot(height(x + 2, z) - height(x - 2, z), height(x, z + 2) - height(x, z - 2)) / 4
        bed = stream_bed(x, z)
        if y < 1.2 or slope > 0.65 or (bed < 1e8 and y < bed + 1.3) or not keep(x, z, y):
            continue
        if any((x - a) ** 2 + (z - b) ** 2 < gap * gap for a, b in taken):
            continue
        taken.append((x, z))
        size = rng.uniform(*scale)
        variant = variants[int(rng.integers(len(variants)))]
        if far is not None and np.hypot(x - EYE_X, z - EYE_Z) > far:  # the light copy, see thin() in the fetch script
            variant = variant.replace(":", ":far_")
        place(scene, f"{tag} {placed}", variant, (x, y - sink * size, z), size, rng.uniform(0, 6.283))
        placed += 1


EYE_X, EYE_Z = 4.0, 34.0


def vegetation(scene, height):
    rng = np.random.default_rng(7)
    camp = (-9.0, 8.0)

    def clear(x, z, y):
        """Leaves the view down the valley and the camp open."""
        ahead = EYE_Z - z
        in_view = -6 < ahead < 260 and abs(x - EYE_X) < 13 + max(ahead, 0) * 0.22
        return not in_view and (x - camp[0]) ** 2 + (z - camp[1]) ** 2 > 36

    trees = ["pine_sapling_small", "fir_sapling"]
    scatter(scene, height, rng, "Near tree", trees, 160, (-75, 80, -90, 30), (5.0, 10.0), 0.02, clear, 4.0, far=70)
    scatter(scene, height, rng, "Tree", trees, 1800, (-260, 260, -520, 60), (6.0, 12.0), 0.02,
            lambda x, z, y: clear(x, z, y) and y < 90, 5.0, far=70)
    rocks = ["rock_moss_set_01", "rock_moss_set_02"]
    scatter(scene, height, rng, "Rocks", rocks, 40, (-60, 60, -150, 40), (0.5, 1.6), 0.25, clear, 6.0)
    scatter(scene, height, rng, "Boulder", ["boulder_01"], 30, (-90, 90, -200, 40), (0.8, 3.5), 0.25, clear, 5.0)
    scatter(scene, height, rng, "Grass", ["grass_medium_01"], 7000, (EYE_X - 24, EYE_X + 24, EYE_Z - 40, EYE_Z + 2), (3.0, 5.2), 0.04,
            lambda x, z, y: (x - camp[0]) ** 2 + (z - camp[1]) ** 2 > 6)
    scatter(scene, height, rng, "Fern", ["fern_02"], 220, (EYE_X - 20, EYE_X + 20, EYE_Z - 30, EYE_Z), (0.8, 1.5), 0.0,
            lambda x, z, y: (x - camp[0]) ** 2 + (z - camp[1]) ** 2 > 9, 1.2)
    # Further out: bigger tufts and young firs, so the valley floor stays grown over into the distance.
    camp_clear = lambda x, z, y: (x - camp[0]) ** 2 + (z - camp[1]) ** 2 > 36
    scatter(scene, height, rng, "Meadow", ["grass_medium_01"], 7000, (-65, 75, -200, -4), (5.0, 8.5), 0.04, camp_clear)
    scatter(scene, height, rng, "Young fir", ["fir_sapling"], 110, (-70, 80, -260, -10), (1.2, 3.0), 0.02, camp_clear, 7.0)
    scatter(scene, height, rng, "Meadow rock", rocks, 35, (-50, 55, -200, -5), (0.6, 2.0), 0.3, camp_clear, 8.0)
    place(scene, "Fallen trunk", "dead_tree_trunk:0", (-3.0, height(-3, 20) + 0.15, 20), 1.6, 0.5)
    place(scene, "Stump", "tree_stump_01:0", (-11.0, height(-11, 11) - 0.05, 11), 1.2, 2.1)
    place(scene, "Foreground rock", "boulder_01:0", (9.0, height(9, 18) - 0.3, 18), 1.8, 1.1)
    # A ring of stones and two logs around the fire.
    for i in range(9):
        a = i / 9 * 6.283
        x, z = camp[0] + 0.85 * np.cos(a), camp[1] + 0.85 * np.sin(a)
        place(scene, f"Fire stone {i}", "boulder_01:0", (x, height(x, z) - 0.06, z), float(rng.uniform(0.25, 0.38)), float(a))
    for i, (angle, lift) in enumerate(((0.4, 0.12), (2.0, 0.2))):
        place(scene, f"Fire log {i}", "dead_tree_trunk:0", (camp[0], height(*camp) + lift, camp[1]), 0.42, angle)
    lantern = (camp[0] + 2.2, height(camp[0] + 2.2, camp[1] + 2.0), camp[1] + 2.0)
    place(scene, "Lantern", "Lantern_01:whole", lantern, 2.0, 0.4)
    scene.add("Lantern light", (lantern[0], lantern[1] + 0.45, lantern[2]), body="""    PointLightComponent:
      Radiance: [1, 0.62, 0.3]
      Intensity: 12
      Radius: 7
      CastsShadows: false
""")
    return camp


# Each scene is the same valley in other weather: sun (elevation, yaw), cloud cover, extra fog settings.
# The day keeps the low clouds only: the higher layers read as streaks against a clear sky.
VARIANTS = {
    "Valley": ((27, 58), (0.1, 0.4), ()),
    "Valley_Rainbow": ((16, 14), (0.2, 0.5), ("WaterDroplets: 1", "Density: 0.004", "HeightFalloff: 0.008")),
    "Valley_Night": ((21, 164), (0.0, 0.12), ("Density: 0.001",)),
    "Valley_Storm": ((24, 58), (0.7, 0.95), ("RainDensity: 0.0012", "RainHeight: 700", "Density: 0.004", "HeightFalloff: 0.008")),
}


def valley(height, name):
    sun, coverage, weather = VARIANTS[name]
    scene = look.Scene(name)
    scene.sun(*sun)
    if name == "Valley_Night":  # moonlight: a weak blue light standing in for the sun
        scene.parts[-1] = scene.parts[-1].replace("Intensity: 9.4248", "Intensity: 0.6").replace("[1, 0.95, 0.88]", "[0.45, 0.6, 1]")
    scene.parts[-1] = scene.parts[-1].replace("[1, 0.95, 0.88]", "[1, 0.82, 0.6]")  # a low, warm sun
    scene.sky()
    if name == "Valley_Night":
        scene.parts[-1] = scene.parts[-1].replace("Intensity: 1\n", "Intensity: 0.4\n      Stars: 1.2\n      MoonSize: 2.2\n")
    scene.add("Terrain", (0, TERRAIN_Y, 0), body="""    TerrainComponent:
      Terrain: Terrain/Valley.lterrain
""")
    calm = {"WaveHeight": 0.06, "WaveLength": 7, "Roughness": 0.04, "Clarity": 3}
    water(scene, (-33, LAKE_Y, -118), (100, 150), Shape=1, **calm)
    water(scene, STREAM[0], children=STREAM, RiverWidth=STREAM_WIDTH, FlowSpeed=1.2, **calm)
    upper = "" if name == "Valley" else """      Middle:
        Enabled: true
        CoverageMin: 0.0
        CoverageMax: 0.2
      High:
        Enabled: true
        CoverageMin: 0.2
        CoverageMax: 0.55
"""
    scene.add("Clouds", body=f"""    CloudLayerComponent:
      Seed: 11
      ShadowDensityScale: 0.2
      Enabled: true
      Low:
        Enabled: true
        CoverageMin: {coverage[0]}
        CoverageMax: {coverage[1]}
{upper}""")
    # A sculpted cumulus of its own, over the far end of the valley.
    scene.add("Hero cloud", (-230, 330, -900), body="""    VolumetricCloudComponent:
      Seed: 4
      EllipsoidCount: 40
      Extents: [200, 90, 130]
      Softness: 0.3
      Erosion: 0.55
      NoiseScale: 70
      Wind: [3, 0, 1]
""")
    cx, cz = vegetation(scene, height)
    scene.add("Camp smoke", (cx, height(cx, cz) + 4.5, cz), body="""    FogVolumeComponent:
      Shape: 1
      Blend: 0
      Size: [2.5, 9, 2.5]
      Albedo: [0.75, 0.74, 0.72]
      Density: 0.14
      Softness: 0.7
      NoiseStrength: 1
      NoiseScale: 1.2
""")
    scene.add("Campfire", (cx, height(cx, cz) + 0.7, cz), body="""    PointLightComponent:
      Radiance: [1, 0.48, 0.16]
      Intensity: 70
      Radius: 18
      CastsShadows: true
""")
    scene.add("Embers", (cx, height(cx, cz) + 0.5, cz), body="""    ParticleSystemComponent:
      Seed: 3
      PreviewInEditor: true
      Looping: true
      Duration: 5
      Prewarm: true
      Rate: 45
      MaxParticles: 200
      Lifetime: [1.2, 2.8]
      Speed: [0.8, 1.8]
      Size: [0.025, 0.06]
      Shape: 0
      ConeAngle: 14
      Radius: 0.3
      Gravity: [0.15, 0.35, 0]
      Drag: 0.3
      WorldSpace: true
      StartColor: [1, 0.55, 0.15, 1]
      ColorOverLife:
        - [0, 6, 4, 2, 1]
        - [1, 2, 0.6, 0.2, 0]
      Blend: 1
""")
    if name == "Valley_Storm":
        # Rain: drops with trails, falling from a box ahead of the camera (turned over, so they leave downwards).
        scene.add("Rain", (EYE_X, height(EYE_X, EYE_Z) + 18, EYE_Z - 22), (3.14159265, 0, 0), body="""    ParticleSystemComponent:
      Seed: 9
      PreviewInEditor: true
      Looping: true
      Duration: 5
      Prewarm: true
      Rate: 9000
      MaxParticles: 16000
      Lifetime: [1.5, 1.7]
      Speed: [11, 13]
      Size: [0.012, 0.018]
      Shape: 2
      BoxSize: [56, 1, 48]
      TrailLength: 0.05
      WorldSpace: true
      StartColor: [0.72, 0.78, 0.9, 0.45]
      Blend: 0
""")
        # A strike every few seconds. For a still picture, set Interval 0.1 and Duration 0.1 so one is always lit.
        scene.add("Lightning", (-70, 130, -340), body="""    LightningComponent:
      Intensity: 30000
      Radius: 1500
      BoltLength: 135
      Interval: 6
      Duration: 0.7
""")
    scene.add("Camera", (EYE_X, height(EYE_X, EYE_Z) + 6.5, EYE_Z), (-0.07, 0.04, 0), body="""    CameraComponent:
      Camera:
        ProjectionType: 0
        PerspectiveFOV: 58
        PerspectiveNear: 0.2
        PerspectiveFar: 6000
        OrthographicSize: 10
        OrthographicNear: -1
        OrthographicFar: 1
      Primary: true
""")
    fog = ("Density: 0.0005", "HeightFalloff: 0.03", "Distance: 220", "FarDistance: 5000", "Anisotropy: 0.65",
           "MapDensity: 0.012", "MapHeight: 9", "MapFalloff: 5", "MapScale: 140", "MapCoverage: 0.45",
           "MapFollowsTerrain: false", "AerialPerspective: 4", "NoiseStrength: 0.6", "NoiseScale: 14")
    fog = dict(line.split(": ") for line in fog + weather)
    head = f"FormatVersion: 1\nScene: {name}\nPostProcess:\n  VolumetricFog:\n    Enabled: true\n"
    return head + "".join(f"    {key}: {value}\n" for key, value in fog.items()) + "Entities:\n" + "".join(scene.parts)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--output", type=Path, default=look.ROOT / "bin/LuxShowcase")
    args = parser.parse_args()
    subprocess.run([sys.executable, str(Path(look.__file__)), "--output", str(args.output)], check=True)
    if not (ASSETS / "CREDITS.md").exists():
        subprocess.run([sys.executable, str(Path(__file__).with_name("fetch_showcase_assets.py"))], check=True)
    shutil.copytree(ASSETS, args.output / "Assets/PolyHaven", dirs_exist_ok=True)

    def layer(name, roughness, tile, tint=(1.0, 1.0, 1.0)):
        return (f"PolyHaven/{name}/{name}_diff.jpg", "0", tint, roughness, tile)

    layers = [layer("forrest_ground_01", 0.98, 5.0, (0.85, 0.92, 0.72)), layer("rock_face_03", 0.9, 22.0),
              layer("brown_mud_leaves_01", 0.85, 4.0, (0.55, 0.47, 0.4)), layer("snow_02", 0.7, 9.0)]
    height = write_terrain(args.output / "Assets/Terrain/Valley.lterrain", layers)
    # The look project is only the base: make it open on the valley and drop its test scenes.
    project = (args.output / "LuxLook.luxproj").read_text(encoding="utf-8")
    project = project.replace("Name: LuxLook", "Name: LuxShowcase").replace("Scenes/Look_Noon.luxscene", "Scenes/Valley.luxscene")
    (args.output / "LuxShowcase.luxproj").write_text(project, encoding="utf-8", newline="\n")
    (args.output / "LuxLook.luxproj").unlink()
    for scene in (args.output / "Assets/Scenes").glob("Look_*.luxscene"):
        scene.unlink()
    for name in VARIANTS:
        (args.output / "Assets/Scenes" / f"{name}.luxscene").write_text(valley(height, name), encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main()

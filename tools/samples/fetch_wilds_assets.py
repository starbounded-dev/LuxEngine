#!/usr/bin/env python3
"""Downloads the Wilds sample's scanned materials (all CC0): the surfaces (ground, rock, snow, road, bark) from
ambientCG (https://docs.ambientcg.com/license), the plants and models from Poly Haven (https://polyhaven.com/license).
Makes the plant pictures from them.

    python tools/samples/fetch_wilds_assets.py [--project <project folder>]

Needs Pillow and numpy. About 270 MB is downloaded into bin/wilds-assets; what the engine reads goes into
<project>/Assets/World, which git ignores. The engine uses whichever of these files a project has.
"""
import argparse
import hashlib
import json
import random
import struct
import urllib.request
import zipfile
from pathlib import Path

import numpy as np
from PIL import Image, ImageFilter

ROOT = Path(__file__).resolve().parents[2]
CACHE = ROOT / "bin/wilds-assets"
# file in Assets/World -> (ambientCG download, SHA-256, with a normal map as _n)
SURFACES = {
    "ground": ("Ground037_1K-JPG", "4e69db2b7251b1736fa70fe6fe4ab80d64bd220117dd5dd4c7caaead51c2574e", True),
    "cliff": ("Rock051_1K-JPG", "036c5c18beb3c63cca9411c898d3a42a6a0dd923b5672ee35b021cd81b888aa9", True),
    "floor": ("Ground048_1K-JPG", "3decfdd20e6c8f8c1ff02840cbd336922fca678e23987111af4bebb0a7a89c96", True),
    "snow": ("Snow006_1K-JPG", "442ff74e547014523aaa7a4579ba6bf3e61992644e44a8cb539dd430cda1a321", True),
    "asphalt": ("Asphalt026C_2K-JPG", "957e37e07fa7631c4172fadb2445c0a75ac39b80595b9b7813e81ee0e121eebb", False),
    "stone": ("Rock051_2K-JPG", "3494755ee283b120a62e1adf1c46b00aad1436ed21c48882dffb9654e7830d64", False),
    "bark": ("Bark014_2K-JPG", "2ae21b265b55512521b0c1f161ebaa5bbc9867d8e47327974027d38fb711d7eb", True),
}
# Colour corrections, red green blue: the road scan is nearly black, the rock reads blue under an overcast sky.
GAINS = {"asphalt": (1.7, 1.7, 1.7), "cliff": (1.12, 1.0, 0.82), "stone": (1.12, 1.0, 0.82)}
# name in Assets/World -> (model, end of the node's name or "" for the first, size factor, leaves to cut out)
SCANS = {
    "log": ("dead_tree_trunk", "", 2.0, False), "rock": ("rock_moss_set_01", "rock03", 1.2, False),
    "fern": ("fern_02", "_a", 1.5, True), "bush": ("shrub_03", "_a", 2.5, True),
    "weed": ("weed_plant_02", "_a_LOD0", 1.3, True), "branches": ("dry_branches_medium_01", "_a", 1.0, False),
}
USED = sorted({*(scan[0] for scan in SCANS.values()), "fir_sapling", "grass_medium_01", "island_tree_02"})


def fetch(url):
    request = urllib.request.Request(url, headers={"User-Agent": "luxengine-samples/1.0"})
    with urllib.request.urlopen(request, timeout=600) as response:
        return response.read()


def download(entry, relative):
    path = (CACHE / relative).resolve()
    if not path.is_relative_to(CACHE.resolve()):
        raise ValueError(f"path escapes the download folder: {relative}")
    if not entry["url"].startswith("https://dl.polyhaven.org/"):
        raise ValueError(f"unexpected host: {entry['url']}")
    if not (path.exists() and hashlib.md5(path.read_bytes()).hexdigest() == entry["md5"]):
        data = fetch(entry["url"])
        if hashlib.md5(data).hexdigest() != entry["md5"]:
            raise ValueError(f"checksum mismatch: {entry['url']}")
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
    return path


def surface(name, download_name, digest, normal, folder):
    path = CACHE / f"{download_name}.zip"
    if not (path.exists() and hashlib.sha256(path.read_bytes()).hexdigest() == digest):
        data = fetch(f"https://ambientcg.com/get?file={download_name}.zip")
        if hashlib.sha256(data).hexdigest() != digest:
            raise ValueError(f"checksum mismatch: {download_name}")
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
    with zipfile.ZipFile(path) as archive:
        for kind, suffix in (("Color", ""), ("NormalGL", "_n"))[: 2 if normal else 1]:
            (folder / f"{name}{suffix}.jpg").write_bytes(archive.read(f"{download_name}_{kind}.jpg"))
        if name in ("ground", "cliff", "floor", "snow"):
            (folder / f"{name}_h.jpg").write_bytes(archive.read(f"{download_name}_Displacement.jpg"))
    if name in GAINS:
        picture = Image.open(folder / f"{name}.jpg").convert("RGB")
        channels = [channel.point(lambda v, gain=gain: min(255, int(v * gain))) for channel, gain in zip(picture.split(), GAINS[name])]
        Image.merge("RGB", channels).save(folder / f"{name}.jpg", quality=92)


def files_of(asset):
    return json.loads(fetch(f"https://api.polyhaven.com/files/{asset}"))


def picture(files, key, name):
    entry = files[key]["1k"]
    entry = entry.get("png") or entry["jpg"]
    path = download(entry, f"{name}.{entry['url'].rsplit('.', 1)[1]}")
    return np.asarray(Image.open(path).convert("RGB"), np.float32) / 255


def cutout(colour, alpha):
    rgba = np.dstack([colour, alpha[..., 0]])
    # Carry the colour into the cut-away texels, so that mipmaps do not darken the edges.
    rgba[..., :3][rgba[..., 3] < 0.5] = rgba[..., :3][rgba[..., 3] >= 0.5].mean(0)
    return Image.fromarray((rgba.clip(0, 1) * 255).astype(np.uint8), "RGBA")


def crop(image, x0, y0, x1, y1):
    return image.crop((int(x0 * image.width), int(y0 * image.height), int(x1 * image.width), int(y1 * image.height)))


def spruce_branch():
    """One branch of the scanned fir seen from above, stem at the left."""
    files = files_of("fir_sapling")
    gltf = files["gltf"]["1k"]["gltf"]
    model = download(gltf, "fir/fir_sapling.gltf")
    for relative, entry in gltf["include"].items():
        download(entry, f"fir/{relative}")
    document = json.loads(model.read_text())
    blob = (model.parent / document["buffers"][0]["uri"]).read_bytes()

    def read(index):
        accessor = document["accessors"][index]
        view = document["bufferViews"][accessor["bufferView"]]
        kind = {5126: np.float32, 5125: np.uint32, 5123: np.uint16}[accessor["componentType"]]
        width = {"SCALAR": 1, "VEC2": 2, "VEC3": 3}[accessor["type"]]
        offset = view.get("byteOffset", 0) + accessor.get("byteOffset", 0)
        return np.frombuffer(blob, kind, accessor["count"] * width, offset).reshape(-1, width)

    primitive = next(p for p in document["meshes"][0]["primitives"]
                     if "twig" in document["materials"][p["material"]]["name"])
    triangles = read(primitive["indices"]).reshape(-1, 3).astype(int)
    positions = read(primitive["attributes"]["POSITION"])[triangles]
    uvs = read(primitive["attributes"]["TEXCOORD_0"])[triangles]
    colour, alpha = picture(files, "twigs_diff", "fir_twigs"), picture(files, "twigs_alpha", "fir_twigs_alpha")[..., 0]

    low, high = positions.reshape(-1, 3).min(0), positions.reshape(-1, 3).max(0)
    centre = positions.mean(1)
    height = high[1] - low[1]
    keep = ((centre[:, 1] > low[1] + 0.22 * height) & (centre[:, 1] < low[1] + 0.45 * height)
            & (np.abs(np.arctan2(centre[:, 2], centre[:, 0])) < 0.55))
    positions, uvs = positions[keep], uvs[keep]
    reach = np.percentile(positions.mean(1)[:, 0], 99.5)

    # A small orthographic renderer, at twice the size for smooth edges.
    width, rows = 2048, 1024
    x = positions[:, :, 0] / reach * width
    y = (0.5 - positions[:, :, 2] / (reach * 0.62)) * rows
    z = positions[:, :, 1]
    rgb = np.zeros((rows, width, 3), np.float32)
    covered = np.zeros((rows, width), bool)
    depth = np.full((rows, width), -1.0e9)
    for t in range(len(positions)):
        x0, x1 = max(int(x[t].min()), 0), min(int(x[t].max()) + 1, width)
        y0, y1 = max(int(y[t].min()), 0), min(int(y[t].max()) + 1, rows)
        area = (x[t, 1] - x[t, 0]) * (y[t, 2] - y[t, 0]) - (y[t, 1] - y[t, 0]) * (x[t, 2] - x[t, 0])
        if x0 >= x1 or y0 >= y1 or abs(area) < 1e-9:
            continue
        gx, gy = np.meshgrid(np.arange(x0, x1) + 0.5, np.arange(y0, y1) + 0.5)

        def edge(i, j):
            return ((x[t, j] - x[t, i]) * (gy - y[t, i]) - (y[t, j] - y[t, i]) * (gx - x[t, i])) / area

        w0, w1 = edge(1, 2), edge(2, 0)
        w2 = 1 - w0 - w1
        inside = (w0 >= 0) & (w1 >= 0) & (w2 >= 0)
        if not inside.any():
            continue
        over = w0 * z[t, 0] + w1 * z[t, 1] + w2 * z[t, 2]
        uv = w0[..., None] * uvs[t, 0] + w1[..., None] * uvs[t, 1] + w2[..., None] * uvs[t, 2]
        rows_, columns = colour.shape[:2]
        u = (uv[..., 0] % 1 * columns).astype(int) % columns
        v = (uv[..., 1] % 1 * rows_).astype(int) % rows_
        win = inside & (alpha[v, u] > 0.5) & (over > depth[y0:y1, x0:x1])
        depth[y0:y1, x0:x1][win] = over[win]
        rgb[y0:y1, x0:x1][win] = colour[v, u][win]
        covered[y0:y1, x0:x1][win] = True
    image = np.dstack([rgb * covered[..., None], covered]).reshape(512, 2, 1024, 2, 4).mean((1, 3))
    image[..., :3] /= np.maximum(image[..., 3:], 1e-3)
    return bough(cutout(image[..., :3], image[..., 3:]))


def bough(branch):
    """A full spruce bough, stem at the left: the branch's outer twigs laid over one another, widest near the
    trunk. One scanned branch alone covers a third of a card and leaves the trunk bare."""
    twig = crop(branch, 0.35, 0.0, 1.0, 1.0)
    out = Image.new("RGBA", (1024, 512), branch.getpixel((0, 0))[:3] + (0,))
    height = np.zeros((512, 1024), np.float32)  # how the twigs lie over one another, for the normal map
    choice = random.Random(5)
    for k in range(20):
        t = k / 20
        side = 1 if k % 2 else -1
        length = int(400 * (1 - 0.55 * t) * choice.uniform(0.85, 1.15))
        piece = twig.resize((length, max(length * twig.height // twig.width, 1)), Image.BICUBIC)
        angle = side * choice.uniform(20, 55) * (1 - t)
        piece = piece.rotate(angle, expand=True, resample=Image.BICUBIC)
        # Where the piece's stem end lands on the bough's axis.
        x, y = int(20 + t * 680), 256
        dx = int(np.cos(np.radians(angle)) * length / 2)
        dy = int(-np.sin(np.radians(angle)) * length / 2)
        shade = choice.uniform(0.7, 1.05) * (0.75 + 0.25 * t)  # darker deep inside the crown
        pixels = np.asarray(piece, np.float32).copy()
        pixels[..., :3] *= shade
        piece = Image.fromarray(pixels.clip(0, 255).astype(np.uint8), "RGBA")
        at = (x + dx - piece.width // 2, y + dy - piece.height // 2)
        layer = Image.new("RGBA", out.size, (0, 0, 0, 0))
        layer.paste(piece, at)
        out.alpha_composite(layer)
        # Each twig is a low ridge on top of the ones before, tipped to one side.
        cover = np.asarray(layer.getchannel("A").filter(ImageFilter.GaussianBlur(5)), np.float32) / 255
        tilt = choice.uniform(-0.05, 0.05) * (np.arange(512, dtype=np.float32)[:, None] - y - dy)
        height = np.where(cover > 0.15, 6 + 14 * cover + tilt, height)
    tip = twig.resize((340, 340 * twig.height // twig.width), Image.BICUBIC)
    layer = Image.new("RGBA", out.size, (0, 0, 0, 0))
    layer.paste(tip, (1024 - tip.width, 256 - tip.height // 2))
    out.alpha_composite(layer)
    pixels = np.asarray(out, np.float32) / 255
    # Fine needles: the picture's own light and dark.
    height += pixels[..., :3].mean(2) * 14
    height = np.asarray(Image.fromarray((height * 6).clip(0, 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(1.2)), np.float32) / 6
    down, across = np.gradient(height)
    normal = np.dstack([-across * 0.6, down * 0.6, np.ones_like(height)])
    normal /= np.linalg.norm(normal, axis=2, keepdims=True)
    relief = Image.fromarray(((normal * 0.5 + 0.5) * 255).astype(np.uint8), "RGB")
    return cutout(pixels[..., :3].copy(), pixels[..., 3:]), relief


def scanned(asset, colour="Diffuse", alpha="Alpha"):
    files = files_of(asset)
    return cutout(picture(files, colour, f"{asset}_colour"), picture(files, alpha, f"{asset}_alpha"))


def leaf_spray():
    atlas = scanned("island_tree_02", "leaves_diff", "leaves_alpha")
    boxes = [(0.015, 0.02, 0.135, 0.40), (0.16, 0.02, 0.32, 0.40), (0.36, 0.02, 0.47, 0.40),
             (0.52, 0.02, 0.65, 0.40), (0.69, 0.02, 0.82, 0.40)]
    leaves = [crop(atlas, *box) for box in boxes]
    choice = random.Random(3)
    spray = Image.new("RGBA", (512, 512), (80, 100, 40, 0))
    for _ in range(150):
        leaf = choice.choice(leaves)
        size = choice.uniform(0.5, 0.75)
        leaf = leaf.resize((max(int(leaf.width * size * 0.5), 1), max(int(leaf.height * size * 0.5), 1)))
        leaf = leaf.rotate(choice.uniform(0, 360), expand=True, resample=Image.BICUBIC)
        angle, reach = choice.uniform(0, 6.2832), 215 * choice.random() ** 0.5
        at = (int(256 + reach * np.cos(angle) - leaf.width / 2), int(256 + reach * np.sin(angle) - leaf.height / 2))
        spray.alpha_composite(leaf, (max(at[0], 0), max(at[1], 0)))
    return spray


def scan(name, asset, node, size, leaves, folder):
    """A scanned model as <name>.mesh (counts, then position, normal and uv per vertex, then indices) and pictures."""
    files = files_of(asset)
    gltf = files["gltf"]["1k"]["gltf"]
    model = download(gltf, f"{asset}/model.gltf")
    for relative, entry in gltf["include"].items():
        download(entry, f"{asset}/{relative}")
    document = json.loads(model.read_text())
    blob = (model.parent / document["buffers"][0]["uri"]).read_bytes()

    def read(index):
        accessor = document["accessors"][index]
        view = document["bufferViews"][accessor["bufferView"]]
        kind = {5126: np.float32, 5125: np.uint32, 5123: np.uint16}[accessor["componentType"]]
        width = {"SCALAR": 1, "VEC2": 2, "VEC3": 3}[accessor["type"]]
        offset = view.get("byteOffset", 0) + accessor.get("byteOffset", 0)
        return np.frombuffer(blob, kind, accessor["count"] * width, offset).reshape(-1, width)

    chosen = next(n for n in document["nodes"] if "mesh" in n and n.get("name", "").endswith(node))
    primitive = document["meshes"][chosen["mesh"]]["primitives"][0]
    positions = read(primitive["attributes"]["POSITION"]).astype(np.float64) * chosen.get("scale", [1, 1, 1])
    normals = read(primitive["attributes"]["NORMAL"]).astype(np.float64)
    x, y, z, w = chosen.get("rotation", [0, 0, 0, 1])
    turn = np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                     [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                     [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])
    positions, normals = positions @ turn.T, normals @ turn.T
    low, high = positions.min(0), positions.max(0)
    positions = (positions - [(low[0] + high[0]) / 2, low[1], (low[2] + high[2]) / 2]) * size
    uvs = read(primitive["attributes"]["TEXCOORD_0"]).astype(np.float64).copy()
    uvs[:, 1] = 1 - uvs[:, 1]  # the mesh shaders sample at 1 - v
    indices = read(primitive["indices"]).astype(np.uint32).ravel()
    vertices = np.hstack([positions, normals, uvs]).astype("<f4")
    (folder / f"{name}.mesh").write_bytes(b"LXM1" + struct.pack("<II", len(vertices), len(indices))
                                          + vertices.tobytes() + indices.astype("<u4").tobytes())

    material = document["materials"][primitive["material"]]

    def image(slot):
        source = document["textures"][slot["index"]]["source"]
        return model.parent / document["images"][source]["uri"]

    colour = image(material["pbrMetallicRoughness"]["baseColorTexture"])
    if leaves:
        rgb = np.asarray(Image.open(colour).convert("RGB"), np.float32) / 255
        cutout(rgb, picture(files, "Alpha", f"{asset}_alpha")).save(folder / f"{name}.png")
    else:
        Image.open(colour).convert("RGB").save(folder / f"{name}.jpg", quality=92)
    Image.open(image(material["normalTexture"])).convert("RGB").save(folder / f"{name}_n.jpg", quality=92)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--project", type=Path, default=ROOT / "Editor/Samples/Wilds")
    folder = parser.parse_args().project / "Assets/World"
    folder.mkdir(parents=True, exist_ok=True)
    for name, (download_name, digest, normal) in SURFACES.items():
        surface(name, download_name, digest, normal, folder)
        print(name, flush=True)
    for image, name in zip(spruce_branch(), ("spruce.png", "spruce_n.png")):
        image.save(folder / name)
    leaf_spray().save(folder / "leaves.png")
    crop(scanned("grass_medium_01"), 0.19, 0.758, 0.49, 0.892).save(folder / "grass.png")
    for name, (asset, node, size, leaves) in SCANS.items():
        scan(name, asset, node, size, leaves, folder)
        print(name, flush=True)

    credits = ["# Wilds materials", "", "All CC0.", "", "Surfaces from [ambientCG](https://ambientcg.com): https://docs.ambientcg.com/license", ""]
    for asset in sorted({download_name.split("_")[0] for download_name, _, _ in SURFACES.values()}):
        credits.append(f"- [{asset}](https://ambientcg.com/a/{asset})")
    credits += ["", "Plants and models from [Poly Haven](https://polyhaven.com): https://polyhaven.com/license", ""]
    for asset in USED:
        info = json.loads(fetch(f"https://api.polyhaven.com/info/{asset}"))
        credits.append(f"- [{info['name']}](https://polyhaven.com/a/{asset}) by {', '.join(info['authors'])}")
    (folder / "CREDITS.md").write_text("\n".join(credits) + "\n", encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main()

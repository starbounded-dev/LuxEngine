#!/usr/bin/env python3
"""Downloads the showcase scene's scanned assets from Poly Haven (all CC0, https://polyhaven.com/license).

    python tests/rendering/fetch_showcase_assets.py [--output bin/showcase-assets]

Writes CREDITS.md beside them. Nothing is committed: about 120 MB.
"""
import argparse
import hashlib
import json
import urllib.request
from pathlib import Path

MODELS = ["pine_sapling_small", "fir_sapling", "rock_moss_set_01", "rock_moss_set_02", "boulder_01",
          "grass_medium_01", "fern_02", "dead_tree_trunk", "tree_stump_01", "Lantern_01", "coast_rocks_01"]
TEXTURES = ["forrest_ground_01", "rock_face_03", "brown_mud_leaves_01", "snow_02"]
# Foliage: the glTF's colour is a JPG with no alpha, so the separate alpha map is merged into it. Needs Pillow.
# model: (name of the alpha map in the API, end of the colour image's file name)
# The saplings' needles are scanned brownish; tint them towards a living green.
TINT = {"pine_sapling_small": (0.68, 1.05, 0.62), "fir_sapling": (0.68, 1.05, 0.62)}
FOLIAGE = {"grass_medium_01": ("Alpha", "grass_medium_01_diff"), "fern_02": ("Alpha", "fern_02_diff"),
           "pine_sapling_small": ("twig_alpha", "twig_diff"), "fir_sapling": ("twigs_alpha", "twigs_diff")}
ROOT = Path(__file__).resolve().parents[2]


def fetch(url):
    request = urllib.request.Request(url, headers={"User-Agent": "luxengine-showcase/1.0"})
    with urllib.request.urlopen(request, timeout=300) as response:
        return response.read()


def save(folder, relative, entry):
    path = (folder / relative).resolve()
    if not path.is_relative_to(folder.resolve()):
        raise ValueError(f"path escapes the download folder: {relative}")
    if not entry["url"].startswith("https://dl.polyhaven.org/"):
        raise ValueError(f"unexpected host: {entry['url']}")
    if path.exists() and hashlib.md5(path.read_bytes()).hexdigest() == entry["md5"]:
        return
    data = fetch(entry["url"])
    if hashlib.md5(data).hexdigest() != entry["md5"]:
        raise ValueError(f"checksum mismatch: {entry['url']}")
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def cut_out(folder, name, files):
    """Makes the foliage material alpha-tested, with the alpha in its colour texture."""
    from PIL import Image

    kind, colour_name = FOLIAGE[name]
    save(folder, f"{name}_alpha.png", files[kind]["1k"]["png"])
    gltf_path = folder / f"{name}.gltf"
    gltf = json.loads(gltf_path.read_text(encoding="utf-8"))
    for material in gltf["materials"]:
        texture = material.get("pbrMetallicRoughness", {}).get("baseColorTexture")
        if texture is None:
            continue
        image = gltf["images"][gltf["textures"][texture["index"]]["source"]]
        if colour_name not in image["uri"]:
            continue
        colour = Image.open(folder / image["uri"]).convert("RGB")
        if name in TINT:
            bands = [band.point(lambda v, k=k: min(int(v * k), 255)) for band, k in zip(colour.split(), TINT[name])]
            colour = Image.merge("RGB", bands)
        alpha = Image.open(folder / f"{name}_alpha.png")
        if alpha.mode.startswith("I"):  # 16-bit grey
            alpha = alpha.point(lambda v: v / 256)
        colour.putalpha(alpha.convert("L").resize(colour.size))
        image["uri"] = f"textures/{name}_cutout.png"
        image["mimeType"] = "image/png"
        colour.save(folder / image["uri"])
        material.update(alphaMode="MASK", alphaCutoff=0.4, doubleSided=True)
    gltf_path.write_text(json.dumps(gltf), encoding="utf-8", newline="\n")


def split(folder, name):
    """A model holding several variants side by side becomes one glTF per variant, each at its origin."""
    gltf = json.loads((folder / f"{name}.gltf").read_text(encoding="utf-8"))
    roots = gltf["scenes"][gltf.get("scene", 0)]["nodes"]
    for i, root in enumerate(roots):
        node = {key: value for key, value in gltf["nodes"][root].items() if key not in ("translation", "children")}
        variant = dict(gltf, scene=0, scenes=[{"nodes": [0]}], nodes=[dict(node, mesh=0)], meshes=[gltf["meshes"][node["mesh"]]])
        (folder / f"{name}_{i}.gltf").write_text(json.dumps(variant), encoding="utf-8", newline="\n")


def thin(folder, name, i, keep=6, grow=2.2):
    """A light copy of a sapling for the distance: every `keep`th needle cluster, each `grow` times larger.

    The scans carry over 100,000 triangles each and the engine's LOD builder cannot simplify loose alpha cards.
    """
    import numpy as np

    gltf = json.loads((folder / f"{name}_{i}.gltf").read_text(encoding="utf-8"))
    data = bytearray((folder / gltf["buffers"][0]["uri"]).read_bytes())
    types = {5123: np.uint16, 5125: np.uint32, 5126: np.float32}

    def read(index, width):
        accessor = gltf["accessors"][index]
        view = gltf["bufferViews"][accessor["bufferView"]]
        offset = view.get("byteOffset", 0) + accessor.get("byteOffset", 0)
        return np.frombuffer(bytes(data), types[accessor["componentType"]], accessor["count"] * width, offset).reshape(-1, width)

    def append(array, component, kind, **extra):
        data.extend(b"\0" * (-len(data) % 4))
        gltf["bufferViews"].append({"buffer": 0, "byteOffset": len(data), "byteLength": array.nbytes})
        gltf["accessors"].append({"bufferView": len(gltf["bufferViews"]) - 1, "componentType": component,
                                  "count": len(array), "type": kind, **extra})
        data.extend(array.tobytes())
        return len(gltf["accessors"]) - 1

    for primitive in gltf["meshes"][0]["primitives"]:
        if gltf["materials"][primitive["material"]].get("alphaMode") != "MASK":
            continue  # the trunk stays whole
        triangles = read(primitive["indices"], 1).reshape(-1, 3).astype(np.int64)
        positions = read(primitive["attributes"]["POSITION"], 3).copy()
        # Clusters are the connected pieces: spread the smallest vertex index across each.
        label = np.arange(len(positions))
        while True:
            spread = label.copy()
            np.minimum.at(spread, triangles.ravel(), np.repeat(label[triangles].min(1), 3))
            spread = spread[spread]
            if (spread == label).all():
                break
            label = spread
        counts = np.bincount(label, minlength=len(label))
        centres = np.stack([np.bincount(label, positions[:, a], len(label)) for a in range(3)], 1)
        centres = (centres / np.maximum(counts, 1)[:, None]).astype(np.float32)
        positions = (centres[label] + (positions - centres[label]) * grow).astype(np.float32)
        kept = np.unique(label[triangles[:, 0]])[::keep]
        triangles = triangles[np.isin(label[triangles[:, 0]], kept)].astype(np.uint32)
        primitive["attributes"]["POSITION"] = append(positions, 5126, "VEC3",
                                                     min=positions.min(0).tolist(), max=positions.max(0).tolist())
        primitive["indices"] = append(triangles.ravel(), 5125, "SCALAR")

    gltf["buffers"] = [{"uri": f"{name}_far_{i}.bin", "byteLength": len(data)}]
    (folder / f"{name}_far_{i}.bin").write_bytes(bytes(data))
    (folder / f"{name}_far_{i}.gltf").write_text(json.dumps(gltf), encoding="utf-8", newline="\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--output", type=Path, default=ROOT / "bin/showcase-assets")
    output = parser.parse_args().output
    credits = ["# Showcase assets", "", "All from [Poly Haven](https://polyhaven.com), CC0: https://polyhaven.com/license", ""]
    for name in MODELS + TEXTURES:
        files = json.loads(fetch(f"https://api.polyhaven.com/files/{name}"))
        info = json.loads(fetch(f"https://api.polyhaven.com/info/{name}"))
        folder = output / name
        if name in MODELS:
            gltf = files["gltf"]["1k"]["gltf"]
            save(folder, f"{name}.gltf", gltf)
            for relative, entry in gltf.get("include", {}).items():
                save(folder, relative, entry)
            if name in FOLIAGE:
                cut_out(folder, name, files)
            split(folder, name)
            if name in TINT:
                for i in range(len(list(folder.glob(f"{name}_[0-9]*.gltf")))):
                    thin(folder, name, i)
        else:
            for kind, suffix in (("Diffuse", "diff"), ("nor_gl", "nor")):
                save(folder, f"{name}_{suffix}.jpg", files[kind]["2k"]["jpg"])
        credits.append(f"- [{info['name']}](https://polyhaven.com/a/{name}) by {', '.join(info['authors'])}")
        print(name, flush=True)
    (output / "CREDITS.md").write_text("\n".join(credits) + "\n", encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main()

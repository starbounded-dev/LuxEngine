#!/usr/bin/env python3
"""Rebuild Editor/Resources/Trees from ambientCG (CC0): bark tiles and one leaf per species.

    python tools/samples/fetch_tree_textures.py      # needs Pillow

The results are committed, so this only runs to change them. Credits: Editor/Resources/Trees/CREDITS.md.
"""
import io
import urllib.request
import zipfile
from pathlib import Path

from PIL import Image

OUTPUT = Path(__file__).resolve().parents[2] / "Editor/Resources/Trees"
BARK_SIZE, LEAF_SIZE = 1024, 256
# species: bark asset, leaf atlas, the leaf's box in a 500 pixel view of the atlas, turn to put its stalk down
SPECIES = {
    "aspen": ("Bark011", "LeafSet024", (195, 2, 306, 161), 0),
    "tupelo": ("Bark006", "LeafSet003", (90, 262, 189, 484), 0),
    "willow": ("Bark002", "LeafSet003", (317, 24, 395, 228), 0),
    "oak": ("Bark001", "LeafSet016", (184, 281, 304, 474), 0),
    "spruce": ("Bark004", "LeafSet019", (18, 322, 466, 488), -90),
}


def fetch(asset):
    request = urllib.request.Request(f"https://ambientcg.com/get?file={asset}_1K-JPG.zip", headers={"User-Agent": "asset-fetch-script"})
    with urllib.request.urlopen(request, timeout=120) as response:
        return zipfile.ZipFile(io.BytesIO(response.read()))


def image(archive, asset, kind):
    return Image.open(io.BytesIO(archive.read(f"{asset}_1K-JPG_{kind}.jpg")))


def main():
    OUTPUT.mkdir(parents=True, exist_ok=True)
    archives = {}
    for name, (bark, atlas, box, turn) in SPECIES.items():
        for asset in (bark, atlas):
            if asset not in archives:
                archives[asset] = fetch(asset)
        # The DirectX normal map: a tree's texture rows run up the stem, so its green points down the picture.
        for kind, suffix in (("Color", "bark"), ("NormalDX", "normal")):
            image(archives[bark], bark, kind).convert("RGB").resize((BARK_SIZE, BARK_SIZE), Image.LANCZOS).save(OUTPUT / f"{name}_{suffix}.jpg", quality=88)

        colour, alpha = image(archives[atlas], atlas, "Color").convert("RGB"), image(archives[atlas], atlas, "Opacity").convert("L")
        crop = [round(v * colour.width / 500) for v in box]
        colour, alpha = colour.crop(crop), alpha.crop(crop)
        if turn:
            colour, alpha = colour.rotate(turn, expand=True), alpha.rotate(turn, expand=True)
        # Trimmed to the leaf, so it fills the card.
        leaf_box = alpha.point(lambda v: 255 if v > 127 else 0).getbbox()
        colour, alpha = colour.crop(leaf_box), alpha.crop(leaf_box)
        colour, alpha = colour.resize((LEAF_SIZE, LEAF_SIZE), Image.LANCZOS), alpha.resize((LEAF_SIZE, LEAF_SIZE), Image.LANCZOS)
        # The leaf's average colour everywhere else, so shrinking it does not rim leaves with the atlas's background.
        solid = [c for c, a in zip(colour.getdata(), alpha.getdata()) if a > 200]
        mean = tuple(sum(c[i] for c in solid) // len(solid) for i in range(3))
        leaf = Image.composite(colour, Image.new("RGB", colour.size, mean), alpha.point(lambda v: 255 if v > 100 else 0))
        leaf.putalpha(alpha)
        # Stored stalk first: the leaf card's v runs from the stalk to the tip.
        leaf.transpose(Image.FLIP_TOP_BOTTOM).save(OUTPUT / f"{name}_leaf.png", optimize=True)
        print(name, bark, atlas)


if __name__ == "__main__":
    main()

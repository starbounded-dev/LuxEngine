#!/usr/bin/env python3
"""Downloads the Wilds sample's ground textures from Poly Haven (all CC0, https://polyhaven.com/license).

    python tools/samples/fetch_wilds_assets.py

About 25 MB into Editor/Samples/Wilds/Assets/Textures, which git ignores.
"""
import hashlib
import json
import urllib.request
from pathlib import Path

TEXTURES = ["forrest_ground_01", "rock_face_03", "snow_02"]
FOLDER = Path(__file__).resolve().parents[2] / "Editor/Samples/Wilds/Assets/Textures"


def fetch(url):
    request = urllib.request.Request(url, headers={"User-Agent": "luxengine-samples/1.0"})
    with urllib.request.urlopen(request, timeout=300) as response:
        return response.read()


def main():
    FOLDER.mkdir(parents=True, exist_ok=True)
    for name in TEXTURES:
        files = json.loads(fetch(f"https://api.polyhaven.com/files/{name}"))
        for kind, suffix in (("Diffuse", "diff"), ("nor_gl", "nor")):
            entry = files[kind]["2k"]["jpg"]
            if not entry["url"].startswith("https://dl.polyhaven.org/"):
                raise ValueError(f"unexpected host: {entry['url']}")
            data = fetch(entry["url"])
            if hashlib.md5(data).hexdigest() != entry["md5"]:
                raise ValueError(f"checksum mismatch: {entry['url']}")
            (FOLDER / f"{name}_{suffix}.jpg").write_bytes(data)
        print(name)


if __name__ == "__main__":
    main()

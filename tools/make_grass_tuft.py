#!/usr/bin/env python3
"""Writes Editor/Resources/Meshes/Default/GrassTuft.gltf, the mesh of the editor's Scatter Grass tool."""
import json
import math
import random
import struct
from pathlib import Path

OUT = Path(__file__).resolve().parents[1] / "Editor/Resources/Meshes/Default"
rng = random.Random(3)
positions, normals, uvs, indices = [], [], [], []
for _ in range(48):
    angle, reach = rng.uniform(0, math.tau), 0.22 * math.sqrt(rng.random())
    base = (math.cos(angle) * reach, math.sin(angle) * reach)
    facing = rng.uniform(0, math.tau)
    side, lean = (math.cos(facing), math.sin(facing)), (-math.sin(facing), math.cos(facing))
    height, width, bend = rng.uniform(0.18, 0.45), rng.uniform(0.008, 0.016), rng.uniform(0.04, 0.16)
    first = len(positions)
    # Two pairs of points and a tip: a narrowing blade that bends over.
    for t, s in ((0.0, -1), (0.0, 1), (0.55, -0.7), (0.55, 0.7), (1.0, 0)):
        x = base[0] + side[0] * width * s + lean[0] * bend * t * t
        z = base[1] + side[1] * width * s + lean[1] * bend * t * t
        positions.append((x, height * (t - 0.15 * t * t), z))
        # Mostly up, so a field shades evenly from either side of a blade.
        n = (lean[0] * 0.3, 1.0, lean[1] * 0.3)
        length = math.sqrt(sum(v * v for v in n))
        normals.append(tuple(v / length for v in n))
        uvs.append((0.5 + 0.5 * s, 1.0 - t))
    # Both windings instead of a double-sided material: a back face would have its normal turned down and go black.
    front = [first + i for i in (0, 1, 3, 0, 3, 2, 2, 3, 4)]
    indices += front + [front[i + j] for i in range(0, len(front), 3) for j in (0, 2, 1)]

blobs = [b"".join(struct.pack("<3f", *p) for p in positions), b"".join(struct.pack("<3f", *n) for n in normals),
         b"".join(struct.pack("<2f", *u) for u in uvs), struct.pack(f"<{len(indices)}H", *indices)]
views, offset = [], 0
for blob in blobs:
    views.append({"buffer": 0, "byteOffset": offset, "byteLength": len(blob)})
    offset += len(blob)
count = len(positions)
gltf = {
    "asset": {"version": "2.0", "generator": "tools/make_grass_tuft.py"},
    "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0, "name": "GrassTuft"}],
    "meshes": [{"name": "GrassTuft", "primitives": [{"attributes": {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2}, "indices": 3, "material": 0}]}],
    "materials": [{"name": "Grass", "doubleSided": False,
                   # The importer stores the factor as the material colour, which the shader reads as sRGB.
                   "pbrMetallicRoughness": {"baseColorFactor": [0.36, 0.47, 0.17, 1], "metallicFactor": 0, "roughnessFactor": 0.9}}],
    "accessors": [
        {"bufferView": 0, "componentType": 5126, "count": count, "type": "VEC3",
         "min": [min(p[i] for p in positions) for i in range(3)], "max": [max(p[i] for p in positions) for i in range(3)]},
        {"bufferView": 1, "componentType": 5126, "count": count, "type": "VEC3"},
        {"bufferView": 2, "componentType": 5126, "count": count, "type": "VEC2"},
        {"bufferView": 3, "componentType": 5123, "count": len(indices), "type": "SCALAR"},
    ],
    "bufferViews": views,
    "buffers": [{"byteLength": offset, "uri": "GrassTuft.bin"}],
}
(OUT / "GrassTuft.bin").write_bytes(b"".join(blobs))
(OUT / "GrassTuft.gltf").write_text(json.dumps(gltf, indent=1) + "\n", encoding="utf-8", newline="\n")

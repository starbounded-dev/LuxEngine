#!/usr/bin/env python3
"""Verify that BC7 and BC5 textures render like their sources, in the editor and in an exported game.

Runs of one project (a textured, normal-mapped panel): no normal map, no compression, automatic (compressed only
in the export) and BC7 + BC5 chosen in the import settings (compressed in both).
"""

import argparse
from pathlib import Path
import re
import struct
from tempfile import TemporaryDirectory
import zlib

import numpy as np

from golden_export import export_and_capture
from run_rt_sampling_check import ROOT, check, load_image, rmse, texture_streaming_project

NORMAL_HANDLE = 7200000000000004099


def write_png(path, rgb):
    def chunk(name, data):
        return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data))

    height, width = rgb.shape[:2]
    scanlines = b"".join(b"\0" + line.tobytes() for line in rgb)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">2I5B", width, height, 8, 2, 0, 0, 0))
                     + chunk(b"IDAT", zlib.compress(scanlines, 4)) + chunk(b"IEND", b""))


def compression_project(root, mode):
    project = texture_streaming_project(root, 0)
    assets = root / "Assets"

    # A normal map of round bumps, so a wrong Z or a swapped channel changes the shading.
    size = 512
    cell = (np.arange(size) % 16 - 7.5) / 8.0
    x, y = np.meshgrid(cell, cell)
    normal = np.dstack((-x * 0.6, -y * 0.6, np.sqrt(1.0 - 0.36 * np.minimum(x * x + y * y, 2.0))))
    normal /= np.linalg.norm(normal, axis=2, keepdims=True)
    write_png(assets / "Textures/Bumps.png", np.round((normal * 0.5 + 0.5) * 255).astype(np.uint8))

    for suffix in ("A", "B") if mode != "flat" else ():
        material = assets / f"Materials/GI/Stream{suffix}.lmat"
        text = material.read_text(encoding="utf-8").replace("UseNormalMap: false", "UseNormalMap: true")
        material.write_text(text.replace("NormalMap: 0", "NormalMap: Textures/Bumps.png"), encoding="utf-8")

    registry = assets / "AssetRegistry.lzr"
    text = registry.read_text(encoding="utf-8")
    text += f"  - Handle: {NORMAL_HANDLE}\n    FilePath: Textures/Bumps.png\n    Type: Texture\n"
    if mode not in ("auto", "flat"):
        albedo, bumps = (1, 1) if mode == "none" else (2, 3)
        text = re.sub(r"(Textures/Stream[AB]\.png\n    Type: Texture\n)", rf"\1    TextureCompression: {albedo}\n", text)
        text = text.replace("Textures/Bumps.png\n    Type: Texture\n", f"Textures/Bumps.png\n    Type: Texture\n    TextureCompression: {bumps}\n")
    registry.write_text(text, encoding="utf-8")
    return project


def capture(root, mode, config):
    project = compression_project(root, mode)
    settings = project.read_text(encoding="utf-8")
    for old, new in (
        ("TargetConfig: Dist", f"TargetConfig: {config.capitalize()}"),
        ("WindowWidth: 1920", "WindowWidth: 961"),
        ("WindowHeight: 1080", "WindowHeight: 541"),
        ("IconPath: Textures/luxLogo.png", 'IconPath: ""'),
    ):
        settings = settings.replace(old, new)
    project.write_text(settings, encoding="utf-8")
    label = f"texture-compression-{mode}"
    package, image, log = export_and_capture(project, "TextureStreaming", label, config)
    check(not re.search(r"VUID-|Validation Error:|SYNC-HAZARD", log), f"exported '{mode}' renders cleanly under Vulkan validation")
    pack = next(package.rglob("*.lap")).stat().st_size
    editor = load_image(ROOT / "bin/golden" / label / "TextureStreaming.lximg")
    return load_image(image), editor, pack


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--config", default="release", choices=("debug", "release"))
    args = parser.parse_args()
    with TemporaryDirectory(prefix="texture-compression-", dir=ROOT / "bin") as directory:
        root = Path(directory)
        player_none, editor_none, pack_none = capture(root / "none", "none", args.config)
        player_auto, _, pack_auto = capture(root / "auto", "auto", args.config)
        player_bc, editor_bc, _ = capture(root / "bc", "bc", args.config)

        player_flat, _, _ = capture(root / "flat", "flat", args.config)

        crop = (slice(170, 370), slice(340, 620))
        bumps = rmse(player_none[crop], player_flat[crop])
        check(bumps > 0.015, f"the normal map visibly changes the surface ({bumps:.4f} RMSE)")
        check(pack_auto < pack_none * 0.6, f"the automatic export is smaller ({pack_auto} against {pack_none} bytes)")
        for name, image, reference in (("automatic export", player_auto, player_none), ("BC export", player_bc, player_none),
                                       ("BC in the editor", editor_bc, editor_none)):
            error = rmse(reference[crop], image[crop])
            check(error < 0.015, f"{name} matches the uncompressed surface ({error:.4f} RMSE)")


if __name__ == "__main__":
    main()

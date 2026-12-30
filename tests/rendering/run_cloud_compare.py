#!/usr/bin/env python3
"""Raster clouds against the path tracer, the reference (opens the editor, two captures per scene and renderer).

    python tests/rendering/run_cloud_compare.py [--config release] [--suns front,side,back,sunset]

Takes CloudShowcase with the sun moved, with and without its clouds, and reports how bright the raster clouds and their
ground shadows are next to the path traced ones. It compares the tone-mapped frames, so treat the numbers as what is
seen on screen, not as radiance. Captures stay in bin/golden/cloud-compare-*/ for looking at side by side.
"""

import argparse
import re
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
from run_path_trace_check import ROOT, capture  # noqa: E402

SCENES = ROOT / "Editor/LuxSampleProject/Assets/Scenes"
# Euler radians of the sun entity; its -Z is the way the light travels, and the camera looks along -Z.
SUNS = {"front": (-0.7, 0.0), "side": (-0.7, 1.5708), "back": (-0.7, 3.14159), "sunset": (-0.09, 0.6), "noon": (-1.45, 0.6)}


def variant(source, pitch, yaw, clouds):
    """The scene text with the sun turned and, without clouds, its cloud entities removed."""
    head, *entities = re.split(r"(?m)^(?=  - Entity:)", source)
    out = [head]
    for entity in entities:
        if "VolumetricCloudComponent" in entity and not clouds:
            continue
        if "DirectionalLightComponent" in entity:
            entity, count = re.subn(r"Rotation: \[[^\]]*\]", f"Rotation: [{pitch}, {yaw}, 0]", entity, count=1)
            assert count == 1, "the sun has no rotation"
        out.append(entity)
    return "".join(out)


def luminance(image):
    linear = np.where(image <= 0.04045, image / 12.92, ((image + 0.055) / 1.055) ** 2.4)
    return linear @ np.array([0.2126, 0.7152, 0.0722])


def compare(raster, raster_empty, traced, traced_empty, threshold=0.02):
    """(cloud ratio, shadow ratio, pixels in each): raster over path traced mean luminance where either renderer's clouds
    change the sky (upper 64% of the frame) or darken the ground (lower 30%)."""
    r, re_, t, te = (luminance(i) for i in (raster, raster_empty, traced, traced_empty))
    height = r.shape[0]
    cloud = (np.abs(r - re_) > threshold) | (np.abs(t - te) > threshold)
    cloud[int(height * 0.64):] = False
    shadow = (re_ - r > threshold) | (te - t > threshold)
    shadow[:int(height * 0.70)] = False
    ratios = [float(r[m].mean() / max(t[m].mean(), 1e-6)) if m.any() else float("nan") for m in (cloud, shadow)]
    return ratios[0], ratios[1], int(cloud.sum()), int(shadow.sum())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--config", default="release")
    parser.add_argument("--suns", default=",".join(SUNS))
    args = parser.parse_args()
    source = (SCENES / "CloudShowcase.luxscene").read_text(encoding="utf-8")
    written, rows = [], []
    try:
        for sun in args.suns.split(","):
            images = {}
            for clouds in (True, False):
                name = f"CloudCompare_tmp_{sun}_{'clouds' if clouds else 'empty'}"
                path = SCENES / f"{name}.luxscene"
                written.append(path)
                path.write_text(variant(source, *SUNS[sun], clouds).replace("Scene: CloudShowcase", f"Scene: {name}"), encoding="utf-8")
                for renderer, options, frame in (("raster", "PathTracer=0", 150), ("traced", "PathTracer=1,PathTracerSamples=256", 330)):
                    images[renderer, clouds] = capture(f"cloud-compare-{sun}-{renderer}-{'clouds' if clouds else 'empty'}", name,
                                                       options, args.config, frame)
            rows.append((sun, *compare(images["raster", True], images["raster", False], images["traced", True], images["traced", False])))
    finally:
        for path in written:
            path.unlink(missing_ok=True)
    print("sun      raster/traced: clouds  shadow   (pixels)")
    for sun, cloud, shadow, cloud_pixels, shadow_pixels in rows:
        print(f"{sun:8} {cloud:29.3f} {shadow:7.3f}   ({cloud_pixels}, {shadow_pixels})")


if __name__ == "__main__":
    main()

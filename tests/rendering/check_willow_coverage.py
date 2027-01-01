#!/usr/bin/env python3
"""Check the middle willow against sky in make_tree_project's Range captures."""
import math
import sys
from pathlib import Path

from golden_compare import Capture, UNORM8


def coverage(path, distance):
    image = Capture(path)
    if image.component != UNORM8 or image.bpp != 4:
        raise ValueError(f"{path}: expected four 8-bit channels")

    # A 6.8 x 2.3 metre rectangle above the horizon inside the crown, projected
    # at the fixture's vertical FOV. Sky is bright, both bark and leaves are dark.
    scale = image.height / (2 * math.tan(math.radians(30)) * distance)
    cx, cy = image.width // 2, image.height // 2
    half = int(3.4 * scale)
    total = dark = 0
    for y in range(cy - int(2.3 * scale), cy):
        for x in range(cx - half, cx + half):
            start = (y * image.width + x) * 4
            dark += sum(image.texels[start:start + 3]) < 3 * 105
            total += 1
    return dark / total


def main(folder):
    samples = []
    for distance in (25, 40, 55, 75, 100, 130, 170):
        share = coverage(folder / f"Range{distance}.lximg", distance)
        print(f"{distance:3} m  {share:.1%}")
        samples.append(share)
    # Allow for jagged edges at small sizes. The original loss was over 20 points.
    if min(samples) < 0.85 or max(samples) - min(samples) > 0.10:
        raise SystemExit("FAIL: willow crown thins with camera distance")


if __name__ == "__main__":
    main(Path(sys.argv[1]))

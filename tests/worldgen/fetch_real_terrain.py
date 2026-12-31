#!/usr/bin/env python3
"""Fetches 10 km squares of real ground from the USGS 3D Elevation Program (public domain).

    python tests/worldgen/fetch_real_terrain.py     writes bin/worldgen/real/<name>.npy (1281x1281, metres)

Source: U.S. Geological Survey, 3DEP, elevation.nationalmap.gov. Public domain, credit requested.
"""
import io
import math
import urllib.parse
import urllib.request
from pathlib import Path

import numpy as np
from PIL import Image

OUT = Path(__file__).resolve().parents[2] / "bin" / "worldgen" / "real"
ENGINE = Path(__file__).resolve().parents[2] / "Editor" / "Resources" / "Terrain" / "Exemplars"
EXEMPLARS = ("teton", "elk", "sierra")  # cascades and the others stay unused, to measure against
SIZE, METRES = 1281, 10000.0
SERVICE = "https://elevation.nationalmap.gov/arcgis/rest/services/3DEPElevation/ImageServer/exportImage?"
PLACES = {  # centre latitude, longitude
    "teton": (43.741, -110.802),
    "cascades": (48.530, -121.050),
    "elk": (39.070, -106.980),
    "sierra": (36.600, -118.330),
    "appalachia": (38.550, -79.900),
    "foothills": (39.950, -105.350),
    "plateau": (38.300, -111.050),
    "smokies": (35.600, -83.450),
}


def utm(lat, lon):
    """WGS84 to UTM easting and northing (Snyder's series), and the zone."""
    zone = int((lon + 180) // 6) + 1
    a, f, k0 = 6378137.0, 1 / 298.257223563, 0.9996
    e2 = f * (2 - f)
    ep2 = e2 / (1 - e2)
    p, l = math.radians(lat), math.radians(lon - (zone * 6 - 183))
    n = a / math.sqrt(1 - e2 * math.sin(p) ** 2)
    t, c, A = math.tan(p) ** 2, ep2 * math.cos(p) ** 2, math.cos(p) * l
    m = a * ((1 - e2 / 4 - 3 * e2**2 / 64 - 5 * e2**3 / 256) * p - (3 * e2 / 8 + 3 * e2**2 / 32 + 45 * e2**3 / 1024) * math.sin(2 * p)
             + (15 * e2**2 / 256 + 45 * e2**3 / 1024) * math.sin(4 * p) - (35 * e2**3 / 3072) * math.sin(6 * p))
    x = k0 * n * (A + (1 - t + c) * A**3 / 6 + (5 - 18 * t + t * t + 72 * c - 58 * ep2) * A**5 / 120) + 500000
    y = k0 * (m + n * math.tan(p) * (A * A / 2 + (5 - t + 9 * c + 4 * c * c) * A**4 / 24 + (61 - 58 * t + t * t + 600 * c - 330 * ep2) * A**6 / 720))
    return x, y, zone


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    for name, (lat, lon) in PLACES.items():
        path = OUT / f"{name}.npy"
        if path.exists():
            continue
        x, y, zone = utm(lat, lon)
        half = METRES / 2
        query = {"bbox": f"{x - half},{y - half},{x + half},{y + half}", "bboxSR": 26900 + zone, "imageSR": 26900 + zone,
                 "size": f"{SIZE},{SIZE}", "format": "tiff", "pixelType": "F32", "interpolation": "RSP_BilinearInterpolation", "f": "image"}
        request = urllib.request.Request(SERVICE + urllib.parse.urlencode(query), headers={"User-Agent": "luxengine-samples/1.0"})
        data = urllib.request.urlopen(request, timeout=180).read()
        heights = np.array(Image.open(io.BytesIO(data)), dtype=np.float32)
        assert heights.shape == (SIZE, SIZE) and np.isfinite(heights).all() and -500 < heights.min() < heights.max() < 9000, name
        np.save(path, heights)
        print(f"{name}: {len(data) / 1e6:.1f} MB, {heights.min():.0f} to {heights.max():.0f} m")
    # What the engine builds worlds from (WorldQuilt.cpp): 16-bit PNG in decimetres.
    ENGINE.mkdir(parents=True, exist_ok=True)
    for i, name in enumerate(EXEMPLARS):
        Image.fromarray(np.round(np.load(OUT / f"{name}.npy") * 10).clip(0, 65535).astype(np.uint16)).save(ENGINE / f"{i}.png", optimize=True)


if __name__ == "__main__":
    main()

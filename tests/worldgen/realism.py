#!/usr/bin/env python3
"""Measures height maps the way landscapes are measured, and draws them with one camera, light and material.

    python tests/worldgen/realism.py name=file ...   file: .npy, or .r32 (square raw floats), 10 km on a side

run_world_preview.py writes bin/worldgen/<seed>.r32 (set LUX_REALLAND=1 for the real-ground generator).
Pictures and table go to bin/worldgen/realism/. Compare generated maps against bin/worldgen/real/*.npy.
"""
import heapq
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

OUT = Path(__file__).resolve().parents[2] / "bin" / "worldgen" / "realism"
METRES = 10000.0


def load(path):
    if str(path).endswith(".npy"):
        return np.load(path).astype(np.float64)
    raw = np.fromfile(path, dtype=np.float32)
    side = int(round(len(raw) ** 0.5))
    return raw.reshape(side, side).astype(np.float64)


def flow(h, cell):
    """Priority-flood with D8 routing: receiver of every sample, and the samples in filling order."""
    n = h.shape[0]
    flat = h.ravel().tolist()
    level, receiver, order = flat[:], list(range(n * n)), []
    seen = bytearray(n * n)
    heap = []
    for i in range(n * n):
        if i < n or i >= n * (n - 1) or i % n in (0, n - 1):
            seen[i] = 1
            heap.append((flat[i], i))
    heapq.heapify(heap)
    steps = [(-1, 1.0), (1, 1.0), (-n, 1.0), (n, 1.0), (-n - 1, 1.4142), (-n + 1, 1.4142), (n - 1, 1.4142), (n + 1, 1.4142)]
    while heap:
        z, i = heapq.heappop(heap)
        order.append(i)
        column = i % n
        for step, _ in steps:
            j = i + step
            if j < 0 or j >= n * n or seen[j] or abs(j % n - column) > 1:
                continue
            seen[j] = 1
            level[j] = max(flat[j], z + 1e-4)
            receiver[j] = i
            heapq.heappush(heap, (level[j], j))
    # Steepest way down on the filled ground, so channels are not the fill's own tree on slopes.
    filled = np.array(level).reshape(n, n)
    padded = np.pad(filled, 1, mode="edge")
    best, to = np.zeros((n, n)), np.array(receiver).reshape(n, n)
    index = np.arange(n * n).reshape(n, n)
    for dz, dx in [(0, -1), (0, 1), (-1, 0), (1, 0), (-1, -1), (-1, 1), (1, -1), (1, 1)]:
        drop = (filled - padded[1 + dz:n + 1 + dz, 1 + dx:n + 1 + dx]) / (cell * (dx * dx + dz * dz) ** 0.5)
        better = drop > best
        better[0, :] = better[-1, :] = better[:, 0] = better[:, -1] = False
        best[better], to[better] = drop[better], (index + dz * n + dx)[better]
    return to.ravel(), np.array(order), filled


def measure(h):
    cell = METRES / (h.shape[0] - 1)
    gz, gx = np.gradient(h, cell)
    slope = np.degrees(np.arctan(np.hypot(gx, gz)))
    out = {"slope p10": np.percentile(slope, 10), "slope p50": np.percentile(slope, 50), "slope p90": np.percentile(slope, 90),
           "over 45 deg %": 100 * (slope > 45).mean(), "range m": h.max() - h.min(),
           "hypsometry": (h.mean() - h.min()) / (h.max() - h.min())}
    for window in (250, 1000):
        k = int(window / cell)
        blocks = h[: h.shape[0] // k * k, : h.shape[1] // k * k].reshape(h.shape[0] // k, k, h.shape[1] // k, k)
        out[f"relief {window} m"] = np.median(blocks.max((1, 3)) - blocks.min((1, 3)))
    # Power spectrum slope between 40 m and 2 km: how rough the ground is at each size.
    window = np.hanning(h.shape[0])[:, None] * np.hanning(h.shape[1])[None, :]
    power = np.abs(np.fft.rfft2((h - h.mean()) * window)) ** 2
    fz, fx = np.meshgrid(np.fft.fftfreq(h.shape[0], cell), np.fft.rfftfreq(h.shape[1], cell), indexing="ij")
    f = np.hypot(fz, fx).ravel()
    edges = np.geomspace(1 / 2000, 1 / 40, 25)
    which = np.digitize(f, edges)
    mean = [power.ravel()[which == i].mean() for i in range(1, len(edges))]
    out["spectrum slope"] = np.polyfit(np.log(np.sqrt(edges[1:] * edges[:-1])), np.log(mean), 1)[0]
    # Sharpness: ridges of real mountains are narrower than their valleys are deep-curved.
    around = (np.roll(h, 1, 0) + np.roll(h, -1, 0) + np.roll(h, 1, 1) + np.roll(h, -1, 1)) / 4
    bend = (h - around)[1:-1, 1:-1]
    out["curvature skew"] = ((bend - bend.mean()) ** 3).mean() / bend.std() ** 3
    # Water: pits before filling, and Flint's law (slope falls as the drained area grows).
    low = h[::2, ::2]
    inner = low[1:-1, 1:-1]
    pit = np.ones(inner.shape, bool)
    for dz in (-1, 0, 1):
        for dx in (-1, 0, 1):
            if dz or dx:
                pit &= inner < low[1 + dz:low.shape[0] - 1 + dz, 1 + dx:low.shape[1] - 1 + dx]
    out["pits per km2"] = pit.sum() / (METRES / 1000) ** 2
    receiver, order, filled = flow(low, 2 * cell)
    area = np.ones(low.size)
    for i in order[::-1]:
        if receiver[i] != i:
            area[receiver[i]] += area[i]
    area *= (2 * cell) ** 2
    flat = filled.ravel()
    n = low.shape[0]
    run = 2 * cell * np.where((np.arange(low.size) % n != receiver % n) & (np.arange(low.size) // n != receiver // n), 1.4142, 1.0)
    s = (flat - flat[receiver]) / run
    channel = (area > 1e5) & (s > 1e-3) & (flat - low.ravel() < 0.5)
    bins = np.geomspace(1e5, area.max(), 14)
    at = np.digitize(area[channel], bins)
    pairs = [(np.median(area[channel][at == i]), np.median(s[channel][at == i])) for i in range(1, len(bins)) if (at == i).sum() > 20]
    out["concavity"] = -np.polyfit(*np.log(np.array(pairs)).T, 1)[0]
    order_of, most, twice = np.zeros(low.size, int), np.zeros(low.size, int), np.zeros(low.size, int)
    length = np.zeros(low.size)
    stream = area > 5e4
    for i in order[::-1]:  # highest first
        if not stream[i]:
            continue
        order_of[i] = 1 if most[i] == 0 else most[i] + (twice[i] > 1)
        r = receiver[i]
        if r == i:
            continue
        length[r] = max(length[r], length[i] + run[i])
        if order_of[i] > most[r]:
            most[r], twice[r] = order_of[i], 1
        elif order_of[i] == most[r]:
            twice[r] += 1
    starts = np.array([(stream & (order_of == k) & (order_of[receiver] != k)).sum() for k in range(1, 5)])
    out["bifurcation"] = (starts[0] / max(starts[2], 1)) ** 0.5
    out["streams km-2"] = starts[0] / (METRES / 1000) ** 2
    far = stream & (area > 2e5) & (length > 0)
    out["hack"] = np.polyfit(np.log(area[far]), np.log(length[far]), 1)[0]
    out["filled %"] = 100 * (filled - low > 1.0).mean()
    return out


def shade(h, light=(-0.55, 0.62, -0.56)):  # sun from the north west, as on maps
    cell = METRES / (h.shape[0] - 1)
    gz, gx = np.gradient(h, cell)
    normal = np.stack([-gx, np.ones_like(h), -gz], -1)
    normal /= np.linalg.norm(normal, axis=-1, keepdims=True)
    sun = np.array(light) / np.linalg.norm(light)
    return 0.16 + 0.84 * np.clip(normal @ sun, 0, 1)


def view(h, width=960, height=540):
    """Looks north from the south edge, 500 m above the ground there; the same material and haze for every map."""
    n = h.shape[0]
    cell = METRES / (n - 1)
    lit = shade(h, (-0.55, 0.62, 0.56))  # behind the camera's left shoulder
    eye_x, eye_z = METRES * 0.5, METRES * 0.97
    eye = h[int(eye_z / cell), int(eye_x / cell)] + 1200.0
    focal = width * 0.75
    ray = (np.arange(width) - width / 2) / focal
    image = np.zeros((height, width)) + np.linspace(0.62, 0.86, height)[:, None]
    floor = np.full(width, height)
    rows = np.arange(height)[:, None]
    d = 40.0
    while d < 14000.0:
        x, z = (eye_x + ray * d) / cell, (eye_z - d) / cell * np.ones(width)
        inside = (x >= 0) & (x < n - 1) & (z >= 0)
        xi, zi = np.clip(x.astype(int), 0, n - 2), np.clip(z.astype(int), 0, n - 2)
        fx, fz = np.clip(x - xi, 0, 1), np.clip(z - zi, 0, 1)

        def sample(a):
            return (a[zi, xi] * (1 - fx) + a[zi, xi + 1] * fx) * (1 - fz) + (a[zi + 1, xi] * (1 - fx) + a[zi + 1, xi + 1] * fx) * fz

        y = np.clip((height * 0.3 + (eye - sample(h)) / d * focal).astype(int), 0, height)
        haze = 1 - np.exp(-d / 16000.0)
        colour = sample(lit) * (1 - haze) + 0.72 * haze
        paint = inside & (y < floor)
        if paint.any():
            mask = (rows >= y[None, :]) & (rows < floor[None, :]) & paint[None, :]
            image[mask] = np.broadcast_to(colour, image.shape)[mask]
            floor = np.where(paint, y, floor)
        d += max(cell * 0.6, d * 0.0025)
    return image


def picture(values, size):
    return Image.fromarray((np.clip(values, 0, 1) * 255).astype(np.uint8)).resize(size, Image.LANCZOS)


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    maps = [(a.split("=", 1)[0], load(a.split("=", 1)[1])) for a in sys.argv[1:]]
    table = {name: measure(h) for name, h in maps}
    keys = list(next(iter(table.values())))
    print("measure".ljust(16) + "".join(name[:12].rjust(13) for name, _ in maps))
    for key in keys:
        print(key.ljust(16) + "".join(f"{table[name][key]:13.2f}" for name, _ in maps))
    font = ImageFont.load_default(20)
    columns = 4
    for kind, size, make in (("shade", (480, 480), shade), ("view", (640, 360), view)):
        rows = (len(maps) + columns - 1) // columns
        sheet = Image.new("L", (size[0] * min(columns, len(maps)), rows * (size[1] + 28)), 255)
        draw = ImageDraw.Draw(sheet)
        for i, (name, h) in enumerate(maps):
            x, y = (i % columns) * size[0], (i // columns) * (size[1] + 28)
            draw.text((x + 8, y + 3), name, fill=0, font=font)
            sheet.paste(picture(make(h), size), (x, y + 28))
        sheet.save(OUT / f"{kind}.png")


if __name__ == "__main__":
    main()

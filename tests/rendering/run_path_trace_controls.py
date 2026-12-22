#!/usr/bin/env python3
"""Check progressive controls and adaptive convergence on a uniform furnace."""

import argparse
import json
import math
import os
from pathlib import Path
import shutil
import statistics
import subprocess
import sys
import tempfile

from golden_compare import Capture
from golden_run import DEFAULT_PROJECT, GOLDEN_ROOT, ROOT
from run_path_tracing_samples import prepare_project


def capture(label, settings, expected_frames, expected_pixel_samples, args):
    options = (
        "PathTracer=1,PathTracerFurnace=1,PTFurnaceL=4,PathTracerSamples=32,"
        f"PTRawHDR=1,{settings}"
    )
    command = [
        sys.executable, str(Path(__file__).with_name("golden_run.py")), "--label", label,
        "--config", args.config, "--project", str(args.project), "--scenes", "GI_Furnace",
        "--options", options, "--size", "384x216", "--frame", "92", "--perf-warmup", "3",
        "--perf-frames", "6", "--timeout", "180",
    ]
    if args.config == "debug":
        command += ["--sync-validation"]
    env = dict(os.environ, LUX_USER_DATA_DIR=str(GOLDEN_ROOT / label / "UserData"))
    subprocess.run(command, cwd=ROOT, env=env, check=True)
    folder = GOLDEN_ROOT / label
    if (folder / "validation.txt").read_text().strip():
        raise RuntimeError(f"{label} produced Vulkan validation messages")
    result = json.loads((folder / "GI_Furnace.perf.json").read_text())
    if not result["complete"] or result["pathTraceSamples"] != expected_frames:
        raise RuntimeError(f"{label} expected {expected_frames} accumulated frames, got {result['pathTraceSamples']}")

    image = Capture(folder / "GI_Furnace.lximg")
    # The corners see the uniform environment directly, independent of furnace BRDF differences.
    if not image.is_float() or image.channels != 4:
        raise RuntimeError(f"{label} did not capture RGBA HDR data")
    values = image.values()
    samples = [values[(y * image.width + x) * 4:(y * image.width + x + 1) * 4]
               for y in range(12, 30) for x in range(12, 30)]
    if any(sample[3] != expected_pixel_samples for sample in samples):
        raise RuntimeError(f"{label} captured an incorrect per-pixel sample count")
    corner = [channel for sample in samples for channel in sample[:3]]
    if not all(math.isfinite(value) for value in corner):
        raise RuntimeError(f"{label} produced nonfinite furnace radiance")
    return statistics.fmean(corner)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--config", choices=("debug", "release"), default="release")
    parser.add_argument("--project", type=Path, help=f"use an existing fixture project such as {DEFAULT_PROJECT}")
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()
    GOLDEN_ROOT.mkdir(parents=True, exist_ok=True)
    run = Path(tempfile.mkdtemp(prefix="path-trace-controls-", dir=GOLDEN_ROOT))
    try:
        if args.project is None:
            args.project = prepare_project(run / "Fixture", ("GI_Furnace",), args.config)
        paused = "PTPaused=1,PTStepAtFrame=72"
        clamped = capture(f"{run.name}/clamped", f"{paused},PTFireflyClamp=0.1", 2, 2, args)
        unclamped = capture(f"{run.name}/unclamped", f"{paused},PTFireflyClamp=0", 2, 2, args)
        if not math.isclose(clamped, 0.1, abs_tol=0.001) or not math.isclose(unclamped, 4.0, abs_tol=0.001):
            raise RuntimeError(f"Expected furnace radiance of 0.1 and 4.0, got {clamped:.3f} and {unclamped:.3f}")
        print(f"PASS: pause + step held at 2 samples, furnace clamp changed sky from {unclamped:.3f} to {clamped:.3f}")
        adaptive = capture(f"{run.name}/adaptive", "PTAdaptive=0.05,PTFireflyClamp=0", 32, 16, args)
        if not math.isclose(adaptive, 4.0, abs_tol=0.001):
            raise RuntimeError(f"Expected unchanged adaptive furnace radiance, got {adaptive:.3f}")
        print("PASS: adaptive convergence kept the constant sky at 16 samples out of the 32-frame budget")
    finally:
        if args.keep:
            print(f"Captures saved under {run}")
        else:
            shutil.rmtree(run)


if __name__ == "__main__":
    main()

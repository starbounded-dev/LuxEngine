#!/usr/bin/env python3
"""Render all five sample scenes and verify Bake Workshop in an exported player."""

import argparse
import json
import math
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from golden_compare import Capture, UNORM8, to_rgba8, write_png
from golden_run import DEFAULT_PROJECT, GOLDEN_ROOT, ROOT


SCENES = (
    "PT_BounceStudio",
    "PT_OpticalGallery",
    "PT_FogArcade",
    "PT_KineticLightGrid",
    "PT_BakeWorkshop",
)
WORKSHOP = SCENES[-1]
WIDTH, HEIGHT = 640, 360
CAPTURE_OPTIONS = "PrimaryCamera=1,Bloom=0,DOF=0"


def prepare_project(directory, scenes, runtime_config):
    source = DEFAULT_PROJECT.parent / "Assets"
    assets = directory / "Assets"
    shutil.copytree(source / "Meshes/Source/Default", assets / "Meshes/Source/Default")
    if scenes == (WORKSHOP,):
        (assets / "Materials/GI").mkdir(parents=True)
        for name in ("GI_White.lmat", "GI_Red.lmat", "GI_Green.lmat"):
            shutil.copy2(source / "Materials/GI" / name, assets / "Materials/GI" / name)
    else:
        shutil.copytree(source / "Materials/GI", assets / "Materials/GI")
        shutil.copytree(source / "Materials/RenderFeatures", assets / "Materials/RenderFeatures")
        (assets / "Environment").mkdir()
        for name in ("venice_dawn_1_4k.hdr", "pink_sunrise_4k.hdr"):
            shutil.copy2(source / "Environment" / name, assets / "Environment" / name)
    (assets / "Scenes").mkdir()
    for name in scenes:
        shutil.copy2(source / "Scenes" / f"{name}.luxscene", assets / "Scenes" / f"{name}.luxscene")

    project = directory / "PathTracingSamples.luxproj"
    project.write_text(f"""FormatVersion: 1
Project:
  Name: PathTracingSamples
  AssetDirectory: Assets
  AssetRegistry: Assets/AssetRegistry.lzr
  StartScene: Scenes/{scenes[0]}.luxscene
  AutoSave: false
  RuntimeExport:
    GameName: PathTracingSamples
    WindowWidth: {WIDTH}
    WindowHeight: {HEIGHT}
    Fullscreen: false
    VSync: false
    TargetConfig: {runtime_config.capitalize()}
""", encoding="utf-8", newline="\n")
    return project


def run_golden(project, label, scenes, options, config, export_directory=None):
    command = [
        sys.executable, str(ROOT / "tests/rendering/golden_run.py"),
        "--project", str(project), "--label", label, "--scenes", ",".join(scenes),
        "--config", config, "--size", f"{WIDTH}x{HEIGHT}", "--frame", "80", "--perf-frames", "8",
        "--perf-warmup", "4", "--timeout", "300", "--options", options,
    ]
    if export_directory is not None:
        command += ["--export-dir", str(export_directory)]
    env = dict(os.environ, LUX_USER_DATA_DIR=str(project.parent / "UserData"))
    subprocess.run(command, cwd=ROOT, env=env, check=True)
    return GOLDEN_ROOT / label


def check_image(path, bright_percentile=0.95):
    capture = Capture(path)
    values = capture.values()
    if (capture.width, capture.height) != (WIDTH, HEIGHT) or capture.channels < 3 or values is None:
        raise SystemExit(f"{path.name}: unexpected capture dimensions or format")
    if not all(math.isfinite(value) for value in values):
        raise SystemExit(f"{path.name}: captured non-finite values")
    if capture.component != UNORM8 and not capture.is_float():
        raise SystemExit(f"{path.name}: unsupported capture component format {capture.component}")

    scale = 1 / 255 if capture.component == UNORM8 else 1
    luminance = [(0.2126 * values[i] + 0.7152 * values[i + 1] + 0.0722 * values[i + 2]) * scale
                 for i in range(0, len(values), capture.channels)]
    ordered = sorted(luminance)
    contrast = ordered[int(bright_percentile * len(ordered))] - ordered[int(0.05 * len(ordered))]
    if contrast < 0.02:
        raise SystemExit(f"{path.name}: blank or almost uniform capture (percentile contrast {contrast:.4f})")
    write_png(path.with_suffix(".png"), capture.width, capture.height, to_rgba8(capture))
    print(f"PASS {path.name} is finite and shows image detail (percentile contrast {contrast:.3f})")
    return luminance


def check_samples(directory, label, config, runtime_config):
    project = prepare_project(directory, SCENES, runtime_config)
    # Keep the tracer active during the timing window. The renderer advances one sample per frame.
    options = f"{CAPTURE_OPTIONS},PathTracer=1,PathTracerBounces=6,PathTracerSamples=256"
    golden = run_golden(project, f"{label}-captures", SCENES, options, config)
    for scene in SCENES:
        check_image(golden / f"{scene}.lximg")
        summary = json.loads((golden / f"{scene}.perf.json").read_text(encoding="utf-8"))
        timing = summary["passes"].get("RTPathTrace", {})
        if not summary["complete"] or timing.get("gpuMs", 0) <= 0:
            raise SystemExit(f"{scene}: missing completed GPU path-trace timing")


def capture_player(package, executable, golden, name, bright_percentile=0.95):
    path = golden / f"{name}.lximg"
    path.unlink(missing_ok=True)
    env = dict(os.environ, LUX_USER_DATA_DIR=str(package.parent / "PlayerUserData"), LUX_NO_WATCHDOG="1",
               LUX_RUNTIME_CAPTURE=str(path), LUX_RUNTIME_CAPTURE_FRAME="120")
    runtime_logs = package / "Data/logs"
    existing_logs = set(runtime_logs.glob("LUX_*.log"))
    with (golden / f"{name}.log").open("w", encoding="utf-8") as log:
        try:
            subprocess.run([str(executable), f"--project={package}"], cwd=package, env=env,
                           stdout=log, stderr=subprocess.STDOUT, timeout=120, check=True)
        finally:
            for runtime_log in sorted(set(runtime_logs.glob("LUX_*.log")) - existing_logs):
                log.write(runtime_log.read_text(encoding="utf-8", errors="replace"))
    return check_image(path, bright_percentile)


def check_export(directory, label, config, runtime_config):
    project = prepare_project(directory, (WORKSHOP,), runtime_config)
    options = f"{CAPTURE_OPTIONS},PathTracer=0,Lightmaps=1,BakeLightmaps=32"
    golden = run_golden(project, f"{label}-bake-export", (WORKSHOP,), options, config, directory / "Export")
    check_image(golden / f"{WORKSHOP}.lximg", bright_percentile=0.995)
    metadata = (golden / f"{WORKSHOP}.export.yaml").read_text(encoding="utf-8")
    fields = dict(line.split(": ", 1) for line in metadata.splitlines() if ": " in line)
    package, executable = (Path(fields[name].strip().strip("'\"")) for name in ("Root", "Executable"))
    relative_atlas = Path("Assets/Lightmaps") / f"{WORKSHOP}.lxlm"
    source_atlas = project.parent / relative_atlas
    packaged_atlas = package / "Data" / relative_atlas
    if not source_atlas.is_file() or not packaged_atlas.is_file():
        raise SystemExit("Bake Workshop: missing source or packaged lightmap")
    if packaged_atlas.read_bytes() != source_atlas.read_bytes():
        raise SystemExit("Bake Workshop: packaged lightmap differs from the baked file")

    baked = capture_player(package, executable, golden, "PlayerBaked")
    disabled = packaged_atlas.with_suffix(".disabled")
    packaged_atlas.rename(disabled)
    try:
        # Narrow spotlights cover a small portion of the image in the direct-only control.
        unbaked = capture_player(package, executable, golden, "PlayerUnbaked", bright_percentile=0.995)
    finally:
        disabled.rename(packaged_atlas)
    # The player’s startup version text fades at the bottom according to wall-clock time.
    comparison_pixels = WIDTH * (HEIGHT * 3 // 4)
    light_gain = sum(a - b for a, b in zip(baked[:comparison_pixels], unbaked[:comparison_pixels])) / comparison_pixels
    if light_gain < 0.002:
        raise SystemExit(f"Bake Workshop: packaged lightmap adds too little indirect light (mean gain {light_gain:.4f})")
    print(f"PASS Bake Workshop's packaged lightmap adds indirect light in the standalone player (mean gain {light_gain:.4f})")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--config", choices=("debug", "release"), default="release")
    parser.add_argument("--runtime-config", choices=("debug", "release", "dist"), default="dist")
    parser.add_argument("--phase", choices=("captures", "export", "all"), default="all")
    parser.add_argument("--label", default="path-tracing-samples")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="path-tracing-samples-", dir=ROOT / "bin") as directory:
        directory = Path(directory)
        if args.phase in ("captures", "all"):
            check_samples(directory / "Captures", args.label, args.config, args.runtime_config)
        if args.phase in ("export", "all"):
            check_export(directory / "Bake", args.label, args.config, args.runtime_config)


if __name__ == "__main__":
    main()

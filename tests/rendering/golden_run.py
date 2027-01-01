#!/usr/bin/env python3
"""Capture and compare golden renderer images (see .claude/docs/Rendering.md § Golden image capture).

Capture a labelled set (one editor launch per scene / feature variant):

    golden_run.py --label nvrhi-baseline [--config release] [--features] [--scenes AudioDemo,Physics]
                  [--options MeshLODs=0] [--sync-validation] [--threading single|multi] [--timeout 900]

Compare two labelled sets (every capture present in both):

    golden_run.py --compare nvrhi-baseline p1 [--max-bad-percent 0.05]

Timing (<name>.perf.json) starts --perf-warmup frames after the image capture, drops frames where asset
streaming restarted (lostReadinessFrames), and records medians/percentiles plus the GPU, build and readiness
it was taken with; --compare reports timing per capture and flags pairs that were not taken the same way.

Captures land in bin/golden/<label>/ (not committed). Each run writes <name>.lximg, <name>.perf.json,
<name>.status and <name>.log; the label directory gets summary.json (status, timings and the
validation messages found in each log) and validation.txt (unique validation identifiers).
Validation output only exists in Debug builds, where the editor enables the Khronos layer.
"""

import argparse
import json
import os
import re
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
GOLDEN_ROOT = ROOT / "bin" / "golden"
COMPARE = Path(__file__).resolve().parent / "golden_compare.py"
DEFAULT_PROJECT = ROOT / "Editor" / "LuxSampleProject" / "LuxSample.luxproj"
DEFAULT_SCENES = ["AudioDemo", "Benchmark", "Physics", "LaptopStart", "SkyDiver", "MaterialShowcase"]

STARTUP_OOM_RETRIES = 2
STARTUP_OOM_WAIT_SECONDS = 8
STARTUP_OOM_MARKERS = ("vmaAllocateMemory(): failed", "the GPU is most likely out of memory")


def startup_out_of_memory(log_path):
    """True when the editor log shows a device-memory allocation failure before the capture produced a status."""
    try:
        text = Path(log_path).read_text(encoding="utf-8", errors="replace")
    except OSError:
        return False
    return any(marker in text for marker in STARTUP_OOM_MARKERS)

# One extra capture of the first scene per entry, each changing one renderer option from its default.
FEATURE_VARIANTS = {
    "noSSR": "SSR=0",
    "noGTAO": "GTAO=0",
    "noBloom": "Bloom=0",
    "DOF": "DOF=1",
    "SMAA": "SMAA=1",
    "colliders": "Colliders=1",
    "debugCategories": "DebugCategories=1",
    "noVRS": "VRS=0",
    "noOcclusionCulling": "OcclusionCulling=0",
    "noSoftShadows": "SoftShadows=0",
    "PCSS": "PCSS=1",
    "GTAOBitmask": "GTAOBitmask=1",
    "moving": "MoveEntities=256",
    "settling": "MoveEntities=256,MoveStop=2",
    "asyncCompute": "AsyncCompute=1",
    "meshShaders": "MeshShaders=1",
    "noMeshLODs": "MeshLODs=0",
}

VALIDATION_LINE = re.compile(r"Vulkan (performance )?validation (error|warning)")
VALIDATION_ID = re.compile(r"\b(VUID-[A-Za-z0-9_-]+|UNASSIGNED-[A-Za-z0-9_.-]+|SYNC-[A-Za-z0-9_-]+|BestPractices-[A-Za-z0-9_-]+)")


def editor_command(config):
    if os.name == "nt":
        exe = ROOT / "bin" / f"{config.capitalize()}-windows-x86_64" / "Editor" / "Editor.exe"
        return [str(exe)], ROOT / "Editor"
    return [str(ROOT / "scripts" / "Linux-Run.sh"), config], ROOT


def run_capture(label_dir, name, scene, options, args, selftest):
    env = dict(os.environ)
    env.update({
        "LUX_GOLDEN_DIR": str(label_dir),
        "LUX_GOLDEN_SCENE": f"Scenes/{scene}.luxscene",
        "LUX_GOLDEN_NAME": name,
        "LUX_GOLDEN_PROJECT": str(args.project.resolve()),
        "LUX_GOLDEN_SIZE": args.size,
        "LUX_GOLDEN_FRAME": str(args.frame),
        "LUX_GOLDEN_PERF_FRAMES": str(args.perf_frames),
        "LUX_GOLDEN_PERF_WARMUP": str(args.perf_warmup),
        "LUX_GOLDEN_OPTIONS": options,
        "LUX_GOLDEN_SELFTEST": "1" if selftest else "0",
        "LUX_GOLDEN_PLAY": "plain" if args.play_plain else "1" if args.play else "0",
        "LUX_SKIP_BUILD": "1",
    })
    # Set explicitly so a parent process cannot accidentally request another export.
    env["LUX_GOLDEN_EXPORT_DIR"] = str((args.export_dir / name).resolve()) if args.export_dir else ""
    # The runner kills an editor that times out; that is not a crash to report with a dialog.
    env["LUX_NO_WATCHDOG"] = "1"
    if args.threading:
        env["LUX_THREADING_POLICY"] = args.threading.capitalize()
    if args.sync_validation:
        env["VK_LAYER_VALIDATE_SYNC"] = "1"

    ui_path = label_dir / f"{name}.audio-settings-ui.txt"
    if args.audio_settings_ui:
        env["LUX_AUDIO_SETTINGS_SELFTEST"] = str(ui_path.resolve())

    status_path = label_dir / f"{name}.status"
    if status_path.exists():
        status_path.unlink()

    command, cwd = editor_command(args.config)
    log_path = label_dir / f"{name}.log"
    started = time.monotonic()
    started_wall = time.time_ns()
    exit_code = None
    for attempt in range(STARTUP_OOM_RETRIES + 1):
        with open(log_path, "w", encoding="utf-8", errors="replace") as log:
            try:
                completed = subprocess.run(command, cwd=cwd, env=env, stdout=log, stderr=subprocess.STDOUT, timeout=args.timeout, check=False)
                exit_code = completed.returncode
                timed_out = False
            except subprocess.TimeoutExpired:
                timed_out = True
        # The previous editor's VRAM can still be draining when the next one starts (observed on an RTX 4070 Ti
        # with 10 GB free afterwards): a startup allocation failure is retried, and always reported.
        if timed_out or exit_code == 0 or attempt == STARTUP_OOM_RETRIES or not startup_out_of_memory(log_path):
            break
        print(f"  {name}: startup device-memory failure, retrying after {STARTUP_OOM_WAIT_SECONDS}s ({attempt + 1}/{STARTUP_OOM_RETRIES})", flush=True)
        time.sleep(STARTUP_OOM_WAIT_SECONDS)
    elapsed = time.monotonic() - started

    status = "TIMEOUT" if timed_out else "CRASHED"
    reason = ""
    if status_path.exists():
        lines = status_path.read_text(encoding="utf-8", errors="replace").splitlines()
        status = lines[0] if lines else "CRASHED"
        reason = lines[1] if len(lines) > 1 else ""

    if timed_out:
        reason = "Editor did not complete the capture before the timeout"
    elif exit_code != 0:
        status = "CRASHED"
        reason = f"Editor exited with code {exit_code} (0x{exit_code & 0xffffffff:08X})"
    elif status == "CRASHED":
        reason = "Editor exited with code 0 before writing capture status"

    if args.play and status == "OK":
        audio_path = label_dir / f"{name}.audio.yaml"
        try:
            artifact = audio_path.stat()
            if artifact.st_size == 0 or artifact.st_mtime_ns < started_wall - 2_000_000_000:
                raise RuntimeError("empty or stale Soundwave Play artifact")
        except (OSError, RuntimeError) as error:
            status, reason = "FAILED", str(error)

    if args.export_dir and status == "OK":
        try:
            artifact = (label_dir / f"{name}.export.yaml").stat()
            if artifact.st_size == 0 or artifact.st_mtime_ns < started_wall - 2_000_000_000:
                raise RuntimeError("empty or stale runtime export metadata")
        except (OSError, RuntimeError) as error:
            status, reason = "FAILED", str(error)

    if args.audio_settings_ui and status == "OK":
        try:
            artifact = ui_path.stat()
            if artifact.st_size == 0 or artifact.st_mtime_ns < started_wall - 2_000_000_000:
                raise RuntimeError("empty or stale acoustic settings UI artifact")
            report = ui_path.read_text(encoding="utf-8").strip()
            if report != "PASS":
                raise RuntimeError(f"acoustic settings UI check failed: {report}")
        except (OSError, RuntimeError, UnicodeError) as error:
            status, reason = "FAILED", str(error)

    log_text = log_path.read_text(encoding="utf-8", errors="replace")
    validation_lines = len(VALIDATION_LINE.findall(log_text))
    validation_ids = sorted(set(VALIDATION_ID.findall(log_text)))

    result = {
        "name": name,
        "scene": scene,
        "play": args.play,
        "exportDirectory": str(args.export_dir) if args.export_dir else None,
        "audioSettingsUI": args.audio_settings_ui,
        "options": options,
        "status": status,
        "reason": reason,
        "exitCode": exit_code,
        "seconds": round(elapsed, 1),
        "validationMessages": validation_lines,
        "validationIds": validation_ids,
    }
    perf_path = label_dir / f"{name}.perf.json"
    try:
        if perf_path.stat().st_mtime_ns >= started_wall:
            result["perf"] = json.loads(perf_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError):
        result["perf"] = None

    print(f"  {name:<32} {status:<8} {elapsed:6.1f}s  validation={validation_lines}  {reason}")
    for note in perf_notes(result.get("perf")):
        print(f"  {'':<32} {note}")
    return result


def perf_notes(perf):
    """One line of timing and any reason the timing is not trustworthy."""
    if not perf:
        return []
    frame, gpu = perf.get("frameStats") or {}, perf.get("gpuStats") or {}
    notes = []
    if frame and gpu:
        notes.append(f"frame median {frame['median']:.3f} ms (p95 {frame['p95']:.3f}), gpu median {gpu['median']:.3f} ms "
                     f"(p95 {gpu['p95']:.3f}); {perf.get('frames', 0)} frames after {perf.get('warmupFrames', 0)} warm-up, "
                     f"ready after {perf.get('readyAfterFrames', '?')}")
    if perf.get("complete") is False:
        notes.append(f"WARNING: incomplete, only {perf.get('frames', 0)} usable frames")
    if perf.get("lostReadinessFrames", 0):
        notes.append(f"WARNING: asset streaming restarted during {perf['lostReadinessFrames']} timed frame(s); those were dropped")
    return notes


def capture(args):
    label_dir = GOLDEN_ROOT / args.label
    label_dir.mkdir(parents=True, exist_ok=True)

    def with_options(options):
        return ",".join(part for part in (args.options, options) if part)

    runs = [(scene, scene, with_options("")) for scene in args.scenes]
    if args.features:
        first = args.scenes[0]
        runs += [(f"{first}__{variant}", first, with_options(options)) for variant, options in FEATURE_VARIANTS.items()]

    print(f"Capturing {len(runs)} run(s) into {label_dir} ({args.config})")
    results = [run_capture(label_dir, name, scene, options, args, selftest=(index == 0)) for index, (name, scene, options) in enumerate(runs)]

    ids = sorted({vid for result in results for vid in result["validationIds"]})
    (label_dir / "validation.txt").write_text("\n".join(ids) + ("\n" if ids else ""), encoding="utf-8")
    summary = {"label": args.label, "config": args.config, "size": args.size, "threading": args.threading or "setting", "runs": results}
    (label_dir / "summary.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")

    failed = [result["name"] for result in results if result["status"] != "OK"]
    if failed:
        print(f"{len(failed)} capture(s) did not finish: {', '.join(failed)}")
        return 1
    print(f"All {len(results)} capture(s) finished; {len(ids)} unique validation id(s)")
    return 0


def compare(args):
    dir_a, dir_b = GOLDEN_ROOT / args.compare[0], GOLDEN_ROOT / args.compare[1]
    names = sorted(path.stem for path in dir_a.glob("*.lximg"))
    if not names:
        print(f"No captures in {dir_a}")
        return 1

    diff_dir = GOLDEN_ROOT / f"diff-{args.compare[0]}-vs-{args.compare[1]}"
    diff_dir.mkdir(parents=True, exist_ok=True)

    failures = 0
    for name in names:
        other = dir_b / f"{name}.lximg"
        if not other.exists():
            print(f"  {name:<32} MISSING in {dir_b.name}")
            failures += 1
            continue
        command = [sys.executable, str(COMPARE), str(dir_a / f"{name}.lximg"), str(other),
                   "--max-bad-percent", str(args.max_bad_percent), "--diff", str(diff_dir / f"{name}.png")]
        output = subprocess.run(command, capture_output=True, text=True, check=False)
        print(f"  {name:<32} {output.stdout.strip() or output.stderr.strip()}")
        if output.returncode != 0:
            failures += 1

    # Timing: only meaningful when both runs were taken the same way.
    for name in names:
        perf_a, perf_b = dir_a / f"{name}.perf.json", dir_b / f"{name}.perf.json"
        if not (perf_a.exists() and perf_b.exists()):
            continue
        a, b = json.loads(perf_a.read_text(encoding="utf-8")), json.loads(perf_b.read_text(encoding="utf-8"))
        problems = [f"{key} differs ({a.get(key)} vs {b.get(key)})" for key in ("gpu", "build", "width", "height") if a.get(key) != b.get(key)]
        problems += [f"{label} incomplete" for label, perf in ((dir_a.name, a), (dir_b.name, b)) if perf.get("complete") is False]
        problems += [f"{label} lost readiness" for label, perf in ((dir_a.name, a), (dir_b.name, b)) if perf.get("lostReadinessFrames", 0)]
        gpu_a, gpu_b = (a.get("gpuStats") or {}).get("median"), (b.get("gpuStats") or {}).get("median")
        timing = f"gpu median {gpu_a:.3f} -> {gpu_b:.3f} ms ({(gpu_b - gpu_a) / gpu_a * 100.0:+.1f}%)" if gpu_a and gpu_b else "no gpu stats"
        print(f"  {name:<32} {timing}" + (f"  NOT COMPARABLE: {'; '.join(problems)}" if problems else ""))

    ids_a = set((dir_a / "validation.txt").read_text().split()) if (dir_a / "validation.txt").exists() else set()
    ids_b = set((dir_b / "validation.txt").read_text().split()) if (dir_b / "validation.txt").exists() else set()
    new_ids = sorted(ids_b - ids_a)
    if new_ids:
        print(f"New validation ids in {dir_b.name}: {', '.join(new_ids)}")

    passed = failures == 0 and not new_ids
    print(f"{'PASS' if passed else 'FAIL'}: {len(names) - failures}/{len(names)} captures match; diffs in {diff_dir}")
    return 0 if passed else 1


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--label", help="capture into bin/golden/<label>")
    parser.add_argument("--compare", nargs=2, metavar=("A", "B"), help="compare two labelled sets")
    parser.add_argument("--config", default="release", choices=["debug", "release", "dist"])
    parser.add_argument("--project", type=Path, default=DEFAULT_PROJECT)
    parser.add_argument("--scenes", type=lambda s: [x for x in s.split(",") if x], default=DEFAULT_SCENES)
    parser.add_argument("--play", action="store_true", help="enter normal Play and verify Soundwave LF reaches Scene and the voices")
    parser.add_argument("--play-plain", action="store_true", help="capture in Play, without the audio checks")
    parser.add_argument("--export-dir", type=Path, help="export through the normal editor pipeline after capture into this empty parent/name folder")
    parser.add_argument("--audio-settings-ui", action="store_true",
                        help="exercise actual Soundwave numeric controls, bounds, toggle and settings serialization before editor frames")
    parser.add_argument("--features", action="store_true", help="also capture the first scene once per feature variant")
    parser.add_argument("--options", default="", help="renderer options for every run, e.g. MeshLODs=0,SSR=0 (LUX_GOLDEN_OPTIONS)")
    parser.add_argument("--size", default="1280x720")
    parser.add_argument("--frame", type=int, default=300)
    parser.add_argument("--perf-frames", type=int, default=300)
    parser.add_argument("--perf-warmup", type=int, default=30, help="frames rendered after the image capture before timing")
    parser.add_argument("--timeout", type=int, default=900, help="seconds per editor launch")
    parser.add_argument("--threading", choices=["single", "multi"],
                        help="force the editor's threading policy for these launches (default: the user setting)")
    parser.add_argument("--sync-validation", action="store_true", help="enable synchronization validation (Debug builds)")
    parser.add_argument("--max-bad-percent", type=float, default=0.05)
    args = parser.parse_args()

    if args.compare:
        return compare(args)
    if args.label:
        return capture(args)
    parser.error("pass --label or --compare")


if __name__ == "__main__":
    sys.exit(main())

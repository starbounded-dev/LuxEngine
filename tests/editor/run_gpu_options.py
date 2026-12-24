#!/usr/bin/env python3
"""The optional GPU paths must draw what the paths they replace draw.

    python tests/editor/run_gpu_options.py [--config release] [--only meshlets ...]

Each case captures a scene with the option off and on (tests/rendering/golden_run.py), checks in the log that
the GPU path really ran, and compares the two images. GPU picking is compared with the CPU ray instead.
Scenes made for a case are written into the sample project as _GPUTest* and removed afterwards.
"""
import argparse
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "Editor" / "LuxSampleProject"
SCENES = PROJECT / "Assets" / "Scenes"
GOLDEN = ROOT / "tests" / "rendering" / "golden_run.py"
COMPARE = ROOT / "tests" / "rendering" / "golden_compare.py"
TEMP_PROJECT = PROJECT / "_GPUTest.luxproj"
TEMP_PROJECT_2D = PROJECT / "_GPUTest2D.luxproj"

# name: (scene, renderer options for both runs, options added to the "on" run, "on" project, log line of the path)
CASES = {
    "meshlets": ("Benchmark", "MeshShaders=0", "MeshShaders=1", TEMP_PROJECT, "Mesh shaders: drawing with meshlets"),
    "mergeddraws": ("Benchmark", "MeshShaders=0", "MergedDraws=1", TEMP_PROJECT, "Merged draws:"),
    "animatedculling": ("LuxBipedWalk", "", "GPUAnimatedCulling=1", TEMP_PROJECT, "GPU animated culling:"),
    "particles2d": ("_GPUTestParticles2D", "FreezeAfter=90", "", TEMP_PROJECT_2D, "GPU 2D particles:"),
}


def cube(uuid, name, x, y, size):
    return f"""  - Entity: {uuid}
    TagComponent:
      Tag: {name}
    Parent: 0
    Children:
      []
    TransformComponent:
      Position: [{x}, {y}, 0]
      Rotation: [0, 0, 0]
      Scale: [{size}, {size}, {size}]
    StaticMeshComponent:
      AssetID: Meshes/Source/Default/Cube.gltf
      Visible: true
"""


def write_fixtures():
    project = (PROJECT / "LuxSample.luxproj").read_text(encoding="utf-8")
    project = re.sub(r"MeshShaders: \w+", "MeshShaders: false", project)  # the baseline; a case turns it on
    TEMP_PROJECT.write_text(project, encoding="utf-8")
    TEMP_PROJECT_2D.write_text(re.sub(r"( +)MeshShaders: \w+\n", r"\g<0>\1GPU2DParticles: true\n", project), encoding="utf-8")

    stress = (SCENES / "ParticleStress.luxscene").read_text(encoding="utf-8")
    (SCENES / "_GPUTestParticles2D.luxscene").write_text(stress.replace("RenderMode: 0", "RenderMode: 1"), encoding="utf-8")

    camera = stress[stress.index("  - Entity: 16200000000004009999"):stress.index("  - Entity: 16200000000004100000")]
    camera = camera.replace("Position: [0, 1.5, 3.5]", "Position: [0, 0, 9]").replace("Rotation: [-0.12, 0, 0]", "Rotation: [0, 0, 0]")
    pick = "FormatVersion: 1\nScene: _GPUTestPick\nEntities:\n" + camera
    pick += cube(16300000000000000001, "Left", -3, 0, 2) + cube(16300000000000000002, "Middle", 0, 0, 2)
    pick += cube(16300000000000000003, "Right", 3, 0, 2)
    (SCENES / "_GPUTestPick.luxscene").write_text(pick, encoding="utf-8")

    # 64 systems of 6000: more slots than the particle buffers start with, so they have to grow.
    system = stress[stress.index("  - Entity: 16200000000004100000"):stress.index("  - Entity: 16200000000004100001")]
    system = system.replace("RenderMode: 0", "RenderMode: 1").replace("Speed: [3, 5.5]", "Speed: [1.5, 2.5]")
    many = "FormatVersion: 1\nScene: _GPUTestBudget\nEntities:\n" + camera
    for i in range(64):
        many += (system.replace("16200000000004100000", str(16400000000000000000 + i)).replace("Seed: 1", f"Seed: {i + 1}")
                 .replace("Position: [-3.5, 0.1, -2]", f"Position: [{-7 + 2 * (i % 8)}, {-4.5 + 1.2 * (i // 8)}, 0]"))
    (SCENES / "_GPUTestBudget.luxscene").write_text(many, encoding="utf-8")


def remove_fixtures():
    for path in [TEMP_PROJECT, TEMP_PROJECT_2D, *SCENES.glob("_GPUTest*.luxscene")]:
        path.unlink(missing_ok=True)


def capture(label, scene, options, project, config, env):
    command = [sys.executable, str(GOLDEN), "--label", label, "--scenes", scene, "--config", config, "--project", str(project),
               "--perf-frames", "30", "--timeout", "400"]
    if options:
        command += ["--options", options]
    subprocess.run(command, cwd=ROOT, env=env, check=True)
    return ROOT / "bin" / "golden" / label


def image_case(name, config, env):
    scene, base, extra, project, marker = CASES[name]
    off = capture(f"gpuopt-{name}-off", scene, base, TEMP_PROJECT, config, env)
    on = capture(f"gpuopt-{name}-on", scene, ",".join(filter(None, (base, extra))), project, config, env)
    if marker not in (on / f"{scene}.log").read_text(encoding="utf-8", errors="replace"):
        return f"the GPU path did not run (no '{marker}' in {on / (scene + '.log')})"
    if marker in (off / f"{scene}.log").read_text(encoding="utf-8", errors="replace"):
        return "the GPU path ran with the option off"
    # Overlapping particles blend in another order on the GPU: about 1% of their pixels differ. Missing ones would be far more.
    allowed = "0.1" if name == "particles2d" else "0.05"
    diff = subprocess.run([sys.executable, str(COMPARE), str(off / f"{scene}.lximg"), str(on / f"{scene}.lximg"),
                           "--max-bad-percent", allowed], capture_output=True, text=True)
    print(diff.stdout.strip() or diff.stderr.strip())
    return "" if diff.returncode == 0 else "the images differ"


def pick_case(config, env):
    points = ":".join(f"{(x + 0.5) / 9:.4f}/{(y + 0.5) / 5:.4f}" for y in range(5) for x in range(9))
    out = capture("gpuopt-picking", "_GPUTestPick", f"Pick={points}", TEMP_PROJECT, config, env)
    report = (out / "_GPUTestPick.pick.txt").read_text(encoding="utf-8")
    print(report)
    rows = [line.split("\t") for line in report.splitlines()]
    if len(rows) != 45:
        return f"expected 45 picks, got {len(rows)}"
    wrong = [row for row in rows if row[1] != row[2]]
    if wrong:
        return f"GPU and CPU picks differ at {[row[0] for row in wrong]}"
    hit = {row[1] for row in rows} - {"-"}
    return "" if hit == {"Left", "Middle", "Right"} else f"expected to hit the three cubes, hit {sorted(hit)}"


def budget_case(config, env):
    out = capture("gpuopt-particlebudget", "_GPUTestBudget", "FreezeAfter=90", TEMP_PROJECT_2D, config, env)
    log = (out / "_GPUTestBudget.log").read_text(encoding="utf-8", errors="replace")
    if "Particles: GPU buffers grown to" not in log:
        return "the particle buffers did not grow"
    return "some systems were never drawn" if "some systems are not drawn" in log else ""


def main():
    names = [*CASES, "particlebudget", "picking"]
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--config", default="release", choices=["debug", "release"])
    parser.add_argument("--only", nargs="+", choices=names, default=names)
    args = parser.parse_args()

    env = dict(os.environ)
    env.setdefault("LUX_USER_DATA_DIR", tempfile.mkdtemp(prefix="lux-gpu-options-"))
    failures = []
    try:
        write_fixtures()
        for name in args.only:
            if name in CASES:
                error = image_case(name, args.config, env)
            else:
                error = {"picking": pick_case, "particlebudget": budget_case}[name](args.config, env)
            print(f"{'FAIL' if error else 'PASS'}  {name}  {error}", flush=True)
            if error:
                failures.append(name)
    finally:
        remove_fixtures()
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())

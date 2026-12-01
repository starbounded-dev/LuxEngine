#!/usr/bin/env python3
"""Compare realtime probe leakage across a thin wall with visibility weighting on and off."""

import argparse
import json
import math
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

import numpy as np

from golden_run import DEFAULT_PROJECT, GOLDEN_ROOT, ROOT
from make_path_tracing_samples import camera, mesh
from make_rt_scenes import entity
from run_rt_sampling_check import check, load_image


SCENE = "ProbeThinWall"
WHITE = "Materials/GI/GI_White.lmat"
EMITTER = "Materials/GI/GI_Emit.lmat"


def prepare_fixture(directory):
    assets = directory / "Assets"
    source = DEFAULT_PROJECT.parent / "Assets"
    for relative in (WHITE, EMITTER, "Meshes/Source/Default/Cube.gltf", "Meshes/Source/Default/Cube.bin"):
        destination = assets / relative
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source / relative, destination)

    objects = [
        camera((0, 7.5, 0), -math.pi / 2, ortho_size=5.5),
        entity("Unlit sky", (0, 0, 0), body="""    SkyLightComponent:
      EnvironmentMap: 0
      Intensity: 0
      DynamicSky: false
"""),
        mesh("White receiver", (0, -0.05, 0), (4.8, 0.1, 5.0), WHITE),
        mesh("Thin partition", (0, 1.5, 0), (0.05, 3.0, 5.0), WHITE),
        mesh("Emitter on the left", (-1.8, 0.68, 0), (0.1, 1.2, 4.2), EMITTER),
    ]
    scenes = assets / "Scenes"
    scenes.mkdir()
    (scenes / f"{SCENE}.luxscene").write_text(
        f"FormatVersion: 1\nScene: {SCENE}\nEntities:\n" + "".join(objects), encoding="utf-8"
    )
    project = directory / f"{SCENE}.luxproj"
    project.write_text(f"""FormatVersion: 1
Project:
  Name: {SCENE}
  AssetDirectory: Assets
  AssetRegistry: Assets/AssetRegistry.lzr
  StartScene: Scenes/{SCENE}.luxscene
  AutoSave: false
""", encoding="utf-8")
    return project


def capture(directory, project, name, config, options):
    label = f"{directory.name}/{name}"
    command = [
        sys.executable, str(Path(__file__).with_name("golden_run.py")),
        "--label", label, "--project", str(project), "--scenes", SCENE,
        "--config", config, "--size", "640x360", "--frame", "95",
        "--perf-frames", "6", "--perf-warmup", "4",
        # Four probe columns place the partition between two columns.
        "--options", f"PrimaryCamera=1,Bloom=0,DOF=0,Lightmaps=0,GIProbeSpacing=1.75,{options}",
    ]
    if config == "debug":
        command.append("--sync-validation")
    env = dict(os.environ, LUX_USER_DATA_DIR=str(directory / "UserData"))
    subprocess.run(command, cwd=ROOT, env=env, check=True)
    output = directory / name
    run, = json.loads((output / "summary.json").read_text(encoding="utf-8"))["runs"]
    check(run["status"] == "OK" and run["validationMessages"] == 0 and not run["validationIds"],
          f"{name} capture passed Vulkan validation")
    image = load_image(output / f"{SCENE}.lximg")
    return image @ np.array([0.2126, 0.7152, 0.0722])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--config", choices=("debug", "release"), default="debug")
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()
    GOLDEN_ROOT.mkdir(parents=True, exist_ok=True)
    directory = Path(tempfile.mkdtemp(prefix="realtime-gi-visibility-", dir=GOLDEN_ROOT))
    try:
        project = prepare_fixture(directory / "Fixture")
        off = capture(directory, project, "probe-off", args.config, "RealtimeGI=0")
        plain = capture(directory, project, "probe-unweighted", args.config, "RealtimeGI=1,GIProbeVisibility=0")
        weighted = capture(directory, project, "probe-weighted", args.config, "RealtimeGI=1,GIProbeVisibility=1")
        shadow = np.s_[115:245, 325:345]
        lit = np.s_[115:245, 243:273]
        leaked_plain = float((plain - off)[shadow].mean())
        leaked_weighted = float((weighted - off)[shadow].mean())
        left_plain = float((plain - off)[lit].mean())
        left_weighted = float((weighted - off)[lit].mean())
        check(leaked_plain > 0.025 and leaked_weighted < leaked_plain * 0.65,
              f"probe visibility reduces leakage past the wall ({leaked_plain:.4f} to {leaked_weighted:.4f})")
        check(left_plain > 0.05 and left_weighted > left_plain * 0.65,
              f"the lit side still receives indirect lighting ({left_plain:.4f} to {left_weighted:.4f})")
        print(f"MEASURED: probe leak past the wall {leaked_plain:.4f} unweighted, {leaked_weighted:.4f} weighted "
              f"({100.0 * (1.0 - leaked_weighted / leaked_plain):.0f}% lower); lit side {left_plain:.4f} unweighted, {left_weighted:.4f} weighted")

        # Screen-space GI traces from the visible surface, so light reaching the shadowed side must come through the wall's geometry:
        # per-pixel RTGI and the radiance cascades must not leak past the partition either.
        for name, options in (("rtgi", "RTGI=1,RTGINRD=0"), ("cascades", "RTGI=1,RTGINRD=0,RTGICascades=1")):
            traced = capture(directory, project, f"{name}", args.config, options)
            leaked = float((traced - off)[shadow].mean())
            received = float((traced - off)[lit].mean())
            print(f"MEASURED: {name} leak past the wall {leaked:.4f}, lit side {received:.4f}")
            check(received > 0.02, f"{name} lights the emitter side ({received:.4f})")
            check(leaked < max(leaked_plain * 0.65, 0.02) and leaked < received * 0.5,
                  f"{name} does not leak through the thin wall ({leaked:.4f} against {received:.4f} on the lit side)")
    finally:
        if args.keep:
            print(f"Captures saved under {directory}")
        else:
            shutil.rmtree(directory)


if __name__ == "__main__":
    main()

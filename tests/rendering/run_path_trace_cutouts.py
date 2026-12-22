#!/usr/bin/env python3
"""Verify primary and shadow rays through ordinary masked materials."""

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

import make_rt_scenes as fixtures
from golden_compare import write_png
from golden_run import DEFAULT_PROJECT, GOLDEN_ROOT, ROOT
from make_path_tracing_samples import camera, mesh
from run_rt_sampling_check import check, load_image


def write_material(assets, name, color, emission, alpha_mode="Opaque", textured=False):
    relative = f"Materials/{name}.lmat"
    albedo_map = "Textures/Checker.png" if textured else "0"
    (assets / relative).write_text(f"""FormatVersion: 1
Material:
  Transparent: false
  AlbedoColor: {color}
  EmissiveColor: {color}
  Emission: {emission}
  UseNormalMap: false
  Metalness: 0
  Roughness: 0.8
  AlphaMode: {alpha_mode}
  AlphaThreshold: 0.5
  TwoSided: true
  AlbedoMap: {albedo_map}
  NormalMap: 0
  MetalnessMap: 0
  RoughnessMap: 0
  MaterialFlags: 66
""", encoding="utf-8")
    return relative


def prepare_fixture(directory):
    assets = directory / "Assets"
    mesh_folder = Path("Meshes/Source/Default")
    for folder in ("Textures", "Materials", "Scenes", mesh_folder):
        (assets / folder).mkdir(parents=True, exist_ok=True)
    for name in ("Plane.gltf", "Plane.bin", "Cube.gltf", "Cube.bin"):
        relative = mesh_folder / name
        shutil.copy2(DEFAULT_PROJECT.parent / "Assets" / relative, assets / relative)

    size = 128
    checker = bytearray()
    for y in range(size):
        for x in range(size):
            alpha = 255 if (x // 32 + y // 32) % 2 else 0
            checker.extend((255, 255, 255, alpha))
    write_png(assets / "Textures/Checker.png", size, size, checker)

    red = "[1, 0.03, 0.03]"
    cutout_emitter = write_material(assets, "CutoutEmitter", red, 2, alpha_mode="Cutout", textured=True)
    opaque_emitter = write_material(assets, "OpaqueEmitter", red, 2, textured=True)
    blue = write_material(assets, "BlueBackdrop", "[0.02, 0.05, 1]", 1.5)
    matte = write_material(assets, "WhiteReceiver", "[0.8, 0.8, 0.8]", 0)
    blocker = write_material(assets, "OpaqueBlocker", "[0.05, 0.05, 0.05]", 0, textured=True)
    cutout_blocker = write_material(assets, "CutoutBlocker", "[0.05, 0.05, 0.05]", 0,
                                    alpha_mode="Cutout", textured=True)
    vertical = (math.pi / 2, 0, 0)
    dark_sky = fixtures.entity("No sky contribution", (0, 0, 0), body="""    SkyLightComponent:
      EnvironmentMap: 0
      Intensity: 0
      DynamicSky: false
""")
    primary = [
        camera((0, 2, 8), 0.0, ortho_size=4), dark_sky,
        mesh("Blue backdrop", (0, 2, -2), (7.5, 4.4, 0.1), blue),
        mesh("Masked red emitter", (-1.2, 2, 0), (2, 1, 2), cutout_emitter, shape="Plane", rotation=vertical),
        mesh("Opaque red emitter", (1.2, 2, 0), (2, 1, 2), opaque_emitter, shape="Plane", rotation=vertical),
    ]
    shadow = [
        camera((0, 4.5, 6), -math.atan2(4.5, 6), ortho_size=6), dark_sky,
        fixtures.entity("Overhead sun", (0, 0, 0), rot=(-math.pi / 2, 0, 0), body="""    DirectionalLightComponent:
      Intensity: 3
      Radiance: [1, 1, 1]
      Unit: 0
      UseColorTemperature: false
      CastsShadows: true
"""),
        fixtures.floor(matte, (10, 0.1, 9)),
        mesh("Masked blocker", (-1.5, 2, 0), (2, 1, 2), cutout_blocker, shape="Plane"),
        mesh("Opaque blocker", (1.5, 2, 0), (2, 1, 2), blocker, shape="Plane"),
    ]
    for name, entities in (("CutoutPrimary", primary), ("CutoutShadow", shadow)):
        (assets / "Scenes" / f"{name}.luxscene").write_text(
            f"FormatVersion: 1\nScene: {name}\nEntities:\n" + "".join(entities), encoding="utf-8"
        )
    project = directory / "AlphaCutouts.luxproj"
    project.write_text("""FormatVersion: 1
Project:
  Name: AlphaCutouts
  AssetDirectory: Assets
  AssetRegistry: Assets/AssetRegistry.lzr
  StartScene: Scenes/CutoutPrimary.luxscene
  AutoSave: false
""", encoding="utf-8")
    return project


def verify_captures(folder):
    summary = json.loads((folder / "summary.json").read_text(encoding="utf-8"))
    check(all(run["status"] == "OK" and not run["validationIds"] and run["validationMessages"] == 0
              for run in summary["runs"]), "captures pass Vulkan validation")
    primary = load_image(folder / "CutoutPrimary.lximg")
    check(primary.shape == (360, 640, 3), "authored orthographic camera preserves fixture framing")
    masked = primary[110:250, 143:281]
    opaque = primary[110:250, 359:497]
    mask_red = float(np.mean(masked[..., 0] > masked[..., 2] + 0.15))
    mask_blue = float(np.mean(masked[..., 2] > masked[..., 0] + 0.15))
    opaque_red = float(np.mean(opaque[..., 0] > opaque[..., 2] + 0.15))
    check(0.33 < mask_red < 0.65 and 0.33 < mask_blue < 0.65 and opaque_red > 0.95,
          f"masked emitter reveals blue through its holes ({mask_red:.1%} red, {mask_blue:.1%} blue) "
          f"and the opaque instance sharing its BLAS stays red ({opaque_red:.1%})")

    shadow = load_image(folder / "CutoutShadow.lximg")
    luminance = shadow @ np.array([0.2126, 0.7152, 0.0722])
    masked_mean = float(luminance[156:204, 181:279].mean())
    opaque_mean = float(luminance[156:204, 361:459].mean())
    check(masked_mean > opaque_mean + 0.06,
          f"the projected shadow transmits light through alpha holes ({masked_mean:.4f} vs {opaque_mean:.4f})")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--config", choices=("debug", "release"), default="release")
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()
    GOLDEN_ROOT.mkdir(parents=True, exist_ok=True)
    run = Path(tempfile.mkdtemp(prefix="path-trace-cutouts-", dir=GOLDEN_ROOT))
    try:
        project = prepare_fixture(run / "Fixture")
        command = [
            sys.executable, str(Path(__file__).with_name("golden_run.py")), "--label", run.name,
            "--config", args.config, "--project", str(project), "--scenes", "CutoutPrimary,CutoutShadow",
            "--size", "640x360", "--frame", "80", "--perf-frames", "8", "--perf-warmup", "4",
            "--options", "PrimaryCamera=1,PathTracer=1,PathTracerSamples=32,PathTracerBounces=2,"
                         "PTMeshLights=1,Bloom=0,DOF=0,Lightmaps=0",
        ]
        if args.config == "debug":
            command.append("--sync-validation")
        env = dict(os.environ, LUX_USER_DATA_DIR=str(run / "UserData"))
        subprocess.run(command, cwd=ROOT, env=env, check=True)
        verify_captures(run)
    finally:
        if args.keep:
            print(f"Captures saved under {run}")
        else:
            shutil.rmtree(run)


if __name__ == "__main__":
    main()

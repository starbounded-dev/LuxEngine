#!/usr/bin/env python3
"""Build and run the headless cloud checks (tests/clouds/ChecksClouds.cpp). Windows only.

No window and no GPU. Needs the solution built in the same configuration first. The test project is derived
from Editor.vcxproj the same way as tests/2d/run_2d_checks.py, which this reuses.
"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "2d"))
from run_2d_checks import BACKSLASH, ROOT, derive_project, find_msbuild


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--config", default="Debug", choices=["Debug", "Release"])
    parser.add_argument("--no-build", action="store_true", help="run the last build")
    args = parser.parse_args()

    core = ROOT / "bin" / (args.config + "-windows-x86_64") / "Core" / "Core.lib"
    if not core.is_file():
        sys.exit("Build Lux.sln (" + args.config + ") first: " + str(core) + " is missing")

    output = ROOT / "bin" / "cloud-checks" / args.config
    exe = output / "bin" / "ChecksClouds.exe"
    if not args.no_build:
        project = derive_project(args.config, output, ROOT / "tests/clouds/ChecksClouds.cpp")
        command = [find_msbuild(), str(project), "-nologo", "-v:minimal", "-p:Configuration=" + args.config, "-p:Platform=x64",
                   "-p:BuildProjectReferences=false", "-p:SolutionDir=" + str(ROOT) + BACKSLASH, "-clp:ErrorsOnly;Summary"]
        subprocess.run(command, check=True)
    if not exe.is_file():
        sys.exit("Missing " + str(exe))

    env = dict(os.environ)
    env["PATH"] = str(ROOT / "bin" / (args.config + "-windows-x86_64") / "Editor") + os.pathsep + env["PATH"]
    run_dir = output / "run"
    shutil.rmtree(run_dir, ignore_errors=True)
    result = subprocess.run([str(exe), str(run_dir)], cwd=ROOT / "Editor", env=env, timeout=300)
    sys.exit(result.returncode)


if __name__ == "__main__":
    main()

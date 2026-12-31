#!/usr/bin/env python3
"""Build and run the headless environment tool checks (tests/environment/ChecksEnvironment.cpp). Windows only.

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
    parser.add_argument("--pictures", type=Path, help="showcase .luxproj to also write Tools_*.luxscene into, for golden_run.py")
    args = parser.parse_args()

    core = ROOT / "bin" / (args.config + "-windows-x86_64") / "Core" / "Core.lib"
    if not core.is_file():
        sys.exit("Build Lux.sln (" + args.config + ") first: " + str(core) + " is missing")

    output = ROOT / "bin" / "environment-checks" / args.config
    exe = output / "bin" / "ChecksEnvironment.exe"
    if not args.no_build:
        project = derive_project(args.config, output, ROOT / "tests/environment/ChecksEnvironment.cpp")
        command = [find_msbuild(), str(project), "-nologo", "-v:minimal", "-p:Configuration=" + args.config, "-p:Platform=x64",
                   "-p:BuildProjectReferences=false", "-p:SolutionDir=" + str(ROOT) + BACKSLASH, "-clp:ErrorsOnly;Summary"]
        subprocess.run(command, check=True)
    if not exe.is_file():
        sys.exit("Missing " + str(exe))

    env = dict(os.environ)
    env["PATH"] = str(ROOT / "bin" / (args.config + "-windows-x86_64") / "Editor") + os.pathsep + env["PATH"]
    run_dir = output / "run"
    shutil.rmtree(run_dir, ignore_errors=True)
    command = [str(exe), str(run_dir)] + ([str(args.pictures.resolve())] if args.pictures else [])
    result = subprocess.run(command, cwd=ROOT / "Editor", env=env, timeout=300)
    sys.exit(result.returncode)


if __name__ == "__main__":
    main()

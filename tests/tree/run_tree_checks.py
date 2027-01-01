#!/usr/bin/env python3
"""Build and run the headless tree generator checks (tests/tree/CheckTree.cpp). Windows only.

Same recipe as tests/2d/run_2d_checks.py: build the solution in the same configuration first.
"""
import os
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests/2d"))
from run_2d_checks import derive_project, find_msbuild  # noqa: E402


def main():
    config = "Release" if "Release" in sys.argv[1:] else "Debug"
    output = ROOT / "bin" / "tree-checks" / config
    project = derive_project(config, output, ROOT / "tests/tree/CheckTree.cpp")
    subprocess.run([find_msbuild(), str(project), "-nologo", "-v:minimal", "-nodeReuse:false", "-p:Configuration=" + config, "-p:Platform=x64",
                    "-p:BuildProjectReferences=false", "-p:SolutionDir=" + str(ROOT) + "\\", "-clp:ErrorsOnly;Summary"], check=True)
    env = dict(os.environ)
    env["PATH"] = str(ROOT / "bin" / (config + "-windows-x86_64") / "Editor") + os.pathsep + env["PATH"]
    sys.exit(subprocess.run([str(output / "bin" / "CheckTree.exe")], cwd=ROOT / "Editor", env=env, timeout=300).returncode)


if __name__ == "__main__":
    main()

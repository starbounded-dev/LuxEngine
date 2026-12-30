#!/usr/bin/env python3
"""Build and run the update notice checks (no engine, no GPU).

    python tests/update/run.py
"""
import os
from pathlib import Path
import platform
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
TESTS = Path(__file__).resolve().parent
OUT = ROOT / "bin-int/UpdateTests"
SOURCES = [TESTS / "UpdateNoticeTests.cpp"]
INCLUDES = [ROOT / "Editor/Source"]

sys.path.insert(0, str(ROOT / "scripts"))
from run_with_msvc import msvc_env  # noqa: E402


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    if platform.system() == "Windows":
        exe = OUT / "UpdateNoticeTests.exe"
        flags = " ".join(f'/I "{include}"' for include in INCLUDES)
        command = (f'cl /nologo /EHsc /O2 /MD /std:c++20 /utf-8 {flags} '
                   f'/Fo"{OUT}\\\\" /Fe"{exe}" ' + " ".join(f'"{source}"' for source in SOURCES))
        subprocess.run(command, shell=True, check=True, env=msvc_env())
    else:
        exe = OUT / "UpdateNoticeTests"
        subprocess.run(["c++", "-std=c++20", "-O2", *[f"-I{include}" for include in INCLUDES], *map(str, SOURCES), "-o", str(exe)], check=True)
    return subprocess.run([str(exe)]).returncode


if __name__ == "__main__":
    sys.exit(main())

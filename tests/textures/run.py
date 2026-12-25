#!/usr/bin/env python3
"""Build and run the texture compression checks (no engine, no GPU).

    python tests/textures/run.py
"""
import os
from pathlib import Path
import platform
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
TESTS = Path(__file__).resolve().parent
OUT = ROOT / "bin-int/TextureTests"
SOURCES = [TESTS / "TextureCompressionTests.cpp", ROOT / "Core/Source/Lux/Asset/TextureCompression.cpp"]
INCLUDES = [TESTS, ROOT / "Core/Source"]


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    if platform.system() == "Windows":
        vswhere = Path(os.environ["ProgramFiles(x86)"]) / "Microsoft Visual Studio/Installer/vswhere.exe"
        install = subprocess.run([str(vswhere), "-latest", "-products", "*", "-property", "installationPath"],
                                 capture_output=True, text=True, check=True).stdout.strip()
        exe = OUT / "TextureCompressionTests.exe"
        flags = " ".join(f'/I "{include}"' for include in INCLUDES)
        command = (f'call "{install}\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul && cl /nologo /EHsc /O2 /MD /std:c++20 /utf-8 {flags} '
                   f'/Fo"{OUT}\\\\" /Fe"{exe}" ' + " ".join(f'"{source}"' for source in SOURCES))
        subprocess.run(command, shell=True, check=True)
    else:
        exe = OUT / "TextureCompressionTests"
        subprocess.run(["c++", "-std=c++20", "-O2", *[f"-I{include}" for include in INCLUDES], *map(str, SOURCES), "-o", str(exe)], check=True)
    return subprocess.run([str(exe)]).returncode


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Builds the world map preview with MSVC, runs its checks and draws the given seeds (Windows).

    python tests/worldgen/run_world_preview.py [seed ...]     pictures go to bin/worldgen/
"""
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def main():
    out = ROOT / "bin" / "worldgen"
    out.mkdir(parents=True, exist_ok=True)
    vswhere = r"C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe"
    install = subprocess.check_output([vswhere, "-latest", "-products", "*", "-property", "installationPath"], text=True).strip()
    sources = [ROOT / "tests/worldgen/Preview.cpp", ROOT / "Core/Source/Lux/Terrain/WorldMap.cpp", ROOT / "Core/Source/Lux/Terrain/WorldQuilt.cpp", ROOT / "Core/Source/Lux/Terrain/WorldRoads.cpp", ROOT / "Core/Source/Lux/Terrain/WorldCaves.cpp", ROOT / "Core/vendor/FastNoise/FastNoise.cpp"]
    includes = [ROOT / "tests/worldgen", ROOT / "Core/Source", ROOT / "Core/vendor/FastNoise", ROOT / "Core/vendor", ROOT / "Core/vendor/glm", ROOT / "Core/vendor/stb/include"]
    command = (f'call "{install}\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul && cl /nologo /std:c++20 /O2 /EHsc '
               + " ".join(f'/I"{p}"' for p in includes) + " " + " ".join(f'"{p}"' for p in sources) + " /Fe:preview.exe")
    subprocess.run(command, shell=True, check=True, cwd=out)
    # From Editor, where the engine finds its measured ground (fetch_real_terrain.py).
    subprocess.run([str(out / "preview.exe"), str(out), *sys.argv[1:]], check=True, cwd=ROOT / "Editor")


if __name__ == "__main__":
    main()

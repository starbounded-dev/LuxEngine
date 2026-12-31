#!/usr/bin/env python3
"""Water checks that need no window and no GPU: the CPU surface (compiled with MSVC), every water shader compiled
with glslc, and the water descriptor slots not shared with another name.

    python tests/rendering/run_water_unit_tests.py
"""

import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SHADERS = ROOT / "Editor/Resources/Shaders"
failures = []


def report(ok, message):
    print(("PASS: " if ok else "FAIL: ") + message)
    if not ok:
        failures.append(message)


def check_shaders(out):
    sdk = os.environ.get("VULKAN_SDK")
    glslc = shutil.which("glslc") or (str(Path(sdk) / "Bin/glslc.exe") if sdk else None)
    if not glslc:
        report(False, "glslc not found (set VULKAN_SDK)")
        return
    for name, stage in (("Water", "comp"), ("WaterDepth", "frag"), ("PathTracing/RTReflections", "comp"), ("PostProcessing/SSR", "comp")):
        text = (SHADERS / f"{name}.glsl").read_text(encoding="utf-8")
        parts = [p for p in re.split(r"(?m)^(?=#version)", text) if re.search(r"#pragma stage\s*:\s*" + stage, p)]
        source = out / f"{Path(name).name}.{stage}"
        source.write_text(parts[0], encoding="utf-8")
        result = subprocess.run([glslc, "--target-env=vulkan1.3", "-I", str(SHADERS / "Include/GLSL"), "-I", str(SHADERS / "Include/Common"),
                                 str(source), "-o", str(out / "out.spv")], capture_output=True, text=True)
        report(result.returncode == 0, f"{name} compiles {result.stderr[:500] if result.returncode else ''}")


def check_bindings():
    """Every declaration on the water's set 1 slots uses one resource name."""
    slots = {}
    declaration = re.compile(r"set\s*=\s*1\s*,\s*binding\s*=\s*(329|33[0-6])[^)]*\)\s*(.*?)(?:;|\{)", re.S)
    for path in SHADERS.rglob("*.gls*"):
        for binding, rest in declaration.findall(path.read_text(encoding="utf-8", errors="replace")):
            slots.setdefault(binding, set()).add(rest.split()[-1])
    clashes = {slot: names for slot, names in slots.items() if len(names) > 1}
    report(len(slots) == 8 and not clashes, f"{len(slots)} water descriptor slots, clashes: {clashes or 'none'}")


def check_cpu(out):
    program_files = os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")
    vswhere = Path(program_files) / "Microsoft Visual Studio/Installer/vswhere.exe"
    if not vswhere.exists():
        print("SKIP: the C++ checks need MSVC")
        return
    vs = subprocess.run([str(vswhere), "-latest", "-property", "installationPath"], capture_output=True, text=True).stdout.strip()
    (out / "lpch.h").write_text("#pragma once\n", encoding="utf-8")
    includes = " ".join(f'/I"{p}"' for p in (out, ROOT / "Core/Source", ROOT / "Core/vendor/glm"))
    sources = f'"{ROOT / "tests/rendering/water_units.cpp"}"'
    batch = out / "build.cmd"
    batch.write_text(f'@call "{vs}\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul\n'
                     f'@cl /nologo /std:c++20 /EHsc /utf-8 {includes} {sources} /Fe:water_units.exe\n', encoding="utf-8")
    result = subprocess.run(["cmd", "/c", str(batch)], cwd=out, capture_output=True, text=True)
    if result.returncode != 0:
        report(False, "water_units builds: " + result.stdout[-1500:])
        return
    result = subprocess.run([str(out / "water_units.exe")], capture_output=True, text=True)
    print(result.stdout.strip())
    report(result.returncode == 0, "water CPU checks")


with tempfile.TemporaryDirectory() as directory:
    check_shaders(Path(directory))
    check_bindings()
    check_cpu(Path(directory))
sys.exit(1 if failures else 0)

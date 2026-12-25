#!/usr/bin/env python3
"""Import settings, re-import on a changed file and mesh scale / up axis, in a throwaway editor project."""
import os
from pathlib import Path
import struct
import subprocess
import time
import zlib

from native_checks import require_clean_graphics_log

ROOT = Path(__file__).resolve().parents[2]


def write_png(path, width, height):
    def chunk(name, data):
        return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data))

    scanlines = b"".join(b"\0" + bytes((x % 256, y % 256, 128) [c] for x in range(width) for c in range(3)) for y in range(height))
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">2I5B", width, height, 8, 2, 0, 0, 0))
                     + chunk(b"IDAT", zlib.compress(scanlines)) + chunk(b"IEND", b""))


def write_box(path, x, y, z):
    corners = [(a, b, c) for a in (0, x) for b in (0, y) for c in (0, z)]
    faces = ((1, 2, 4, 3), (5, 7, 8, 6), (1, 5, 6, 2), (3, 4, 8, 7), (1, 3, 7, 5), (2, 6, 8, 4))
    path.write_text("".join(f"v {a} {b} {c}\n" for a, b, c in corners)
                    + "".join("f " + " ".join(map(str, face)) + "\n" for face in faces), encoding="utf-8")


def main():
    platform = "windows" if os.name == "nt" else "linux"
    editor = ROOT / f"bin/Release-{platform}-x86_64/Editor" / ("Editor.exe" if os.name == "nt" else "Editor")
    editor = Path(os.environ.get("LUX_TEST_EDITOR", editor))
    root = ROOT / "bin/import-settings" / str(time.time_ns())
    user, project = root / "user", root / "project"
    user.mkdir(parents=True)
    (project / "Assets").mkdir(parents=True)
    (project / "ImportTest.luxproj").write_text(
        "Project:\n  Name: ImportTest\n  AssetDirectory: Assets\n  AssetRegistry: Assets/AssetRegistry.lzr\n  AutoSave: false\n")
    (project / "Assets/AssetRegistry.lzr").write_text("Assets: []\n")
    write_png(project / "Assets/Colour.png", 256, 128)
    write_png(project / "Colour2.png", 32, 16)
    write_box(project / "Assets/Box.obj", 1, 2, 3)
    write_box(project / "Box2.obj", 2, 2, 3)  # scaled by 2 and Z-up: 4 x 6 x 4
    (user / "UserPreferences.yaml").write_text(
        f"UserPrefs:\n  ShowSplashScreen: false\n  StartupProject: {project.as_posix()}/ImportTest.luxproj\n  RecentProjects: []\n")
    env = dict(os.environ, LUX_USER_DATA_DIR=str(user), LUX_IMPORT_SETTINGS_SELFTEST=str(project), LUX_NO_WATCHDOG="1")
    log = root / "editor.log"
    with log.open("w", encoding="utf-8") as stream:
        result = subprocess.run([str(editor)], cwd=ROOT / "Editor", env=env, stdout=stream, stderr=subprocess.STDOUT, timeout=240)
    status = project.with_suffix(".status")
    text = status.read_text() if status.is_file() else "no status"
    for line in log.read_text(encoding="utf-8", errors="replace").splitlines():
        if "[ImportTest]" in line:
            print(line.split("[ImportTest] ", 1)[1])
    if result.returncode or text != "PASS\n":
        raise RuntimeError(f"import settings test failed ({result.returncode}): {text}; log: {log}")
    require_clean_graphics_log(log)
    print("PASS: import settings, re-import and mesh scale / up axis")


if __name__ == "__main__":
    main()

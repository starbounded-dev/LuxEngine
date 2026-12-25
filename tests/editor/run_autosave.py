#!/usr/bin/env python3
"""Run the shortcut, autosave and recovery checks in a private project, and report undo timings."""
import os
from pathlib import Path
import subprocess
import time

from native_checks import require_clean_graphics_log

ROOT = Path(__file__).resolve().parents[2]


def main():
    platform = "windows" if os.name == "nt" else "linux"
    editor = ROOT / f"bin/Release-{platform}-x86_64/Editor" / ("Editor.exe" if os.name == "nt" else "Editor")
    editor = Path(os.environ.get("LUX_TEST_EDITOR", editor))
    root = ROOT / "bin/autosave-smoke" / str(time.time_ns())
    user, project = root / "user", root / "project"
    user.mkdir(parents=True)
    (project / "Assets").mkdir(parents=True)
    (project / "AutosaveTest.luxproj").write_text("Project:\n  Name: AutosaveTest\n  AssetDirectory: Assets\n  AssetRegistry: Assets/AssetRegistry.lzr\n")
    (project / "Assets/AssetRegistry.lzr").write_text("Assets: []\n")
    (user / "UserPreferences.yaml").write_text(f"UserPrefs:\n  ShowSplashScreen: false\n  StartupProject: {project.as_posix()}/AutosaveTest.luxproj\n  RecentProjects: []\n")
    env = dict(os.environ, LUX_USER_DATA_DIR=str(user), LUX_AUTOSAVE_SELFTEST=str(project), LUX_NO_WATCHDOG="1")
    log = root / "editor.log"
    with log.open("w", encoding="utf-8") as stream:
        result = subprocess.run([str(editor)], cwd=ROOT / "Editor", env=env, stdout=stream, stderr=subprocess.STDOUT, timeout=300)
    status = project.with_suffix(".status")
    report = status.read_text() if status.is_file() else "no status\n"
    print(report, end="")
    if result.returncode or not report.startswith("PASS\n"):
        raise RuntimeError(f"Autosave checks failed (exit {result.returncode}); log: {log}")
    require_clean_graphics_log(log)
    print("Evidence:", root)


if __name__ == "__main__":
    main()

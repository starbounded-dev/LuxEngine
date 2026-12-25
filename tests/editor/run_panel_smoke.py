#!/usr/bin/env python3
"""Open every panel and default workspace of the editor on a copy of CoinRun. Needs a GPU and a desktop."""
import os
from pathlib import Path
import shutil
import subprocess
import time

from native_checks import require_clean_graphics_log

ROOT = Path(__file__).resolve().parents[2]


def main():
    platform = "windows" if os.name == "nt" else "linux"
    editor = ROOT / f"bin/Release-{platform}-x86_64/Editor" / ("Editor.exe" if os.name == "nt" else "Editor")
    editor = Path(os.environ.get("LUX_TEST_EDITOR", editor))
    output = ROOT / "bin/panel-smoke" / str(time.time_ns())
    user = output / "user"
    user.mkdir(parents=True)
    shutil.copytree(ROOT / "Editor/Samples/CoinRun", output / "CoinRun")
    project = (output / "CoinRun/CoinRun.luxproj").as_posix()
    (user / "UserPreferences.yaml").write_text(f"UserPrefs:\n  ShowSplashScreen: false\n  StartupProject: {project}\n  RecentProjects: []\n")
    status, log = output / "status", output / "editor.log"
    env = dict(os.environ, LUX_USER_DATA_DIR=str(user), LUX_PANELS_SELFTEST=str(status), LUX_NO_WATCHDOG="1")
    with log.open("w", encoding="utf-8") as stream:
        result = subprocess.run([str(editor)], cwd=ROOT / "Editor", env=env, stdout=stream, stderr=subprocess.STDOUT, timeout=300)
    if result.returncode or not status.is_file() or status.read_text() != "PASS\n":
        raise RuntimeError(f"Panel smoke failed (exit {result.returncode}); log: {log}")
    require_clean_graphics_log(log)
    print("PASS: every panel and default workspace opened; log:", log)


if __name__ == "__main__":
    main()

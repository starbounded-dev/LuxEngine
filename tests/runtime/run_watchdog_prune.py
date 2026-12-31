#!/usr/bin/env python3
"""Lux-Watchdog must prune only the crashing app's own reports. Windows, no window, no GPU.

    python tests/runtime/run_watchdog_prune.py [path/to/Lux-Watchdog.exe]

Plays the watched process's side of CrashWatchdogProtocol.h for a child that exits with an error.
"""
import ctypes
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
from ctypes import wintypes

ROOT = Path(__file__).resolve().parents[2]
# Magic, Version, Heartbeat, State, HangDetection, CrashThreadID, ExceptionCode, ExceptionPointers.
HEADER = "<IIqiiIIQ"
SIZE = struct.calcsize(HEADER) + 2 * (64 + 520 + 520)


def main():
    watchdog = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "bin/Release-windows-x86_64/Editor/Lux-Watchdog.exe"
    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    k32.CreateEventW.restype = wintypes.HANDLE
    with tempfile.TemporaryDirectory() as temp:
        reports = Path(temp) / "CrashReports"
        logs = Path(temp) / "logs"
        logs.mkdir()
        # "My" must not count "My-Game"'s folders, and "Editor" sorts before both.
        others = [f"Editor-2026-01-01_00-00-{i:02}" for i in range(3)] + [f"My-Game-2026-01-01_00-00-{i:02}" for i in range(12)]
        own = [f"My-2026-01-01_00-00-{i:02}" for i in range(10)]
        for name in others + own:
            (reports / name).mkdir(parents=True)

        child = subprocess.Popen([sys.executable, "-c", "import sys; sys.stdin.read(); sys.exit(3)"], stdin=subprocess.PIPE)
        name = f"Local\\LuxWatchdog-{child.pid}"
        import mmap
        mapping = mmap.mmap(-1, SIZE, tagname=name)
        wide = lambda text, count: text.encode("utf-16-le").ljust(count * 2, b"\0")
        mapping.write(struct.pack(HEADER, 0x4457584C, 1, 0, 0, 0, 0, 0, 0) + wide("My", 64) + wide(str(logs), 520) + wide(str(reports), 520))
        events = [k32.CreateEventW(None, True, False, name + suffix) for suffix in ("-crash", "-dumped")]
        assert all(events), ctypes.get_last_error()

        process = subprocess.Popen([str(watchdog), str(child.pid)], env=dict(os.environ, LUX_WATCHDOG_QUIET="1"))
        try:
            try:
                process.wait(timeout=2)
                raise AssertionError(f"the watchdog did not attach (exit {process.returncode})")
            except subprocess.TimeoutExpired:
                pass
            child.communicate(timeout=30)
            assert process.wait(timeout=30) == 0, process.returncode
        finally:
            for started in (process, child):
                if started.poll() is None:
                    started.kill()

        left = {path.name for path in reports.iterdir()}
        assert set(others) <= left, f"another app's reports were deleted: {sorted(set(others) - left)}"
        mine = sorted(left - set(others))
        assert len(mine) == 10 and own[0] not in mine and set(own[1:]) <= set(mine), mine
    print("PASS: pruning keeps 10 reports per app and leaves other apps' reports alone")


if __name__ == "__main__":
    main()

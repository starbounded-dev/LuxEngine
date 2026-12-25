#!/usr/bin/env python3
"""Size budget of the Dist player, what every exported game carries. Usage: check_size.py <folder> <budget MiB>"""
import os
from pathlib import Path
import sys

folder, budget = Path(sys.argv[1]), float(sys.argv[2])
size = sum(f.stat().st_size for f in folder.rglob("*") if f.is_file() and f.suffix != ".pdb") / 2**20
line = f"Dist player: {size:.1f} MiB (budget {budget:.0f} MiB)"
print(line)
if "GITHUB_STEP_SUMMARY" in os.environ:
    with open(os.environ["GITHUB_STEP_SUMMARY"], "a", encoding="utf-8") as summary:
        summary.write(line + "\n")
sys.exit(0 if 0 < size <= budget else 1)

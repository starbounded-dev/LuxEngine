# Writes the commit the editor was built from, for Help > About. Run before each editor build.
import subprocess
from pathlib import Path

root = Path(__file__).resolve().parent.parent
header = root / "Editor/Source/BuildCommit.gen.h"


def git(*arguments):
    return subprocess.check_output(["git", "-C", str(root), *arguments], text=True, stderr=subprocess.DEVNULL).strip()


try:
    commit = git("rev-parse", "--short=8", "HEAD")
    if git("status", "--porcelain", "--untracked-files=no", "--ignore-submodules=dirty"):
        commit += " + local changes"
except (OSError, subprocess.CalledProcessError):
    commit = "unknown"  # no git, or a source archive

text = f'#define LUX_BUILD_COMMIT "{commit}"\n'
if not header.exists() or header.read_text() != text:  # unchanged, so nothing recompiles
    header.write_text(text)

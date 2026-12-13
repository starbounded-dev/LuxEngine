#!/bin/sh
#
# Offers the optional developer tools (Tracy, RenderDoc, Nsight Graphics): reports which are
# installed and asks before installing each missing one. Portable tools go to bin/tools/.
# Building the engine does not need this; that is Linux-Build.sh.
#
#   ./scripts/Linux-Setup.sh            ask about every missing tool
#   ./scripts/Linux-Setup.sh --check    only report

set -e

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)

if ! command -v python3 >/dev/null 2>&1; then
	echo "python3 is needed (Arch: sudo pacman -S python)." >&2
	exit 1
fi

exec python3 "$SCRIPT_DIR/DevTools.py" "$@"

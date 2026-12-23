#!/bin/bash
# Flash a Desk Knob firmware file from the releases page onto a knob (Linux and macOS).
#   ./flash-release.sh [desk-knob-X.Y.Z.bin]
# Needs Python 3.8 or newer. With no file it uses a desk-knob-*.bin next to this script, or downloads the latest release.
# To flash from the source code instead (builds first), use tools/flash.sh in the repository.
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
VENV="${XDG_CACHE_HOME:-$HOME/.cache}/desk-knob-flash"
[ -x "$VENV/bin/python" ] || python3 -m venv "$VENV"
"$VENV/bin/python" -c "import esptool, serial" 2>/dev/null || "$VENV/bin/pip" install -q 'esptool>=5,<6' pyserial
exec "$VENV/bin/python" "$HERE/flash_release.py" "$@"  # not cd: a relative file name is meant from where you are

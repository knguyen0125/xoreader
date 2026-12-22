#!/bin/sh
# Builds the .cpfont fonts: makes the Python environment once, then runs
# build.py (its first lines show the options).
set -e
HERE="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
VENV="$HERE/../out/font-venv"
if [ ! -x "$VENV/bin/python" ]; then
  python3 -m venv "$VENV"
fi
if ! cmp -s "$HERE/requirements.txt" "$VENV/requirements.txt"; then
  "$VENV/bin/pip" install -q -r "$HERE/requirements.txt"
  cp "$HERE/requirements.txt" "$VENV/requirements.txt"
fi
exec "$VENV/bin/python" "$HERE/build.py" "$@"

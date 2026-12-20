#!/bin/sh
# Opens a book in the xo-sim window. Builds first if needed.
#
#   scripts/run-sim.sh [--scale N] [--mode aa4|bw|freeink-dither] book.epub
set -e
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
[ -x "$ROOT/build/bin/xo-sim" ] || "$ROOT/scripts/build.sh"
cd "$ROOT"
exec "$ROOT/build/bin/xo-sim" "$@"

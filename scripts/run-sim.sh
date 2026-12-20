#!/bin/sh
# Opens a book in the xo-sim window. Builds first if needed.
#
#   scripts/run-sim.sh [--scale N] [--mode aa4|bw|freeink-dither] book.epub
set -e
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
VARIANT="${VARIANT:-xo}"
[ -x "$ROOT/build/$VARIANT/bin/xo-sim" ] || VARIANT="$VARIANT" "$ROOT/scripts/build.sh"
cd "$ROOT"
exec "$ROOT/build/$VARIANT/bin/xo-sim" "$@"

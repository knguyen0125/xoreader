#!/bin/sh
# Opens a book in the xo-sim window. Builds first if needed.
#
#   scripts/run-sim.sh [--scale N] [--size PT] book.epub
set -e
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
[ -x "$ROOT/build/xo/bin/xo-sim" ] || "$ROOT/scripts/build.sh"
cd "$ROOT"
exec "$ROOT/build/xo/bin/xo-sim" "$@"

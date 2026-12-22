#!/bin/sh
# Builds the XOReader feature test book (an SE-style EPUB) and renders it.
#
#   tests/se-features/build.sh            # lint, build, render
#   SIZE=7 tests/se-features/build.sh     # body size in pt (default 14)
#
# Needs the Standard Ebooks toolkit (`se`). Output:
#   build/se-features/test-author_xoreader-feature-test.epub
#   out/se-features/<book>/chNNN_pNNN.png
set -e
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BOOK="$ROOT/tests/se-features/book"
OUT="$ROOT/build/se-features"
EPUB="$OUT/test-author_xoreader-feature-test.epub"
SIZE="${SIZE:-14}"

mkdir -p "$OUT"
se lint "$BOOK" || true
se build --output-dir "$OUT" "$BOOK"

[ -x "$ROOT/build/xo/bin/xo-render" ] || "$ROOT/scripts/build.sh"
rm -rf "$ROOT/out/se-features"
"$ROOT/build/xo/bin/xo-render" --size "$SIZE" --out "$ROOT/out/se-features" --cache "$ROOT/out/se-features/cache" "$EPUB"

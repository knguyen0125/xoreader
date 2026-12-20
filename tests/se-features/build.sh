#!/bin/sh
# Builds the XOReader feature test book (an SE-style EPUB) and renders it.
#
#   tests/se-features/build.sh            # lint, build, render with the xo and baseline builds
#   SIZE=7 tests/se-features/build.sh     # body size in pt (default 14)
#
# Needs the Standard Ebooks toolkit (`se`). Output:
#   build/se-features/test-author_xoreader-feature-test.epub
#   out/se-features/<variant>/<book>/chNNN_pNNN.png
set -e
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BOOK="$ROOT/tests/se-features/book"
OUT="$ROOT/build/se-features"
EPUB="$OUT/test-author_xoreader-feature-test.epub"
SIZE="${SIZE:-14}"

mkdir -p "$OUT"
se lint "$BOOK" || true
se build --output-dir "$OUT" "$BOOK"

for variant in xo baseline; do
  [ -x "$ROOT/build/$variant/bin/xo-render" ] || VARIANT="$variant" "$ROOT/scripts/build.sh"
  rm -rf "$ROOT/out/se-features/$variant"
  "$ROOT/build/$variant/bin/xo-render" --size "$SIZE" --out "$ROOT/out/se-features/$variant" \
    --cache "$ROOT/out/se-features/cache-$variant" "$EPUB"
done

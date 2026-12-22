#!/bin/sh
# Builds the folders for the X4's SD card in out/sd: the fonts (/fonts) and
# the sample book (/xo/book.epub: the text settings use it for their sample).
#
#   scripts/stage-x4-sd.sh                 # the SE feature test book
#   scripts/stage-x4-sd.sh path/to.epub    # another book
#   CJK=1 scripts/stage-x4-sd.sh           # with the CJK font family (191 MB)
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BOOK="${1:-$ROOT/build/se-features/test-author_xoreader-feature-test.epub}"
OUT="$ROOT/out/sd"
[ -f "$BOOK" ] || { echo "no book at $BOOK (run tests/se-features/build.sh, or give a path)" >&2; exit 1; }
FAMILY=XO-Bitter
[ -n "$CJK" ] && FAMILY=XO-Bitter-CJK
"$ROOT/fonts/build.sh" $FAMILY  # only the sizes that are missing
rm -rf "$OUT"
mkdir -p "$OUT/fonts/$FAMILY" "$OUT/xo"
cp "$ROOT"/out/fonts/$FAMILY/*.cpfont "$OUT/fonts/$FAMILY/"
cp "$BOOK" "$OUT/xo/book.epub"
echo "staged $OUT:"
du -sh "$OUT/fonts" "$OUT/xo/book.epub"
echo "copy both folders to the SD card root:  cp -R \"$OUT\"/* /Volumes/<SD>/"

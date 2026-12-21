#!/bin/sh
# Builds the /xo folder for the X4 spike in out/sd/xo, ready to copy to the
# root of the SD card.
#
#   scripts/stage-x4-sd.sh                 # the SE feature test book
#   scripts/stage-x4-sd.sh path/to.epub    # another book
#   CJK=1 scripts/stage-x4-sd.sh           # with the CJK font family (about 530 MB)
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BOOK="${1:-$ROOT/build/se-features/test-author_xoreader-feature-test.epub}"
OUT="$ROOT/out/sd/xo"
[ -f "$BOOK" ] || { echo "no book at $BOOK (run tests/se-features/build.sh, or give a path)" >&2; exit 1; }
FAMILY=ND_Bitter_M_SC
[ -n "$CJK" ] && FAMILY=ND_Bitter_M_SC_CJK
ls "$ROOT"/out/fonts/$FAMILY/*.cpfont >/dev/null 2>&1 || "$ROOT/scripts/build-cpfonts.sh"
rm -rf "$OUT"
mkdir -p "$OUT/fonts"
cp "$ROOT"/out/fonts/$FAMILY/*.cpfont "$OUT/fonts/"
cp "$BOOK" "$OUT/book.epub"
echo "staged $OUT:"
du -sh "$OUT/fonts" "$OUT/book.epub"
echo "copy the folder to the SD card root:  cp -R \"$OUT\" /Volumes/<SD>/"

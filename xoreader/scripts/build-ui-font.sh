#!/bin/bash
# Builds the font of the menus: Noto Sans, weights 500 and 700, in 8, 10 and 12 pt,
# with Hebrew and Arabic letters. The tools and the source files are CrossPoint's
# (lib/EpdFont). 500 and not 400: thin letters break at one bit for each pixel.
#
#   scripts/build-ui-font.sh     writes ../lib/EpdFont/builtinFonts/notosans_ui_*.h
set -e
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
PY="$ROOT/out/font-venv/bin/python"
[ -x "$PY" ] || uv venv -q "$ROOT/out/font-venv"
"$PY" -c 'import freetype, fontTools, zopfli, yaml' 2>/dev/null ||
  uv pip install -q --python "$PY" -r "$ROOT/../lib/EpdFont/scripts/requirements.txt"
cd "$ROOT/../lib/EpdFont/scripts"
SRC=../builtinFonts/source; MEDIUM=../../../xoreader/out/NotoSans-Medium.ttf
"$PY" -m fontTools.varLib.instancer "$ROOT/fonts/builtin/NotoSans.ttf" wght=500 --no-recalc-timestamp -q -o "$MEDIUM"
# The same Arabic letters as in CrossPoint's menu font: one list, in its script.
ARABIC=()
while read -r a b _; do ARABIC+=("$a" "$b"); done < <(grep -E '^  --additional-intervals 0x' convert-builtin-fonts.sh)
[ ${#ARABIC[@]} -ge 30 ] || { echo "no list of Arabic letters in convert-builtin-fonts.sh"; exit 1; }
make_font() { # size, name, weight of the backup fonts, first font
  "$PY" fontconvert.py "notosans_ui_$1_$2" "$1" "$4" "$SRC/NotoSans/NotoSans-$3.ttf" \
    "$SRC/NotoSansHebrew/NotoSansHebrew-$3.ttf" "$SRC/NotoSansArabic/NotoSansArabic-$3.ttf" \
    --additional-intervals 0x05D0,0x05EA "${ARABIC[@]}" --force-autohint > "../builtinFonts/notosans_ui_$1_$2.h"
}
for size in 8 10 12; do
  make_font $size regular SemiBold "$MEDIUM" &
  [ $size = 8 ] || make_font $size bold Bold "$SRC/NotoSans/NotoSans-Bold.ttf" &
done
wait
ls -l ../builtinFonts/notosans_ui_*.h | awk '{print "   " $5, $9}'

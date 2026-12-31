#!/bin/bash
# Builds the font of the menus: Noto Sans, weights 500 and 700, in 16, 20, 24 and 28
# pixels (Human: even sizes), with Hebrew and Arabic letters. The tools and the source files are CrossPoint's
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
    --additional-intervals 0x05D0,0x05EA "${ARABIC[@]}" --pixels --force-autohint > "../builtinFonts/notosans_ui_$1_$2.h"
}
for size in 16 20 24; do
  make_font $size regular SemiBold "$MEDIUM" 2>/dev/null &
  [ $size = 16 ] || make_font $size bold Bold "$SRC/NotoSans/NotoSans-Bold.ttf" 2>/dev/null &
done
make_font 28 bold Bold "$SRC/NotoSans/NotoSans-Bold.ttf" 2>/dev/null &
wait
# Noto's own line is 1.36 em and hangs low: a row of a list looked uneven. This box is
# 1.25 em, and the middle of a capital is the middle of the line. Vietnamese capitals
# with two marks (1.0 em) still fit.
"$PY" - ../builtinFonts/notosans_ui_*.h <<'PYTHON'
import re, sys
for path in sys.argv[1:]:
    up = int(re.search(r"ui_(\d+)_", path)[1])
    line = up * 5 // 4
    text = open(path).read()
    head = re.search(r"(static const EpdFontData \w+ = \{\n(?:[^\n]*\n){4})(\s*)\d+,\n\s*\d+,\n\s*-\d+,\n", text)
    assert head, path
    pad = head[2]
    text = text[: head.start()] + f"{head[1]}{pad}{line},\n{pad}{up},\n{pad}{up - line},\n" + text[head.end():]
    open(path, "w").write(text)
PYTHON
ls -l ../builtinFonts/notosans_ui_*.h | awk '{print "   " $5, $9}'

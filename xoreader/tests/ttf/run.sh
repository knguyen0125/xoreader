#!/bin/sh
# TTF and OTF fonts (engine/ttf, ADR 0010): the tables against HarfBuzz, a
# variable font against files with fixed weights, and damaged fonts with the
# memory checker.
#
#   tests/ttf/run.sh [ROUNDS]     damaged fonts: 120 rounds
#
# Needs the fonts of the font builder (out/font-sources), out/font-venv with
# uharfbuzz, fonttools and pillow, build/xo, and build/asan for the last part.
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)"
cd "$ROOT" || exit 1
S="$ROOT/out/font-sources"; PY="$ROOT/out/font-venv/bin/python"; D="$ROOT/out/ttf-check"
[ -f "$S/bitter.ttf" ] && [ -x "$PY" ] || { echo "   NOT TESTED: no fonts or no out/font-venv"; exit 0; }
rm -rf "$D"; mkdir -p "$D/fixed" "$D/variable" "$D/cjk"
ln "$S/bitter-wght500.ttf" "$D/fixed/Bitter-Regular.ttf"; ln "$S/bitter-wght700.ttf" "$D/fixed/Bitter-Bold.ttf"
ln "$S/bitter-italic-wght500.ttf" "$D/fixed/Bitter-Italic.ttf"; ln "$S/bitter-italic-wght700.ttf" "$D/fixed/Bitter-BoldItalic.ttf"
ln "$S/bitter.ttf" "$D/variable/Bitter[wght].ttf"; ln "$S/bitter-italic.ttf" "$D/variable/Bitter-Italic[wght].ttf"
ln "$S/NotoSerifCJKtc-Medium.otf" "$D/cjk/NotoSerifCJK-Regular.otf"
c++ -std=c++17 -O2 -DFREEINK_BOOK_SMALL=1 -Iengine/FreeInkBook/include -I../freeink-sdk/libs/font/FreeInkFont/include -Iengine/font \
  -Iengine/shaper -Iengine/ttf -Isim/core tests/ttf/dump.cpp $(ls build/xo/obj/*.o | grep -v -E 'xo_|reader.o|panel.o') -o build/xo/bin/ttf-dump || exit 1
bad=0
check() { # folder, style, font file
  XO_TTF_SMALL=1 build/xo/bin/ttf-dump "$D/$1" "$D/cache-$1" 14 "$2" >"$D/$1-$2.txt" 2>/dev/null
  "$PY" -I tests/ttf/compare.py "$D/$1-$2.txt" "$D/$1/$3" 14 >"$D/$1-$2.result"
  echo "   $1, style $2: $(grep pairs "$D/$1-$2.result" | cut -c1-120)"
  grep -q ' wrong 0 ' "$D/$1-$2.result"
}
check fixed 0 Bitter-Regular.ttf || bad=1
check fixed 3 Bitter-BoldItalic.ttf || bad=1
check cjk 0 NotoSerifCJK-Regular.otf || bad=1
# The forms of Chinese characters for each region, and for vertical lines.
XO_TTF_SMALL=1 build/xo/bin/ttf-dump "$D/cjk" "$D/cache-cjk" forms 0 >"$D/forms.txt" 2>/dev/null
"$PY" -I tests/ttf/forms.py "$D/forms.txt" "$D/cjk/NotoSerifCJK-Regular.otf" || bad=1
# The variable font at 500 and 700: numbers at most 1/16 pixel apart, from rounding.
# Capitals in the size of small capitals can differ more: their scale comes from the thin letters.
for style in 0 1 2 3; do
  [ -f "$D/fixed-$style.txt" ] || build/xo/bin/ttf-dump "$D/fixed" "$D/cache-fixed" 14 $style >"$D/fixed-$style.txt" 2>/dev/null
  XO_TTF_WEIGHT=500 XO_TTF_BOLD=700 build/xo/bin/ttf-dump "$D/variable" "$D/cache-variable" 14 $style >"$D/variable-$style.txt" 2>/dev/null
done
"$PY" -I - "$D" <<'P' || bad=1
import sys
D = sys.argv[1]; read = lambda f: {tuple(l.split()[:-1]): int(l.split()[-1]) for l in open(f)}
worst = scaled = other = n = 0
for s in range(4):
    a, b = read(f"{D}/fixed-{s}.txt"), read(f"{D}/variable-{s}.txt"); n += len(a)
    for k in set(a) | set(b):
        d = abs(a.get(k, 0) - b.get(k, 0)); other += d > 0
        if k[0] == "c" and 0xE800 <= int(k[1]) < 0xEB00: scaled = max(scaled, d)
        else: worst = max(worst, d)
print(f"   variable font against fixed weights: {n} numbers, {other} not the same, at most {worst}/16 px, small capitals {scaled}/16")
sys.exit(worst > 1 or scaled > 8 or n == 0)
P
# Letters that are equally high in the font: single, and in common words.
mkdir -p "$D/words"
WEIGHT=500 V=1 "$PY" -I tests/ttf/heights.py build/xo/bin/ttf-dump "$D/cache-heights" "$D/variable" || bad=1
WEIGHT=500 V=1 "$PY" -I tests/ttf/inner.py build/xo/bin/ttf-dump "$D/cache-heights" "$D/variable" || bad=1
WEIGHT=500 V=9 "$PY" -I tests/ttf/words.py build/xo/bin/xo-render "$D/words" "$D/variable" 10 12 14 16 || bad=1
WEIGHT=500 "$PY" -W ignore -I tests/ttf/distances.py build/xo/bin/xo-render build/xo/bin/ttf-dump "$D/words" "$D/variable" "$S/bitter-wght500.ttf" "$S/bitter-italic-wght500.ttf" || bad=1
G="$ROOT/out/gf-repo/ofl"
[ ! -d "$G/lora" ] || LIMIT=0.002 "$PY" -I tests/ttf/inner.py build/xo/bin/ttf-dump "$D/cache-heights" "$G/crimsonpro" "$G/lora" "$G/literata" "$G/merriweather" "$G/notoserif" || bad=1
[ ! -d "$G/lora" ] || LIMIT=0.004 "$PY" -I tests/ttf/heights.py build/xo/bin/ttf-dump "$D/cache-heights" "$G/lora" "$G/literata" "$G/merriweather" "$G/sourceserif4" "$G/ebgaramond" "$G/montserrat" || bad=1
# What each font decides itself: letters that change by weight, and kerning with many classes, tables and axes.
R="$ROOT/out/gf-repo/ofl"
[ ! -d "$R/lora" ] || "$PY" -W ignore -I tests/ttf/exchange.py build/xo/bin/ttf-dump "$D/cache-exchange" "$R/sourceserif4/SourceSerif4[opsz,wght].ttf" \
  "$R/literata/Literata-Italic[opsz,wght].ttf" "$R/../ufl/ubuntusans/UbuntuSans[wdth,wght].ttf" "$R/padyakkeexpandedone/PadyakkeExpandedOne-Regular.ttf" \
  "$R/robotoflex/RobotoFlex[GRAD,opsz,slnt,wdth,wght].ttf" || bad=1
# More classes than the table has: small steps, then fewer letters, never no kerning.
[ ! -d "$R/lora" ] || LIMIT=70 "$PY" -W ignore -I tests/ttf/exchange.py build/xo/bin/ttf-dump "$D/cache-exchange" "$R/voltaire/Voltaire-Regular.ttf" "$R/gamaamli/GaMaamli-Regular.ttf" || bad=1
if [ -x build/asan/bin/xo-render ]; then
  mkdir -p "$D/otf"
  for s in Regular Bold Italic BoldItalic; do "$PY" -I tests/ttf/make-otf.py "$D/fixed/Bitter-$s.ttf" "$D/otf/Bitter-$s.otf" 2>/dev/null; done
  python3 -I tests/ttf/strange.py --count "${1:-120}" "$D/fixed" "$D/variable" "$D/cjk" "$D/otf" || bad=1
else
  echo "   NOT TESTED: damaged fonts (no build/asan)"
fi
exit "$bad"

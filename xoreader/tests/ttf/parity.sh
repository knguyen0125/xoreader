#!/bin/sh
# The same pages with TTF fonts as with the .cpfont families of the same fonts
# (parity.py), for each script. The books are not in git (out/).
cd "$(dirname "$0")/../.." || exit 1
bad=0 n=0
check() { # family, book
  [ -f "$2" ] || { echo "   NOT TESTED: $1, no $2"; return; }
  n=$((n + 1))
  out/font-venv/bin/python -I tests/ttf/parity.py --plain --limit 2 "out/indic-fonts/$1" "out/ttf-families/fixed/$1" "$2" --bin "${BIN:-build/xo/bin}" >"$OUT/$1.txt" || bad=1; cat "$OUT/$1.txt"
}
OUT=$(mktemp -d)
for s in Khmer Thai Lao Myanmar; do check NotoSerif$s out/sea/books/$s.epub; done
for s in Bengali Devanagari Gujarati Gurmukhi Kannada Malayalam Oriya Sinhala Tamil Telugu; do check NotoSerif$s out/indic-books/book$s.epub; done
check NotoSerifHebrew out/hebrew/1784.epub
check NotoNaskhArabic out/arabic/fa.epub
check NotoNastaliqUrdu out/arabic/ur.epub
# OTF fonts (made from the TTF ones) give the same pages. And a font without its own
# word list takes the one that all fonts share (XO_WORDS, on the card /fonts/words).
PY=out/font-venv/bin/python; T="$OUT/otf/NotoSerifKhmer" N="$OUT/none/NotoSerifKhmer" W="$OUT/words"
if [ -f out/sea/books/Khmer.epub ]; then
  mkdir -p "$T" "$N" "$W"
  for w in Regular Bold; do
    $PY -I tests/ttf/make-otf.py "out/ttf-families/fixed/NotoSerifKhmer/NotoSerifKhmer-$w.ttf" "$T/NotoSerifKhmer-$w.otf" 2>/dev/null
    cp -L "out/ttf-families/fixed/NotoSerifKhmer/NotoSerifKhmer-$w.ttf" "$N/"
  done
  for d in "$T" "$N"; do cp -L out/ttf-families/fixed/NotoSerifKhmer/*Fallback.ttf "$d/"; done
  cp -L out/indic-fonts/NotoSerifKhmer/khmer.words "$W/"
  for d in "$T" "$N"; do
    XO_WORDS=$W $PY -I tests/ttf/parity.py --plain --limit 2 out/indic-fonts/NotoSerifKhmer "$d" out/sea/books/Khmer.epub --bin "${BIN:-build/xo/bin}" || bad=1
  done
  if XO_WORDS= $PY -I tests/ttf/parity.py --plain --limit 1 out/indic-fonts/NotoSerifKhmer "$N" out/sea/books/Khmer.epub --bin "${BIN:-build/xo/bin}" >/dev/null; then
    echo "   the word list makes no difference: the test is wrong"; bad=1
  fi
fi
echo "   pages with TTF and with .cpfont fonts: $n scripts, $([ $bad = 0 ] && echo "all the same" || echo "NOT the same")"
rm -rf "$OUT"
exit $bad

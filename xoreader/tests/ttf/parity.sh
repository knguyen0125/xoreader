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
echo "   pages with TTF and with .cpfont fonts: $n scripts, $([ $bad = 0 ] && echo "all the same" || echo "NOT the same")"
rm -rf "$OUT"
exit $bad

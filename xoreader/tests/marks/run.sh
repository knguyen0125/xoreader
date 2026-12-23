#!/bin/sh
# Letters with separate marks (Unicode NFD) must give the same pages, words and
# definitions as joined letters (text/Compose.h): tests/marks/run.sh CPFONT_DIR...
cd "$(dirname "$0")/../.." || exit 1
D=out/marks
rm -rf "$D" && mkdir -p "$D/one" "$D/apart"
python3 -I tests/marks/make.py "$D/one/marks.epub" || exit 1
changed=$(python3 -I tests/marks/nfd.py "$D/one/marks.epub" "$D/apart/marks.epub") || exit 1
bad=0 k=0
for font in "$@"; do
  for size in 10 14 20; do
    k=$((k + 1))
    for v in one apart; do
      build/xo/bin/xo-render --cpfont "$font" --size $size --hyphenate --out "$D/$v/$k" --cache "$D/$v/$k/c" "$D/$v/marks.epub" >/dev/null || bad=1
      (cd "$D/$v/$k/marks" && shasum -a 256 *.png) >"$D/$v/$k.txt"
    done
    cmp -s "$D/one/$k.txt" "$D/apart/$k.txt" || { echo "   other pages at $size pt: $D/one/$k, $D/apart/$k"; bad=1; }
  done
done
for v in one apart; do
  build/xo/bin/xo-panel --cpfont "$1" --places --out "$D/$v/p" "$D/$v/marks.epub" 2>/dev/null >"$D/$v/places.txt"
  grep '^W' "$D/$v/places.txt" | cut -d' ' -f5- >"$D/$v/words.txt"
  python3 -I tests/places.py "$D/$v/marks.epub" <"$D/$v/places.txt" >"$D/$v/check.txt" || { cat "$D/$v/check.txt"; bad=1; }
done
[ -s "$D/one/words.txt" ] && cmp -s "$D/one/words.txt" "$D/apart/words.txt" || { echo "   other words for the dictionary"; bad=1; }
echo "   $changed separate marks: $(cat "$D"/one/[0-9]*.txt | wc -l | tr -d ' ') pages and $(wc -l <"$D/one/words.txt" | tr -d ' ') words, $([ $bad = 0 ] && echo "all the same" || echo "with differences")"
exit $bad

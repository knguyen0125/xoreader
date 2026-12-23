#!/bin/sh
# Looks for wrong pages in the test books (xo-check explains the kinds of
# faults), and for text that is lost: the chapter "narrow" of css21.epub has
# three texts of counted words (GDDD, GDDG... and daaa, daab...), which must all be on a page.
#
#   tests/page-check.sh [FOLDER WITH xo-check AND xo-panel]
#
# Cut words in narrow columns ("cut") and characters that no font has
# ("missing") are known: they do not fail the test.
cd "$(dirname -- "$0")/.."
BIN="${1:-build/xo/bin}"
FONT="${XO_CPFONT:-out/fonts/XO-Bitter}"
D="$(mktemp -d)"
trap 'rm -rf "$D"' EXIT
python3 -I tests/css21/make.py "$D/css21.epub"
python3 -I tests/dropcaps/make.py "$D/dropcaps.epub"
cp build/se-features/test-author_xoreader-feature-test.epub "$D/feature.epub"
for book in css21 dropcaps feature; do
  for size in 10 14 20; do
    { "$BIN/xo-check" --cpfont "$FONT" --size "$size" --out "$D/$book-$size" "$D/$book.epub" >"$D/$book-$size.txt" 2>&1 ||
      echo "E xo-check failed" >>"$D/$book-$size.txt"; } &
  done
done
"$BIN/xo-panel" --cpfont "$FONT" --places --out "$D/places" "$D/css21.epub" >"$D/places.txt" 2>/dev/null &
wait
bad=0
for t in "$D"/*-[12][0-9].txt; do
  faults="$(grep -E '^(E|P (chapter|blank|edge|over|lone|early|touch|near|outside|frame|high|low|onimage)) ' "$t")"
  grep -q '^S ' "$t" || faults="$faults no result"
  [ -z "$faults" ] && continue
  bad=1
  echo "   $(basename "$t" .txt) pt: $(echo "$faults" | tr '\n' ' ')"
  grep -E '^F (chapter|blank|edge|over|lone|early|touch|near|outside|frame|high|low|onimage) ' "$t" | head -3 | cut -c1-110 | sed 's/^/     /'
done
python3 -I - "$D/places.txt" <<'P' || bad=1
import re, sys
words = []
for w in re.findall(r"^W \d+ \d+ 0 ([GH][DGHMNOQUWX]{3}|d[a-j]{3})$", open(sys.argv[1]).read(), re.M):
    letters = "abcdefghij" if w.islower() else "DGHMNOQUWX"
    words.append(int("".join(str(letters.index(c)) for c in w)))
for first, count in ((1000, 500), (2000, 500), (3000, 330)):
    want = list(range(first, first + count))
    if not any(words[k:k + count] == want for k, w in enumerate(words) if w == first):
        sys.exit("   the counted words from %d on are not complete" % first)
P
[ "$bad" = 0 ] && echo "   3 books at 10, 14 and 20 pt: no wrong page, no lost text"
exit "$bad"

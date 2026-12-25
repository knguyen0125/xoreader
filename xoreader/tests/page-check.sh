#!/bin/sh
# Looks for wrong pages in the test books (xo-check explains the kinds of
# faults), and for text that is lost: the chapter "narrow" of css21.epub has
# (and "extreme": some words that were lost once)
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
python3 -I tests/bidi/make.py "$D/bidi.epub"
python3 -I tests/bidi/arabic.py "$D/arabic.epub"
# A complete book in one chapter file: 1.4 MB, more than 4,096 pages.
python3 -I - "$D/onefile.epub" "$D/css21.epub" <<'P'
import sys, zipfile
z = zipfile.ZipFile(sys.argv[2])
opf = z.read("c.opf").decode()
item = '<item id="big" href="big.xhtml" media-type="application/xhtml+xml"/>'
opf = opf[:opf.index("<manifest>")].replace(">css21<", ">onefile<") + "<manifest>" + item + '</manifest><spine><itemref idref="big"/></spine></package>'
out = zipfile.ZipFile(sys.argv[1], "w", zipfile.ZIP_DEFLATED)
out.writestr("META-INF/container.xml", z.read("META-INF/container.xml"))
out.writestr("c.opf", opf)
out.writestr("big.xhtml", '<html xmlns="http://www.w3.org/1999/xhtml"><head><title>Big</title></head><body>%s</body></html>'
             % ("<p>%s</p>\n" % ("The rain moved slowly over the roof. " * 12) * 3600))
out.close()
P
for book in css21 dropcaps feature; do
  for size in 10 14 20; do
    { "$BIN/xo-check" --cpfont "$FONT" --size "$size" --out "$D/$book-$size" "$D/$book.epub" >"$D/$book-$size.txt" 2>&1 ||
      echo "E xo-check failed" >>"$D/$book-$size.txt"; } &
  done
done
for size in 10 14 20; do  # Hebrew, when the font with these letters is here
  [ -d out/x4-fonts/XO-Bitter-CJK ] || break
  "$BIN/xo-check" --cpfont out/x4-fonts/XO-Bitter-CJK --size "$size" --out "$D/bidi-$size" "$D/bidi.epub" >"$D/bidi-$size.txt" 2>&1 &
done
for size in 10 14 20; do  # Arabic, when the font is here
  [ -d out/indic-fonts/NotoNaskhArabic ] || break
  "$BIN/xo-check" --cpfont out/indic-fonts/NotoNaskhArabic --size "$size" --out "$D/arabic-$size" "$D/arabic.epub" >"$D/arabic-$size.txt" 2>&1 &
done
if [ -d out/x4-fonts/XO-Bitter-CJK ]; then  # chapter "many": more words than a page can hold
  "$BIN/xo-check" --cpfont out/x4-fonts/XO-Bitter-CJK --size 8 --out "$D/many" "$D/bidi.epub" >"$D/many.txt" 2>&1 &
fi
for tracking in -5 5; do
  "$BIN/xo-check" --cpfont "$FONT" --tracking "$tracking" --out "$D/css21-tracking$tracking-14" "$D/css21.epub" >"$D/css21-tracking$tracking-14.txt" 2>&1 &
done
"$BIN/xo-panel" --cpfont "$FONT" --places --out "$D/places" "$D/css21.epub" >"$D/places.txt" 2>/dev/null &
"$BIN/xo-check" --cpfont "$FONT" --size 20 --out "$D/onefile-20" "$D/onefile.epub" >"$D/onefile-20.txt" 2>&1 &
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
for word in Highline Lowline Tabone Tabend Farword Deepword Endheading; do
  n="$(grep -c "^W .* $word\$" "$D/places.txt")"
  [ "$n" = 1 ] || { echo "   the word $word is on $n pages"; bad=1; }
done
# A drop cap and the rest of its word are one word: the dictionary looks it up.
"$BIN/xo-panel" --cpfont "$FONT" --places --out "$D/caps" "$D/dropcaps.epub" >"$D/caps.txt" 2>/dev/null
for word in Where Winter Quiet Đèn Later Many Stop Perhaps Everything; do
  grep -q "^W .* $word\$" "$D/caps.txt" || { echo "   the word $word with its drop cap is not one word"; bad=1; }
done
grep -q "^W .* Alamp\$" "$D/caps.txt" && { echo "   the letter A and the next word are one word"; bad=1; }
grep -q '^S chapters 1 pages [5-9][0-9][0-9][0-9] ' "$D/onefile-20.txt" || { echo "   the book in one file: $(tail -1 "$D/onefile-20.txt" | cut -c1-80)"; bad=1; }
[ ! -f "$D/many.txt" ] || grep -q '^S chapters 9 pages 2[0-2] ' "$D/many.txt" || { echo "   pages with too many words: $(tail -1 "$D/many.txt" | cut -c1-80)"; bad=1; }
[ "$bad" = 0 ] && echo "   3 books at 10, 14 and 20 pt: no wrong page, no lost text"
exit "$bad"

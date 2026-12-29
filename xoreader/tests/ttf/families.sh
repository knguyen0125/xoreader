#!/bin/sh
# Folders with TTF fonts for the tests of the shaper:
#
#   tests/ttf/families.sh          out/ttf-families/fixed/<family>: the fonts from which scripts/build-indic-fonts.sh
#                                  made the .cpfont families, with their word lists
#   tests/ttf/families.sh --get    also out/ttf-families/variable: downloads variable fonts of Google Fonts (6 MB, once)
cd "$(dirname "$0")/../.." || exit 1
TO=$PWD/out/ttf-families; mkdir -p "$TO/fixed" "$TO/variable"
for d in out/indic-fonts/Noto*/; do
  n=$(basename "$d"); mkdir -p "$TO/fixed/$n"
  for w in Regular Bold; do
    for f in "$PWD/out/font-sources/$n-$w.ttf" "$PWD"/../lib/EpdFont/scripts/downloaded_fonts/"$n"/*/"$n-$w.ttf"; do
      [ -f "$f" ] && ln -sf "$f" "$TO/fixed/$n/$n-$w.ttf"
    done
    ln -sf "$PWD/out/font-sources/NotoSerif-$w.ttf" "$TO/fixed/$n/NotoSerif-$w-Fallback.ttf"
  done
  for f in "$d"*.words; do [ -f "$f" ] && ln -sf "$PWD/$f" "$TO/fixed/$n/"; done
done
[ "$1" = --get ] || exit 0
G=https://raw.githubusercontent.com/google/fonts/main/ofl
for n in NotoSerifKhmer NotoSerifThai NotoSerifLao NotoSerifDevanagari NotoSerifHebrew NotoSerifBengali NotoSerifTamil NotoSerifSinhala NotoSansMyanmar NotoSansThai \
  NotoSerifMalayalam:wght NotoNaskhArabic:wght NotoNastaliqUrdu:wght; do
  axes=wdth,wght; case "$n" in *:*) axes=${n#*:}; n=${n%:*} ;; esac
  mkdir -p "$TO/variable/$n"
  [ -s "$TO/variable/$n/$n.ttf" ] || curl -sfL -o "$TO/variable/$n/$n.ttf" "$G/$(echo "$n" | tr A-Z a-z)/$n%5B$axes%5D.ttf" || echo "   $n: not downloaded"
  for f in "out/indic-fonts/$n"/*.words; do [ -f "$f" ] && ln -sf "$PWD/$f" "$TO/variable/$n/"; done
done
exit 0

#!/bin/sh
# Builds the fonts in the firmware: Noto Sans (upright, italic; every weight from
# 300 to 900) and Noto Sans Mono for code, with the letters below. Some arrows
# come from Noto Sans Math (google/fonts, ofl/notosansmath), as noto-sans-math.ttf.
#
#   scripts/build-builtin-font.sh          writes fonts/builtin/*.ttf
#   scripts/build-builtin-font.sh --check  fails when they are not current
#
# The sources are the ones of the font builder (fonts/build.sh downloads them).
set -e
cd "$(dirname "$0")/.."
SRC=out/font-sources; PY=out/font-venv/bin/python; TO=fonts/builtin
[ "$1" = --check ] && TO=$(mktemp -d)
for f in noto-sans noto-sans-italic noto-sans-mono noto-sans-math; do
  [ -f "$SRC/$f.ttf" ] || { echo "   NOT TESTED: no $SRC/$f.ttf. fonts/build.sh XO-NotoSans downloads it"; exit 0; }
done
[ -x "$PY" ] || uv venv -q out/font-venv
"$PY" -c 'import fontTools' 2>/dev/null || uv pip install -q --python "$PY" "fonttools>=4.62.1"
# Latin with all accents, Vietnamese, Cyrillic, Greek of today, signs. The first
# line is what the font in the firmware had before 2026-12-30: none of it may go.
LETTERS="U+0020-007E,U+00A0-017F,U+018F,U+01A0-01A1,U+01AF-01B0,U+01C4-021F,U+0259,U+0300-036F,U+0400-04FF,U+1EA0-1EF9,U+2000-2064,U+2066-2071,U+2074-208E,U+2090-209C,U+20A0-20C0,U+2212,U+FB00-FB06,U+FFFD,\
U+0384-03CE,U+03D1,U+03D5-03D6,U+2100,U+2103,U+2105,U+2109,U+2113,U+2116-2117,U+2120,U+2122,U+2126,U+212E,U+2150-215F,U+2184,U+2190-2199,U+21D2,U+21D4,\
U+2202,U+2206,U+220F,U+2211,U+2215,U+2219-221A,U+221E,U+222B,U+2248,U+2260,U+2264-2265,U+25A0-25A1,U+25AA-25AB,U+25B2,U+25BA,U+25BC,U+25C4,U+25CA-25CB,U+25CF,U+2605-2606"
W=$(mktemp -d)
make_font() { # source, axes, letters, name
  "$PY" -m fontTools.varLib.instancer "$SRC/$1.ttf" $2 --no-recalc-timestamp -o "$W/$4" >/dev/null 2>&1
  "$PY" -m fontTools.subset "$W/$4" --unicodes="$3" --layout-features=kern,liga,smcp,onum,frac,numr,dnom,ccmp --no-hinting --notdef-outline \
    --no-recalc-timestamp --output-file="$TO/$4"
}
make_font noto-sans "wdth=100 wght=300:900" "$LETTERS" "NotoSans.ttf"
make_font noto-sans-italic "wdth=100 wght=300:900" "$LETTERS" "NotoSans-Italic.ttf"
# Arrows that books use in notes: Noto Sans has none of them.
SIGNS="U+21A9,U+21AA,U+21B5,U+21BA,U+21D1"
for f in NotoSans NotoSans-Italic; do
  "$PY" scripts/add-signs.py "$TO/$f.ttf" "$SRC/noto-sans-math.ttf" "$SIGNS" "$W/$f-signs.ttf" && mv "$W/$f-signs.ttf" "$TO/$f.ttf"
done
make_font noto-sans-mono "wdth=70 wght=400:700" "U+0020-007E" "NotoSansMono.ttf"
rm -rf "$W"
if [ "$1" = --check ]; then
  for f in "$TO"/*.ttf; do cmp -s "$f" "fonts/builtin/$(basename "$f")" || { echo "   fonts/builtin/$(basename "$f") is not current: scripts/build-builtin-font.sh"; exit 1; }; done
  echo "   the fonts in the firmware are current"
else
  ls -l "$TO" | awk 'NR>1 {print "   " $5, $9}'
fi

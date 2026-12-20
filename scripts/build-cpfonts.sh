#!/bin/sh
# Builds the ND_Bitter_M_SC .cpfont family (Bitter Medium, auto-hinted,
# re-centred, darker anti-aliasing, with the small-caps block) at the sizes
# the POC needs. It uses the font pipeline in a crosspoint-reader checkout,
# with the same converter command as its fonts/build_fonts.py.
#
#   scripts/build-cpfonts.sh [SIZES]        # default: 6,7,8,10,12,14,16,18,20,22,24,27
#   FONTS_HOME=/path/to/crosspoint-reader/fonts scripts/build-cpfonts.sh
#
# Output: out/fonts/ND_Bitter_M_SC/ND_Bitter_M_SC_<pt>.cpfont (pt at 150 DPI)
set -e
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
FONTS="${FONTS_HOME:-$HOME/Projects/crosspoint-reader/fonts}"
PY="$FONTS/.venv/bin/python"
OUT="$ROOT/out/fonts/ND_Bitter_M_SC"
SIZES="${1:-6,7,8,10,12,14,16,18,20,22,24,27}"
[ -x "$PY" ] || { echo "no font pipeline venv at $FONTS/.venv" >&2; exit 1; }
mkdir -p "$OUT"
BUILDER="$FONTS/crosspoint-tools/scripts/font-builder"
FB="$BUILDER/default-fallback-fonts"

build_size() {
  "$PY" "$ROOT/scripts/figure_blocks.py" "$FONTS" --recentre "$BUILDER/fontconvert_sdcard.py" \
    --name ND_Bitter_M_SC --size "$1" --intervals reading,default,vietnamese \
    --force-autohint --output-dir "$OUT" --darken-aa \
    --regular "$FONTS/Bitter/static/Bitter-Medium.ttf" \
    --bold "$FONTS/Bitter/static/Bitter-Bold.ttf" \
    --italic "$FONTS/Bitter/static/Bitter-MediumItalic.ttf" \
    --bolditalic "$FONTS/Bitter/static/Bitter-BoldItalic.ttf" \
    --fallback-regular "$FONTS/NotoSerif/static/NotoSerif-Medium.ttf" \
    --fallback-italic "$FONTS/NotoSerif/static/NotoSerif-MediumItalic.ttf" \
    --fallback-bold "$FONTS/NotoSerif/static/NotoSerif-Bold.ttf" \
    --fallback-bolditalic "$FONTS/NotoSerif/static/NotoSerif-BoldItalic.ttf" \
    --default-fallback-font "$FB/NotoSans-Regular.ttf" \
    --default-fallback-font "$FB/NotoSansSymbols-Regular.ttf" \
    --default-fallback-font "$FB/NotoSansSymbols2-Regular.ttf" \
    > "$OUT/build_$1.log" 2>&1
  echo "built size $1 pt"
}

for size in $(echo "$SIZES" | tr ',' ' '); do
  [ -f "$OUT/ND_Bitter_M_SC_$size.cpfont" ] && { echo "have size $size pt"; continue; }
  build_size "$size" &
done
wait
ls -l "$OUT"/*.cpfont

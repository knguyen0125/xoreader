#!/bin/sh
# Builds the ND_Bitter_M_SC .cpfont family (Bitter Medium, auto-hinted,
# re-centred, darker anti-aliasing, with the small-caps block) at the sizes
# the POC needs. It uses the font pipeline in a crosspoint-reader checkout,
# with the same converter command as its fonts/build_fonts.py.
#
#   scripts/build-cpfonts.sh [SIZES]        # default: 6,7,8,10,12,14,16,18,20,22,24,27
#   CJK=1 scripts/build-cpfonts.sh [SIZES]  # ND_Bitter_M_SC_CJK: adds Chinese, Japanese, Korean, Hebrew, emoji
#   FONTS_HOME=/path/to/crosspoint-reader/fonts scripts/build-cpfonts.sh
#
# Output: out/fonts/ND_Bitter_M_SC/ND_Bitter_M_SC_<pt>.cpfont (pt at 150 DPI)
#
# CJK=1 uses CrossPoint's ND_Bitter_M_CJK inputs (fonts/build_fonts.py): the
# cjk-sc and cjk-tc intervals (plus cjk-jp kana, hangul, hebrew and emoji,
# which CrossPoint's family leaves out), Noto Serif merged with LXGW WenKai (CJK only)
# as the per-style gap filler (built by ./build-fonts.sh ND_Bitter_M_CJK into
# fonts/.build), then its default fallback list. About 25 MB per size.
set -e
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
FONTS="${FONTS_HOME:-$HOME/Projects/crosspoint-reader/fonts}"
PY="$FONTS/.venv/bin/python"
NAME=ND_Bitter_M_SC
# greek: polytonic Greek (U+1F00-1FFF); 0x2100-0x214F: letterlike symbols (No., the pound sign of weight).
INTERVALS=reading,default,vietnamese,greek,0x2100-0x214F
[ -n "$CJK" ] && { NAME=ND_Bitter_M_SC_CJK; INTERVALS=$INTERVALS,cjk-sc,cjk-tc,cjk-jp,hangul,hebrew,emoji; }
OUT="$ROOT/out/fonts/$NAME"
SIZES="${1:-6,7,8,10,12,14,16,18,20,22,24,27}"
[ -x "$PY" ] || { echo "no font pipeline venv at $FONTS/.venv" >&2; exit 1; }
mkdir -p "$OUT"
BUILDER="$FONTS/crosspoint-tools/scripts/font-builder"
FB="$BUILDER/default-fallback-fonts"

W="$FONTS/.build"
if [ -n "$CJK" ]; then
  GAP_R="$W/NotoSerif-Medium+WenKaiCJK-Regular.ttf"; GAP_I="$W/NotoSerif-MediumItalic+WenKaiCJK-Regular.ttf"
  GAP_B="$W/NotoSerif-Bold+WenKaiCJK-Medium.ttf"; GAP_BI="$W/NotoSerif-BoldItalic+WenKaiCJK-Medium.ttf"
  for f in "$GAP_R" "$GAP_I" "$GAP_B" "$GAP_BI"; do
    [ -f "$f" ] || { echo "missing $f: run ./build-fonts.sh ND_Bitter_M_CJK in $FONTS first" >&2; exit 1; }
  done
  EXTRA_FB="NotoSans-Regular.ttf NotoSansHebrew-Regular.ttf NotoSansArmenian-Regular.ttf NotoSansGeorgian-Regular.ttf NotoSansEthiopic-Regular.ttf NotoSansCherokee-Regular.ttf NotoSansTifinagh-Regular.ttf NotoSansCoptic-Regular.ttf NotoSansMath-Regular.ttf NotoSansSymbols-Regular.ttf NotoSansSymbols2-Regular.ttf NotoEmoji-Regular.ttf NotoSansCJKtc-Regular.otf NotoSansCJKsc-Regular.otf"
else
  GAP_R="$FONTS/NotoSerif/static/NotoSerif-Medium.ttf"; GAP_I="$FONTS/NotoSerif/static/NotoSerif-MediumItalic.ttf"
  GAP_B="$FONTS/NotoSerif/static/NotoSerif-Bold.ttf"; GAP_BI="$FONTS/NotoSerif/static/NotoSerif-BoldItalic.ttf"
  EXTRA_FB="NotoSans-Regular.ttf NotoSansSymbols-Regular.ttf NotoSansSymbols2-Regular.ttf"
fi
FB_ARGS=""
for f in $EXTRA_FB; do FB_ARGS="$FB_ARGS --default-fallback-font $FB/$f"; done
build_size() {
  # shellcheck disable=SC2086 # FB_ARGS holds several arguments (paths without spaces)
  "$PY" "$ROOT/scripts/figure_blocks.py" "$FONTS" --recentre "$BUILDER/fontconvert_sdcard.py" \
    --name "$NAME" --size "$1" --intervals "$INTERVALS" \
    --force-autohint --output-dir "$OUT" --darken-aa \
    --regular "$FONTS/Bitter/static/Bitter-Medium.ttf" \
    --bold "$FONTS/Bitter/static/Bitter-Bold.ttf" \
    --italic "$FONTS/Bitter/static/Bitter-MediumItalic.ttf" \
    --bolditalic "$FONTS/Bitter/static/Bitter-BoldItalic.ttf" \
    --fallback-regular "$GAP_R" --fallback-italic "$GAP_I" \
    --fallback-bold "$GAP_B" --fallback-bolditalic "$GAP_BI" \
    $FB_ARGS \
    > "$OUT/build_$1.log" 2>&1
  echo "built size $1 pt"
}

for size in $(echo "$SIZES" | tr ',' ' '); do
  [ -f "$OUT/${NAME}_$size.cpfont" ] && { echo "have size $size pt"; continue; }
  build_size "$size" &
done
wait
ls -l "$OUT"/*.cpfont

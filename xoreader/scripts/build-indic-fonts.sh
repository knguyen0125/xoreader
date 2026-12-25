#!/bin/sh
# Builds fonts for scripts that need shaping: Noto Serif for ten Indic scripts,
# for Thai, Lao, Khmer and Myanmar with their word lists, and for Hebrew. Noto
# Naskh for Arabic, Persian and Urdu.
#
#   scripts/build-indic-fonts.sh              all (45 MB)
#   scripts/build-indic-fonts.sh khmer thai   only these
#
# Output: out/indic-fonts/<family>. For the X4: copy the family folder to /fonts
# on the SD card, and select the family in Text Settings. The normal fonts
# (Noto Sans, XO-Bitter...) do not have these letters.
#
# It uses CrossPoint's converter (lib/EpdFont/scripts): XOReader's own font
# builder (fonts/) cannot make shaping tables yet. The fonts have the SIL Open
# Font License, the word lists (ICU) the Unicode License.
set -e
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
PY="$ROOT/out/font-venv/bin/python"
[ -x "$PY" ] || uv venv -q "$ROOT/out/font-venv"
uv pip install -q --python "$PY" "fonttools>=4.62.1" "freetype-py>=2.5.1" "pyyaml>=6.0.3" "zopfli>=0.2.0" uharfbuzz python-bidi
indic="" sea=""
for s in ${*:-devanagari bengali gurmukhi gujarati oriya tamil telugu kannada malayalam sinhala thai lao khmer myanmar hebrew arabic urdu}; do
  case "$s" in
    thai | lao | khmer | myanmar | hebrew | arabic | urdu) sea="$sea $s" ;;
    *) indic="$indic,NotoSerif$(echo "$s" | cut -c1 | tr a-z A-Z)$(echo "$s" | cut -c2-)" ;;
  esac
done
OUT="$ROOT/out/indic-fonts"
mkdir -p "$OUT"
[ -z "$indic" ] || "$PY" "$ROOT/../lib/EpdFont/scripts/build-sd-fonts.py" --only "${indic#,}" --output-dir "$OUT" --jobs 6
[ -z "$sea" ] || "$PY" "$ROOT/scripts/build-sea-fonts.py" "$OUT" $sea

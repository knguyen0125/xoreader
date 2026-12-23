#!/bin/sh
# Builds the Noto fonts of the ten Indic scripts with their shaping tables, for
# the tests and for the SD card: out/indic-fonts/<family>/*.cpfont (30 MB).
#
# It uses CrossPoint's converter (lib/EpdFont/scripts): XOReader's own font
# builder (fonts/) cannot make shaping tables yet. The fonts have the SIL Open
# Font License. For the X4: copy a family folder to /fonts on the SD card.
set -e
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
PY="$ROOT/out/font-venv/bin/python"
[ -x "$PY" ] || uv venv -q "$ROOT/out/font-venv"
uv pip install -q --python "$PY" "fonttools>=4.62.1" "freetype-py>=2.5.1" "pyyaml>=6.0.3" "zopfli>=0.2.0" uharfbuzz
only=""
for s in Devanagari Bengali Gurmukhi Gujarati Oriya Tamil Telugu Kannada Malayalam Sinhala; do only="$only,NotoSerif$s"; done
"$PY" "$ROOT/../lib/EpdFont/scripts/build-sd-fonts.py" --only "${only#,},NotoSansDevanagari,NotoSansTamil" --output-dir "$ROOT/out/indic-fonts" --jobs 6

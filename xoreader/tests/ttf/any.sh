#!/bin/sh
# Fonts as somebody copies them onto the card: each family gets an index with the
# memory of the X4, and with a limit for the reads of the card (0.8 ms each).
#
#   tests/ttf/any.sh              the difficult families, and each 60th of Google Fonts
#   tests/ttf/any.sh --all        all families (about 2,000, a quarter of an hour)
#   tests/ttf/any.sh FOLDER...    these families
#
# Needs out/gf-repo, a clone of github.com/google/fonts (4 GB, not in git), and
# build/xo/bin/ttf-dump, which tests/ttf/run.sh makes. DUMP=FILE takes another one.
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)"
cd "$ROOT" || exit 1
R="$ROOT/out/gf-repo"
export DUMP="${DUMP:-$ROOT/build/xo/bin/ttf-dump}"
if [ "${1:-}" = --one ]; then
  d="$(mktemp -d "${TMPDIR:-/tmp}/any-XXXXXX")"; mkdir "$d/f"
  find "$2" -maxdepth 1 \( -name '*.ttf' -o -name '*.otf' \) -exec ln -s {} "$d/f/" \;
  XO_TTF_MEMORY=104 XO_TTF_SMALL=1 XO_TTF_TRACE=1 perl -e 'alarm 60; exec @ARGV' "$DUMP" "$d/f" "$d/c" 14 0 >"$d/o" 2>"$d/e"
  r=$?
  reads="$(grep -oE '[0-9]+ reads' "$d/e" | grep -oE '[0-9]+' | tail -1)"; peak="$(grep -oE 'peak [0-9]+' "$d/e" | grep -oE '[0-9]+')"
  echo "$r ${reads:-0} ${peak:-0} $(grep -c '^c' "$d/o") $(basename "$2")"
  rm -rf "$d"
  exit 0
fi
HARD="merriweather playfair robotoserif winkyrough googlesansflex newsreader literata pottaone newtegomin gulzar inter ibmplexsans
montserratalternates playfairdisplaysc sourcesans3 kanit chirongoroundtc chironsunghk robotoflex notosansolditalic"
list() {
  case "${1:-}" in
    --all) ls -d "$R"/ofl/*/ "$R"/apache/*/ "$R"/ufl/*/ ;;
    "") for n in $HARD; do echo "$R/ofl/$n/"; done; ls -d "$R"/ofl/*/ | awk 'NR % 60 == 7' ;;
    *) for f in "$@"; do echo "$f"; done ;;
  esac | while IFS= read -r f; do f="${f%/}"; [ -z "$(find "$f" -maxdepth 1 \( -name '*.ttf' -o -name '*.otf' \) | head -1)" ] || echo "$f"; done
}
[ $# -gt 0 ] && [ "$1" != --all ] || [ -d "$R/ofl" ] || { echo "   NOT TESTED: any font (no out/gf-repo)"; exit 0; }
[ -x "$DUMP" ] || { echo "   any font: no $DUMP, run tests/ttf/run.sh first"; exit 1; }
# notocoloremojicompattest has only pictures in color: no letter that can be drawn.
list "$@" | grep -v notocoloremojicompattest | tr '\n' '\0' | xargs -0 -n1 -P"${JOBS:-6}" "$0" --one | sort -k5 | awk '
  { n++; if ($2 > most) { most = $2; slow = $5 } if ($3 > peak) { peak = $3; large = $5 } }
  $1 != 0 || $2 > 30000 || $4 < 20 { bad++; print "     exit " $1 ", " $2 " reads, " $3 " KB, " $4 " letters: " $5 }
  END { print "   any font: " n " families, " bad + 0 " not good, at most " most " reads (" slow ") and " peak " KB (" large ")"; exit bad > 0 || n == 0 }'

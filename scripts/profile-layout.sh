#!/bin/sh
# Profiles a book's layout on the host (macOS "sample"): the functions that
# take the most time, and the layout time. scripts/profile-layout.sh BOOK.epub
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
T="$(mktemp -d)"
"$ROOT/build/xo/bin/xo-render" --crosspoint --pages 0 --out "$T/o" --cache "$T/w" "$1" 2>&1 | grep -o "layout [0-9]* ms\|kern [0-9]* / [0-9]*\|[0-9]* file reads"
(for i in 1 2 3 4; do "$ROOT/build/xo/bin/xo-render" --crosspoint --pages 0 --out "$T/o" --cache "$T/c$i" "$1" >/dev/null 2>&1; done) &
for i in 1 2 3; do
  sleep 0.25
  p="$(pgrep -n xo-render)" && sample "$p" 1 1 -f "$T/s$i" >/dev/null 2>&1
done
wait
sed -n '/Sort by top of stack/,/Binary Images/p' "$T"/s? | grep "in xo-render" | sed -E 's/\(in xo-render\)//; s/freeink::book::\(anonymous namespace\):://g' |
  awk '{n=$NF; $NF=""; a[$0]+=n; t+=n} END {for (k in a) printf "%5.1f%% %s\n", 100*a[k]/t, k}' | sort -rn | head -${2:-14} | cut -c1-140
rm -rf "$T"

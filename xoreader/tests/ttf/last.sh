#!/bin/sh
# A letter that neither the reading font nor the font for other languages has comes from
# the last font, the Noto Sans of the firmware. The case: the back arrow of a note, on a
# card with Noto Serif for other languages.
#
#   tests/ttf/last.sh [BIN]      BIN: build/xo/bin
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)"; cd "$ROOT" || exit 1
B="${1:-build/xo/bin}"; F="out/font-release/card/fonts"; D="$ROOT/out/last-check"
[ -d "$F/NotoSerif" ] || { echo "   NOT TESTED: no $F. Build it once: scripts/build-font-release.py"; exit 0; }
rm -rf "$D"; mkdir -p "$D/last" "$D/make/META-INF" "$D/make/O"
cp fonts/builtin/NotoSans.ttf "$D/last/NotoSans-Regular.ttf"
python3 -I - "$D/note.epub" <<'PYTHON'
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1], "w")
z.writestr("mimetype", "application/epub+zip")
z.writestr("META-INF/container.xml", '<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles><rootfile full-path="o.opf" media-type="application/oebps-package+xml"/></rootfiles></container>')
z.writestr("o.opf", '<package version="3.0" xmlns="http://www.idpf.org/2007/opf" unique-identifier="i"><metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:identifier id="i">last</dc:identifier><dc:title>Last</dc:title><dc:language>en</dc:language></metadata><manifest><item id="c" href="c.xhtml" media-type="application/xhtml+xml"/></manifest><spine><itemref idref="c"/></spine></package>')
z.writestr("c.xhtml", '<html xmlns="http://www.w3.org/1999/xhtml"><head><title>c</title></head><body><p>A short note. \u21a9</p><p>Greek \u03b1, Russian \u0436, and back \u21a9 again.</p></body></html>')
PYTHON
page() { XO_BACKUP="$2" "$B/xo-render" --cpfont "$F/Bitter" --out "$D/$1" --cache "$D/$1/cache" "$D/note.epub" >"$D/$1.txt" 2>&1; find "$D/$1" -name '*.p[gn][mg]' | sort | head -1 | xargs cat | shasum | cut -c1-12; }
box="$(page box "other=$F/NotoSerif")"; last="$(page last "other=$F/NotoSerif:last=$D/last")"; sans="$(page sans "other=$F/NotoSerif:last=$D/last")"
bad=0
[ "$box" != "$last" ] && [ "$last" = "$sans" ] || bad=1
echo "   the last font: page $box without it, $last with it, faults: $bad"
exit $bad

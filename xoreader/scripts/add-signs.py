#!/usr/bin/env python3
"""Adds signs of another font to a variable TrueType font (scripts/build-builtin-font.sh).

    add-signs.py FONT SIGNS_FONT U+21A9,U+21AA... OUT

Noto Sans has no arrow back to the text (U+21A9), which stands at the end of each
note in many books. Noto Sans Math has it. A sign has the same form in all weights.
"""
import sys

from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.ttLib import TTFont

NO_VARIATION = 0xFFFFFFFF

font, signs = TTFont(sys.argv[1], recalcTimestamp=False), TTFont(sys.argv[2])
assert font["head"].unitsPerEm == signs["head"].unitsPerEm
font.ensureDecompiled()  # each table is read with the number of glyphs of today
source, glyphs = signs.getBestCmap(), signs.getGlyphSet()
order = font.getGlyphOrder()
hvar = font["HVAR"].table if "HVAR" in font else None
if hvar is not None and hvar.AdvWidthMap is None:  # a glyph's own number was its entry: say so, before there are more
    from fontTools.ttLib.tables import otTables
    hvar.AdvWidthMap = otTables.VarIdxMap()
    hvar.AdvWidthMap.mapping = {name: i for i, name in enumerate(order)}
for code in sys.argv[3].split(","):
    cp = int(code[2:], 16)
    if cp in font.getBestCmap():
        continue
    name = "uni%04X" % cp
    pen = TTGlyphPen(None)
    glyphs[source[cp]].draw(pen)
    font["glyf"][name] = pen.glyph()  # it adds the name to the order
    font["hmtx"][name] = signs["hmtx"][source[cp]]
    if "gvar" in font:
        font["gvar"].variations[name] = []
    if hvar is not None:
        hvar.AdvWidthMap.mapping[name] = NO_VARIATION
    for table in font["cmap"].tables:
        if table.isUnicode() and (cp <= 0xFFFF or table.format == 12):
            table.cmap[cp] = name
font.save(sys.argv[4])

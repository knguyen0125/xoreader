#!/usr/bin/env python3
"""Compares the tables of a TTF family, as the engine makes them, with HarfBuzz:
the widths, the ligatures and the kerning of all pairs of letters.

  out/font-venv/bin/python tests/ttf/compare.py DUMP.txt FONT.ttf SIZE

DUMP.txt: the output of ttf-dump. Needs uharfbuzz and fonttools.
"""
import sys, collections
import uharfbuzz as hb
from fontTools.ttLib import TTFont

dump, path, size = sys.argv[1], sys.argv[2], int(sys.argv[3])
adv, lig, kern = {}, {}, {}
for line in open(dump):
    p = line.split(); n = list(map(int, p[1:]))
    if p[0] == "c": adv[n[0]] = n[1]
    elif p[0] == "l": lig[n[0], n[1]] = n[2]
    else: kern[n[0], n[1]] = n[2]
t = TTFont(path); cmap = t.getBestCmap(); upem = t["head"].unitsPerEm; order = {n: i for i, n in enumerate(t.getGlyphOrder())}
units = size * 150 / 72 / upem * 16
bad = [(hex(c), adv.get(c), t["hmtx"][g][0] * units) for c, g in cmap.items() if c < 0x30000 and not 0xE800 <= c < 0xED00 and abs(adv.get(c, -99) - t["hmtx"][g][0] * units) > 1.01]
print("characters", len(adv), "widths wrong", len(bad), bad[:3])
font = hb.Font(hb.Face(hb.Blob.from_file_path(path)))
letters = [c for c in cmap if c < 0x250 or 0x1E00 <= c < 0x1F00 or 0x2000 <= c < 0x2070 or 0x370 <= c < 0x530]
marks = {c for c in letters if 0x300 <= c < 0x370 or 0x483 <= c < 0x48A or 0x2000 <= c < 0x2010 or 0x2028 <= c < 0x2030 or 0x2060 <= c}
letters = [c for c in letters if c not in marks and c != 0xAD and c != 0x2044]  # HarfBuzz makes fractions at U+2044
wrong, checked, most = collections.Counter(), 0, []
off = {"liga": False, "clig": False, "calt": False, "ccmp": False, "rlig": False, "locl": False, "kern": True, "frac": False, "numr": False, "dnom": False, "mark": False, "mkmk": False}
for l in letters:
    buf = hb.Buffer(); text = [l]
    for r in letters: text += [r, l]
    buf.add_codepoints(text); buf.direction = "ltr"; buf.script = "Latn"; buf.language = "en"
    hb.shape(font, buf, off)
    pos, info = buf.glyph_positions, buf.glyph_infos
    if len(pos) != len(text): continue
    w = t["hmtx"][cmap[l]][0]
    for k, r in enumerate(letters):
        v = pos[2 * k].x_advance - w; want = max(-128, min(127, v * units)); got = kern.get((l, r), 0); checked += 1
        if abs(got - want) > 1.01:
            wrong["wrong"] += 1
            if len(most) < 12: most.append((chr(l) + chr(r), got, round(want, 1)))
print("pairs", checked, "wrong", wrong["wrong"], most)
print("ligatures", {chr(a) + chr(b): hex(c) for (a, b), c in sorted(lig.items())})

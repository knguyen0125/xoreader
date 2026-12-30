#!/usr/bin/env python3
# Letters that are equally high in the font must be equally high on the page:
# "r" one pixel lower than "o" is easy to see in a word.
#
#   heights.py DUMP CACHE FOLDER...      8 to 22 pt, regular, italic, bold and bold italic
#
# Small letters, capitals, small capitals and figures; the tops and the bottoms. In a
# group, each letter must have the row of the most. Round letters reach a little farther
# than flat ones: with a difference of less than 0.7 px they are one group, else two.
# Prints the letters that are wrong, and exits with 1.
import glob, os, subprocess, sys
from collections import Counter
from fontTools.pens.boundsPen import BoundsPen
from fontTools.ttLib import TTFont
from fontTools.varLib.instancer import instantiateVariableFont

SMALL, CAPITALS = "xnmruaeocsvwzpq", "HEOCGSBDRUZTPFKLMN"
SMALL_CAPITALS = 0xE800  # + 0 to 25: a to z
MARKED = "\u1ea1\u1eb9\u1ecd"  # letters with a dot below: as high as the plain ones
WEIGHT = int(os.environ.get("WEIGHT", "400"))  # of the text, for a variable font
dump, cache, *folders = sys.argv[1:]


def outline(folder, style):
    """The font file of a style, with the weight that the test asks for."""
    files = sorted(glob.glob(folder + "/*.[to]tf"))
    for f in files:
        n = os.path.basename(f)
        if ("Italic" in n) != bool(style & ITALIC):
            continue
        t = TTFont(f, lazy=True)
        if "fvar" in t:
            axes = {a.axisTag: a.defaultValue for a in t["fvar"].axes}
            if "wght" in axes:
                a = next(a for a in t["fvar"].axes if a.axisTag == "wght")
                axes["wght"] = min(max(700 if style & BOLD else WEIGHT, a.minValue), a.maxValue)
            return instantiateVariableFont(TTFont(f), axes)
        if ("Bold" in n) == bool(style & BOLD):
            return t
    return None


BOLD, ITALIC = 1, 2


def small_capitals(font):
    """a -> the small capital of a, as the font says (smcp)."""
    out = {}
    if "GSUB" in font:
        table = font["GSUB"].table
        for record in table.FeatureList.FeatureRecord if table.FeatureList else []:
            for k in record.Feature.LookupListIndex if record.FeatureTag == "smcp" else []:
                for sub in table.LookupList.Lookup[k].SubTable:
                    out.update(getattr(getattr(sub, "ExtSubTable", sub), "mapping", {}))
    return {a: b for a, b in out.items() if isinstance(b, str)}


total, wrong, worst, skipped = 0, 0, Counter(), 0
for folder in folders:
    name = os.path.basename(folder.rstrip("/"))
    for style in range(4):
        font = outline(folder, style)
        if font is None:
            skipped += 1
            continue
        cmap, glyphs, em, tops, ends = font.getBestCmap(), font.getGlyphSet(), font["head"].unitsPerEm, {}, {}
        small = small_capitals(font)
        names_of = {c: cmap[ord(c)] for c in SMALL + CAPITALS + MARKED + "bdhklit0123456789" if ord(c) in cmap}
        names_of.update({chr(SMALL_CAPITALS + k): small[cmap[0x61 + k]] for k in range(26) if cmap.get(0x61 + k) in small})
        for c, glyph in names_of.items():
            pen = BoundsPen(glyphs)
            glyphs[glyph].draw(pen)
            if pen.bounds:
                ends[c], tops[c] = pen.bounds[1], pen.bounds[3]
        env = {**os.environ, "XO_TTF_WEIGHT": str(WEIGHT), "XO_TTF_BOLD": "700"}
        out = subprocess.run([dump, folder, f"{cache}/{name}", "rows", str(style)], capture_output=True, text=True, env=env).stdout
        rows = {}
        for line in out.splitlines():
            _, pt, cp, top, bottom, _ = line.split()
            rows[int(pt), chr(int(cp))] = int(top), int(bottom)
        if not rows:
            print(f"     {name}, style {style}: nothing drawn")
            wrong += 1
        capitals = [chr(SMALL_CAPITALS + ord(c) - 0x41) for c in CAPITALS]
        for pt in range(8, 23):
            unit = pt * 150 / 72 / em
            for part, letters, flat, round_, high in (("top", SMALL + MARKED, "x", "o", tops), ("top", CAPITALS, "H", "O", tops), ("top", "0123456789", "7", "0", tops),
                                                      ("top", capitals, capitals[0], capitals[2], tops), ("bottom", "xnmruaeocsvwzbdhklit", "x", "o", ends),
                                                      ("bottom", CAPITALS, "H", "O", ends), ("bottom", "0123456789", "1", "0", ends), ("bottom", capitals, capitals[0], capitals[2], ends)):
                have = [c for c in letters if c in high and (pt, c) in rows]
                if flat not in have or round_ not in have:
                    continue
                near = lambda h: [c for c in have if abs(high[c] - h) * unit <= 0.1]
                low, top_ = near(high[flat]), near(high[round_])
                groups = [low + [c for c in top_ if c not in low]] if abs(high[round_] - high[flat]) * unit < 0.7 else [low, top_]
                at = 0 if part == "top" else 1
                for group in groups:
                    height = Counter(rows[pt, c][at] for c in group).most_common(1)[0][0]
                    bad = [c for c in group if rows[pt, c][at] != height]
                    total += len(group)
                    if bad:
                        wrong += len(bad)
                        worst[name] += len(bad)
                        if os.environ.get("V"):
                            show = lambda c: c if ord(c) < 0xE800 else "sc-" + chr(ord(c) - SMALL_CAPITALS + 0x61)
                            print(f"     {name}, style {style}, {pt} pt, {part}: " + " ".join(f"{show(c)}{rows[pt, c][at] - height:+d}" for c in bad))
print(f"   heights: {len(folders)} families, {total} letters, {wrong} not as high as the others"
      + (": " + ", ".join(f"{n} {k}" for n, k in worst.most_common(12)) if worst else ""))
# Very thin tops can fall under half a pixel: LIMIT=0.003 permits 3 of 1,000.
sys.exit(1 if wrong > float(os.environ.get("LIMIT", "0")) * total or not total else 0)

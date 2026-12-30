#!/usr/bin/env python3
# Two things that every font decides itself, against HarfBuzz: which letter a variable
# font draws at a weight (some exchange "v" or "$" for another form), and its kerning.
#
#   exchange.py DUMP CACHE FONT.ttf...      each variable font at 400 and 700
#
# Prints the fonts with a difference, and exits with 1. LIMIT: letters and pairs of a
# font that may differ (0).
import os, shutil, string, subprocess, sys
import uharfbuzz as hb
from fontTools.ttLib import TTFont

dump, cache, *fonts = sys.argv[1:]
LETTERS = string.ascii_letters + string.digits + ".,’”-$&éüñđ"
OFF = {"liga": False, "clig": False, "dlig": False, "ccmp": False, "calt": False}  # what depends on the neighbours
bad = letters = pairs = 0
for path in fonts:
    font = TTFont(path, lazy=True)
    axes = {a.axisTag: a for a in font["fvar"].axes} if "fvar" in font else {}
    cmap, upem = font.getBestCmap() or {}, font["head"].unitsPerEm
    for weight in (400, 700) if "wght" in axes else (400,):
        name = f"{cache}/{os.path.basename(path)}-{weight}"
        shutil.rmtree(name, ignore_errors=True)
        os.makedirs(name + "/f")
        # One font is the family, so the text is drawn at this weight.
        os.symlink(os.path.abspath(path), name + "/f/Test-Regular.ttf")
        env = {**os.environ, "XO_TTF_WEIGHT": str(weight), "XO_TTF_BOLD": "900"}
        out = subprocess.run([dump, name + "/f", name + "/c", "14", "0"], capture_output=True, text=True, env=env).stdout
        width, kern = {}, {}
        for line in out.splitlines():
            p = line.split()
            if p[0] == "c":
                width[int(p[1])] = int(p[2])
            elif p[0] == "k":
                kern[int(p[1]), int(p[2])] = int(p[3])
        shutil.rmtree(name, ignore_errors=True)
        shaper = hb.Font(hb.Face(hb.Blob.from_file_path(path)))
        if "wght" in axes:
            shaper.set_variations({"wght": min(max(weight, axes["wght"].minValue), axes["wght"].maxValue)})
        unit = 14 * 150 / 72 / upem * 16

        def advance(text, kerning):
            b = hb.Buffer()
            b.add_str(text)
            b.guess_segment_properties()
            hb.shape(shaper, b, {**OFF, "kern": kerning})
            return sum(p.x_advance for p in b.glyph_positions) * unit

        have = [c for c in LETTERS if ord(c) in cmap]
        wrong = [c for c in have if abs(width.get(ord(c), 0) - advance(c, False)) > 1.5]
        letters += len(have)
        alone = {c: advance(c, False) for c in have}
        wrong_pairs = []
        for a in have:
            for b in have:
                pairs += 1
                true = advance(a + b, True) - advance(a + b, False)
                if abs(kern.get((ord(a), ord(b)), 0) - true) > 4:
                    wrong_pairs.append(a + b)
        if len(wrong) + len(wrong_pairs) > int(os.environ.get("LIMIT", "0")):
            bad += 1
            print(f"     {os.path.basename(path)}, {weight}: {len(wrong)} letters {''.join(wrong)[:20]}, {len(wrong_pairs)} of {len(have) ** 2} pairs {' '.join(wrong_pairs[:6])}")
print(f"   letters and kerning of the font itself: {len(fonts)} files, {letters} letters, {pairs} pairs, {bad} with differences")
sys.exit(1 if bad else 0)

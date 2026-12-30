#!/usr/bin/env python3
# The body of a letter with a mark must be as high as the same letter without one ("ư" as
# "u"), and i, j, h, b and d as high as "x", "n" and "o": "i" one pixel lower than "n" shows
# in "minimum". The highest point of these letters is the mark, the dot or the stem, so
# heights.py does not see it.
#
#   inner.py DUMP CACHE FOLDER...      8 to 22 pt, four styles
#
# LIMIT: the part of the letters that may be wrong (0). With small bold letters, a mark can
# touch the body: these have another height, and more than 2 px is not counted.
import os, subprocess, sys, unicodedata
from collections import Counter

dump, cache, *folders = sys.argv[1:]
LETTERS = "ijhbd" + "ìíỉĩịàáảãạâăầấẩẫậằắẳẵặèéẻẽẹêềếểễệòóỏõọôồốổỗộơờớởỡợùúủũụưừứửữựỳýỷỹỵçñöüëïäåčšžřňě"


def body(c, w, h, y, levels):
    ink = [[v >= "2" for v in levels[k * w:(k + 1) * w]] for k in range(h)]
    parts = unicodedata.normalize("NFD", c)
    if parts[0] in "hbd":  # beside the stem
        lo, hi = (int(w * 0.18), int(w * 0.48)) if parts[0] == "d" else (int(w * 0.52), int(w * 0.8))
        rows = [any(r[lo:hi]) for r in ink]
        k = next((k for k in range(h) if rows[k] and -(y + k) > 3), None)
        return -(y + k) if k is not None else None
    rows = [any(r[:int(w * 0.5)] if "\u031b" in parts else r) for r in ink]  # not the horn of ơ
    k = next((k for k in range(h) if -(y + k) == 3), None)  # inside the body, over a dot below
    if k is None or not rows[k]:
        return None
    while k > 0 and rows[k - 1]:
        k -= 1
    return -(y + k)


total, wrong = 0, Counter()
for folder in folders:
    name = os.path.basename(folder.rstrip("/"))
    for style in range(4):
        env = {**os.environ, "XO_TTF_WEIGHT": os.environ.get("WEIGHT", "400"), "XO_TTF_BOLD": "700"}
        out = subprocess.run([dump, folder, f"{cache}/{name}", "pictures", str(style)], capture_output=True, text=True, env=env).stdout
        glyphs = {}
        for line in out.splitlines():
            _, pt, cp, w, h, _, y, levels = line.split()
            glyphs[int(pt), chr(int(cp))] = int(w), int(h), int(y), levels
        for pt in range(8, 23):
            usual = Counter(body(c, *glyphs[pt, c]) for c in "xnomruaesc" if (pt, c) in glyphs).most_common(1)
            if not usual or usual[0][0] is None:
                continue
            bad = []
            for c in LETTERS:
                at, want = body(c, *glyphs[pt, c]) if (pt, c) in glyphs else None, usual[0][0]
                parts = unicodedata.normalize("NFD", c)
                if len(parts) > 1:  # its own letter; with a horn, the left half of both
                    if (pt, parts[0]) not in glyphs:
                        continue
                    w, h, y, levels = glyphs[pt, parts[0]]
                    half = glyphs[pt, c][0] // 2 if "\u031b" in parts else w
                    k = next((k for k in range(h) if any(v >= "2" for v in levels[k * w:k * w + half])), None)
                    want = -(y + k) if k is not None and parts[0] != "i" else body(parts[0], w, h, y, levels)
                if at is None or want is None:
                    continue
                total += 1
                if 0 < abs(at - want) <= 2:
                    bad.append(f"{c}{at - want:+d}")
            wrong[name] += len(bad)
            if bad and os.environ.get("V"):
                print(f"     {name}, style {style}, {pt} pt: " + " ".join(bad))
n = sum(wrong.values())
print(f"   bodies under dots and marks: {len(folders)} families, {total} letters, {n} not as high as the others" + (": " + ", ".join(f"{a} {b}" for a, b in wrong.most_common(8) if b) if n else ""))
sys.exit(1 if n > float(os.environ.get("LIMIT", "0")) * total or not total else 0)

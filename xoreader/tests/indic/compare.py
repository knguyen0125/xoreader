#!/usr/bin/env python3
"""Compares the shaper with HarfBuzz: compare.py [--count N] [--seed N] FAMILY_DIR...

Needs the Python package uharfbuzz, and tests/indic/shape.cpp in build/xo/bin/indic-shape.
Both read the layout tables in the .cpfont. The glyphs, advances (1/16 px) and
offsets (px) of each word must be equal. A folder with TTF fonts: HarfBuzz reads
the font itself, a variable one at the weights of --weights.
"""
import argparse, glob, os, random, struct, subprocess, sys, tempfile
import uharfbuzz as hb

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from scripts import FAMILY, NAMES, Letters

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
a = argparse.ArgumentParser()
a.add_argument("families", nargs="+")
a.add_argument("--count", type=int, default=3000)
a.add_argument("--seed", type=int, default=1)
a.add_argument("--weights", default="400,700", help="of the text and of bold")
a.add_argument("--bin", default=os.path.join(ROOT, "build/xo/bin/indic-shape"))
o = a.parse_args()


def blob(path, style):
    b = open(path, "rb").read()
    for s in range(b[12]):
        t = b[32 + 32 * s:64 + 32 * s]
        if t[0] == style:
            at = struct.unpack_from("<I", t, 28)[0]
            em, n = struct.unpack_from("<II", b, at + 8)
            return em, b[at + 20:at + 20 + n]


def ttf(folder, style):
    """The file of the style, and bold of the regular one when it is missing."""
    files = [f for f in glob.glob(folder + "/*.[to]tf") if "Fallback" not in f]
    bold = [f for f in files if "Bold" in os.path.basename(f)]
    file = bold[0] if style == 1 and bold else next(f for f in files if f not in bold)
    return hb.Face(open(file, "rb").read())


bad = total = 0
cache = tempfile.TemporaryDirectory()
for family in o.families:
    env = {**os.environ, "XO_TTF_CACHE": os.path.join(cache.name, os.path.basename(family.rstrip("/"))), "XO_TTF_WEIGHT": o.weights.split(",")[0], "XO_TTF_BOLD": o.weights.split(",")[1]}
    name = os.path.basename(family.rstrip("/"))
    k = next(i for i, n in enumerate(NAMES) if any(x in name for x in FAMILY.get(n, (n,))))
    R = random.Random(o.seed * 100 + k)
    letters = Letters(k)
    words = letters.words + [letters.word(R) for _ in range(o.count)]
    if NAMES[k] == "Arabic":  # numbers, also in the sign of a verse
        words += [R.choice(["", *map(chr, (0x6DD, 0x6DD, 0x600, 0x601, 0x603))]) + "".join(chr(R.choice(z) + R.randrange(10)) for _ in range(R.choice([1, 2, 3, 6])))
                  for z in ([0x6F0], [0x6F0], [0x660, 0x6F0]) for _ in range(150)]
        words = [w for w in words if not 0x660 <= ord(w[0]) <= 0x669]
    for pt in (14,):
        path = os.path.join(family, "%s_%d.cpfont" % (name, pt))
        for style, language in [(0, ""), (1, "")] + ([(0, "ur"), (0, "fa"), (1, "sd")] if NAMES[k] == "Arabic" else []):
            vector = not os.path.exists(path)
            if vector:
                font, em = hb.Font(ttf(family, style)), (pt * 64 * 150 + 36) // 72
                font.set_variations({"wght": int(o.weights.split(",")[style & 1])})
            else:
                em, data = blob(path, style)
                font = hb.Font(hb.Face(data))
            font.scale = (em, em)
            font.ppem = ((em + 32) >> 6, (em + 32) >> 6)
            out = subprocess.run([o.bin, family, str(int(pt * 150 / 72 + 0.5)), str(style), language],
                                 input="\n".join(words).encode() + b"\n", capture_output=True, env=env).stdout.decode().split("\n")
            wrong = 0
            for word, got in zip(words, out):
                buf = hb.Buffer()
                buf.add_str(word)
                buf.guess_segment_properties()
                buf.language = language or "en"
                if NAMES[k] == "Arabic":  # a word of marks does not say it
                    buf.script, buf.direction = "Arab", "ltr" if ord(word[0]) in (0x600, 0x601, 0x603, 0x6DD, *range(0x6F0, 0x6FA)) else "rtl"
                hb.shape(font, buf)
                px = lambda v: max(-127, min(127, (v + 32) >> 6 if v >= 0 else -((-v + 32) >> 6)))  # a page keeps one byte
                want = " ".join("%d:%d:%d:%d" % (i.codepoint, max(0, (p.x_advance + 2) >> 2), px(p.x_offset), -px(p.y_offset))
                                for i, p in zip(buf.glyph_infos, buf.glyph_positions))
                total += 1
                if got != want and not (got == "-" and all(0x951 <= ord(c) <= 0x965 for c in word)):  # signs without a letter are no word
                    wrong += 1
                    if wrong <= 2:
                        print("   %s style %d %s: %s\n      xo %s\n      hb %s" % (name, style, language, ascii(word), got[:150], want[:150]))
            bad += wrong
            if wrong:
                print("   %s style %d: %d of %d words differ" % (name, style, wrong, len(words)))
print("   %d words against HarfBuzz %s: %d different" % (total, hb.version_string(), bad))
sys.exit(1 if bad else 0)

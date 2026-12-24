#!/usr/bin/env python3
"""Writes src/text/BidiData.inc: the tables of the Unicode bidirectional algorithm.

    tools/gen_bidi.py FOLDER      (with DerivedBidiClass.txt, BidiBrackets.txt and
                                   BidiMirroring.txt of one Unicode version)

https://www.unicode.org/Public/16.0.0/ucd/ (extracted/DerivedBidiClass.txt)
"""
import os, re, sys

folder = sys.argv[1]
NAMES = "L R AL EN AN ES ET CS NSM BN B S WS ON LRE LRO RLE RLO PDF LRI RLI FSI PDI".split()
LONG = {"Left_To_Right": "L", "Right_To_Left": "R", "Arabic_Letter": "AL", "European_Terminator": "ET"}


def rows(name):
    for line in open(os.path.join(folder, name)):
        line = line.split("#")[0].strip()
        if line:
            yield [f.strip() for f in line.split(";")]


def span(text):
    a, _, b = text.partition("..")
    return int(a, 16), int(b or a, 16)


text = open(os.path.join(folder, "DerivedBidiClass.txt")).read()
version = re.search(r"DerivedBidiClass-([\d.]+)\.txt", text)[1]
classes = ["L"] * 0x110000
for m in re.finditer(r"# @missing: ([0-9A-F.]+); (\w+)", text):
    a, b = span(m[1])
    classes[a:b + 1] = [LONG[m[2]]] * (b + 1 - a)
for r in rows("DerivedBidiClass.txt"):
    a, b = span(r[0])
    classes[a:b + 1] = [r[1]] * (b + 1 - a)

out = ["// Written by tools/gen_bidi.py from Unicode %s. Do not change by hand." % version, ""]


def table(head, values, per=12):
    out.append(head + " = {")
    for i in range(0, len(values), per):
        out.append("    " + ", ".join(values[i:i + per]) + ",")
    out.append("};")


table("constexpr uint8_t kAscii[128]", ["%d" % NAMES.index(classes[c]) for c in range(128)], 24)
runs, last = [], None
for cp in range(128, 0x110000):
    if classes[cp] != last:
        last = classes[cp]
        runs.append("0x%x" % (cp << 5 | NAMES.index(last)))
out.append("// Where a class starts: code point << 5 | class.")
table("constexpr uint32_t kRuns[%d]" % len(runs), runs)
brackets = sorted((int(r[0], 16), int(r[1], 16), r[2]) for r in rows("BidiBrackets.txt"))
opens = sorted(b[0] for b in brackets if b[2] == "o")
same = {0x2329: 0x3008}  # canonically equal
out.append("// The brackets: code point, pair << 1 | closes.")
pairs = []
for cp, other, kind in brackets:
    first = cp if kind == "o" else other
    pairs.append("{0x%x, %d}" % (cp, opens.index(same.get(first, first)) << 1 | (kind == "c")))
table("constexpr struct { uint16_t cp; uint8_t pair; } kBrackets[%d]" % len(pairs), pairs, 8)
mirror = sorted((int(r[0], 16), int(r[1], 16)) for r in rows("BidiMirroring.txt"))
assert all(m[0] < 0x10000 and m[1] < 0x10000 for m in mirror) and len(opens) < 128
table("constexpr uint16_t kMirror[%d][2]" % len(mirror), ["{0x%x, 0x%x}" % m for m in mirror], 8)
path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "src", "text", "BidiData.inc")
open(path, "w").write("\n".join(out) + "\n")
print("%d places where a class starts, %d brackets, %d mirrored characters" % (len(runs), len(pairs), len(mirror)))

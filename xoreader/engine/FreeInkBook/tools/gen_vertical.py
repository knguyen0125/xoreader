"""Writes include/text/VerticalRanges.inc: which characters stand up in a vertical line.

    gen_vertical.py VerticalOrientation.txt > include/text/VerticalRanges.inc

The file is from https://www.unicode.org/Public/17.0.0/ucd/VerticalOrientation.txt (UAX #50).
R (on its side) is not in the table. U and Tu stand up. Tr stands up when the font has a
form for it, else it lies on its side. Planes 1 to 3 are rules in text/Vertical.h.
"""
import sys

ranges = []
for line in open(sys.argv[1]):
    line = line.split("#")[0].strip()
    if not line:
        continue
    where, vo = (x.strip() for x in line.split(";"))
    first, last = (int(x, 16) for x in (where.split("..") * 2)[:2])
    kind = {"R": 0, "U": 1, "Tu": 1, "Tr": 2}[vo]
    if kind == 0 or first > 0xFFFF:
        continue
    ranges.append([first, last, kind])
ranges.sort()
out = []
for r in ranges:
    if out and out[-1][2] == r[2] and out[-1][1] + 1 == r[0]:
        out[-1][1] = r[1]
    else:
        out.append(r)
print("// Made by tools/gen_vertical.py from VerticalOrientation-17.0.0.txt. First, last, 1: stands up, 2: with a form of the font.")
for k in range(0, len(out), 6):
    print("".join(f"{{0x{a:04X}, 0x{b:04X}, {c}}}, " for a, b, c in out[k:k + 6]).rstrip())

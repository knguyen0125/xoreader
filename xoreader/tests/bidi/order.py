#!/usr/bin/env python3
"""The sequence of the letters on a line, compared with python-bidi (another program).

    out/font-venv/bin/python tests/bidi/order.py [--count N] [--seed N] [--bin DIR]

Random short lines of Hebrew, Arabic, Latin, numbers, signs and brackets, with
<span dir>, <bdi>, <bdo> and invisible direction signs. xo-check prints the
letters of each line from left to right.
"""
import argparse, os, random, subprocess, sys, tempfile, zipfile
from bidi import get_display

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
a = argparse.ArgumentParser()
a.add_argument("--count", type=int, default=3000)
a.add_argument("--seed", type=int, default=1)
a.add_argument("--bin", default=os.path.join(ROOT, "build/xo/bin"))
a.add_argument("--cpfont", default=os.path.join(ROOT, "out/indic-fonts/NotoSerifHebrew"))
o = a.parse_args()
R = random.Random(o.seed)
LRE, RLE, PDF, LRO, RLO, LRI, RLI, FSI, PDI, RLM = "\u202a\u202b\u202c\u202d\u202e\u2066\u2067\u2068\u2069\u200f"
CONTROLS = {ord(c): None for c in LRE + RLE + PDF + LRO + RLO + LRI + RLI + FSI + PDI + RLM}


def word():
    return R.choice([lambda: "".join(R.choices("אבגדהוזחטילמנסעפצקרשת", k=R.randint(1, 5))), lambda: "".join(R.choices("abcdeghk", k=R.randint(1, 5))),
                     lambda: str(R.randint(0, 9999)), lambda: R.choice(["12.5", "1,234", "10:30", "50%", "$5", "+3", "-7", "1/2", "א1", "b2", "3ג", "٣٤", "ثلج"]),
                     lambda: R.choice("()[]{}<>«»!?.,:;-/*&'\"")])()


def piece(depth=0):
    """The same text as XHTML and with the control characters of Unicode."""
    if depth < 4 and R.random() < 0.18:
        inner = line(depth + 1, R.randint(1, 3))
        d = R.choice(["rtl", "ltr"])
        return R.choice([
            lambda: ("<span dir='%s'>%s</span>" % (d, inner[0]), (RLI if d == "rtl" else LRI) + inner[1] + PDI),
            lambda: ("<b dir='auto'>%s</b>" % inner[0], FSI + inner[1] + PDI),
            lambda: ("<bdi>%s</bdi>" % inner[0], FSI + inner[1] + PDI),
            lambda: ("<bdo dir='%s'>%s</bdo>" % (d, inner[0]), (RLI + RLO if d == "rtl" else LRI + LRO) + inner[1] + PDF + PDI),
            lambda: ("<i style='direction: %s; unicode-bidi: isolate'>%s</i>" % (d, inner[0]), (RLI if d == "rtl" else LRI) + inner[1] + PDI),
            lambda: ("<i>%s</i>" % inner[0], inner[1]),
            lambda: (RLE + inner[0] + PDF, RLE + inner[1] + PDF),
        ])()
    w = word() + (RLM if R.random() < 0.03 else "")
    return w.replace("&", "&amp;").replace("<", "&lt;"), w


def line(depth, n):
    x = u = ""
    for k in range(n):
        gap = " " if k and R.random() < 0.7 else ""
        p = piece(depth)
        x, u = x + gap + p[0], u + gap + p[1]
    return x, u


MIRROR = str.maketrans(")]}>»", "([{<«")
cases = []
while len(cases) < o.count:
    x, u = line(0, R.randint(1, 7))
    d = R.choice(["rtl", "ltr", "auto"])
    # Known: Arabic letters leave three bits for the level, so more than three nested directions do not fit.
    if any("\u0600" <= c < "\u0700" for c in u) and sum(c in LRE + RLE + LRO + RLO + LRI + RLI + FSI for c in u) > 3:
        continue
    if len(u.translate(CONTROLS)) <= 34 and u.translate(CONTROLS).strip():
        cases.append((d, x, u))
with tempfile.TemporaryDirectory() as t:
    with zipfile.ZipFile(t + "/b.epub", "w") as z:
        z.writestr("META-INF/container.xml", '<container xmlns="urn:oasis:names:tc:opendocument:xmlns:container" version="1.0"><rootfiles><rootfile full-path="p.opf" media-type="application/oebps-package+xml"/></rootfiles></container>')
        z.writestr("p.opf", '<package xmlns="http://www.idpf.org/2007/opf" version="3.0"><metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:title>o</dc:title><dc:language>en</dc:language></metadata><manifest><item id="c" href="c.xhtml" media-type="application/xhtml+xml"/></manifest><spine><itemref idref="c"/></spine></package>')
        z.writestr("c.xhtml", '<html xmlns="http://www.w3.org/1999/xhtml"><head><title>o</title><style>p{text-indent:0}</style></head><body>%s</body></html>' %
                   "\n".join("<p dir='%s'>%s</p>" % c[:2] for c in cases))
    out = subprocess.run([o.bin + "/xo-check", "--cpfont", o.cpfont, "--size", "10", "--lines", "--png", "0", "--out", t + "/k", t + "/b.epub"], capture_output=True, stdin=subprocess.DEVNULL)
got = ["".join(chr(int(c, 16)) for c in l.split()[2:]) for l in out.stdout.decode().splitlines() if l.startswith("L ")]
bad = 0
if len(got) != len(cases):
    print("   %d lines for %d paragraphs: %s" % (len(got), len(cases), out.stderr.decode()[:300]))
    bad = 1
for (d, x, u), g in zip(cases, got):
    want = get_display(u, base_dir={"rtl": "R", "ltr": "L"}.get(d)).translate(CONTROLS)
    plain = lambda s: s.replace(" ", "").translate(MIRROR)  # python-bidi does not mirror
    if plain(want) != plain(g):
        bad += 1
        if bad <= 6:
            print("   %s: %s\n     xo   %s\n     want %s" % (d, ascii(x), ascii(g), ascii(want)))
print("   sequence of the letters: %d lines against python-bidi, %d different" % (len(cases), bad))
sys.exit(1 if bad else 0)

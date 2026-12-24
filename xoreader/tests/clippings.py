#!/usr/bin/env python3
"""A clipping has a new line for each paragraph and each <br>, and no other:
not at the end of a line or of a page. Needs build/xo/bin/xo-panel."""
import os, random, subprocess, sys, tempfile, zipfile

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
R = random.Random(5)
count = 0


def words(n):
    global count
    out = []
    for _ in range(n):
        count += 1
        out.append("w%dx" % count)
    return out


bodies, want = [], []
for chapter in range(4):
    html, lines = [], []
    for _ in range(60):
        kind = R.randrange(7)
        a, b = words(R.choice([1, 3, 12, 90])), words(R.choice([1, 9]))
        x, y = " ".join(a), " ".join(b)
        if kind == 0: html.append("<h2>%s</h2>" % x); lines += [x]
        elif kind == 1: html.append("<p>%s<br/>%s</p>" % (x, y)); lines += [x, y]
        elif kind == 2: html.append("<p>%s <i>%s</i></p>" % (x, y)); lines += [x + " " + y]
        elif kind == 3: html.append("<blockquote><p>%s</p><p>%s</p></blockquote>" % (x, y)); lines += [x, y]
        elif kind == 4: html.append("<p class='d'>%s</p>" % x); lines += [x]
        elif kind == 5: html.append("<p><span>%s</span><br/><span>%s</span></p>" % (x, y)); lines += [x, y]
        else: html.append("<div>%s</div>" % x); lines += [x]
    bodies.append(R.choice(["", "\n", "\n  "]).join(html))
    want.append(lines)
with tempfile.TemporaryDirectory() as d:
    with zipfile.ZipFile(d + "/b.epub", "w") as z:
        z.writestr("META-INF/container.xml", '<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles><rootfile full-path="p.opf" media-type="application/oebps-package+xml"/></rootfiles></container>')
        ids = range(len(bodies))
        z.writestr("p.opf", '<package xmlns="http://www.idpf.org/2007/opf" version="3.0"><metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:title>c</dc:title><dc:language>en</dc:language></metadata><manifest>%s</manifest><spine>%s</spine></package>' % (
            "".join('<item id="c%d" href="c%d.xhtml" media-type="application/xhtml+xml"/>' % (i, i) for i in ids), "".join('<itemref idref="c%d"/>' % i for i in ids)))
        for i in ids:
            z.writestr("c%d.xhtml" % i, "<html xmlns='http://www.w3.org/1999/xhtml'><head><title>t</title><style>body{text-align:justify} .d::first-letter{float:left;font-size:3em}</style></head><body>%s</body></html>" % bodies[i])
    out = subprocess.run([os.path.join(ROOT, "build/xo/bin/xo-panel"), "--cpfont", os.path.join(ROOT, "out/fonts/XO-Bitter"), "--clip", "--out", d + "/o", d + "/b.epub"], capture_output=True, text=True).stdout
got = [part.strip("\n").split("\n") for part in out.split("----\n")[:-1]]
bad = 0
for k, lines in enumerate(want):
    have = got[k] if k < len(got) else []
    if have != lines:
        bad += 1
        i = next((i for i, (a, b) in enumerate(zip(have, lines)) if a != b), min(len(have), len(lines)))
        print("   chapter %d, line %d of %d (%d): %r, not %r" % (k, i, len(lines), len(have), have[i:i + 1], lines[i:i + 1]))
print("   clippings: %d lines, %d chapters wrong" % (sum(map(len, want)), bad))
sys.exit(1 if bad else 0)

#!/usr/bin/env python3
"""The same pages with a TTF font as with the .cpfont family made from it?

  tests/ttf/parity.py [--pt N] [--max-pages N] CPFONT_FOLDER TTF_FOLDER BOOK...

Compares where each page starts and ends, the place of each word on its page, and
the ink of the pictures. Different line ends or pages are faults. The ink can be
different (another program draws the letters): the script prints how much.
"""
import argparse, glob, os, re, subprocess, sys, tempfile, zipfile
from concurrent.futures import ThreadPoolExecutor

from PIL import Image

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../..")
a = argparse.ArgumentParser()
a.add_argument("cpfont"), a.add_argument("ttf"), a.add_argument("books", nargs="+")
a.add_argument("--pt", type=int, default=14)
a.add_argument("--limit", type=int, default=4, help="chapters")
a.add_argument("--bin", default=os.path.join(ROOT, "build/xo/bin"))
a.add_argument("--plain", action="store_true", help="the book without headings and font sizes: the two families can have other files for these")
o = a.parse_args()


def plain(book, to):
    with zipfile.ZipFile(book) as z, zipfile.ZipFile(to, "w") as out:
        for i in z.infolist():
            data = z.read(i)
            if re.search(r"\.(x?html?|css)$", i.filename):
                data = re.sub(rb"font(-size)?\s*:[^;}\"']*", b"color:black", data)
                data = re.sub(rb"<(/?)(h[1-6]|small|big|sup|sub|dt)\b", rb"<\1div", data)
            out.writestr(i.filename, data)
    return to


def words(fonts, book, d):
    p = subprocess.run([o.bin + "/xo-panel", "--boxes", "--limit", str(o.limit), "--size", str(o.pt), "--cpfont", fonts, "--out", d, book], capture_output=True, text=True, errors="replace")
    return p.stdout.split("\n"), p.stderr[-300:]


def ink(fonts, book, d):
    """The pictures of the first pages: for each part of 8 x 8 pixels, how many are black."""
    subprocess.run([o.bin + "/xo-render", "--crosspoint", "--size", str(o.pt), "--pages", "2", "--cpfont", fonts, "--out", d, "--cache", d + "-cache", book], capture_output=True)
    pages = {}
    for f in sorted(glob.glob(d + "/**/*.png", recursive=True))[:8]:
        with Image.open(f) as im:
            im = im.convert("L").point(lambda v: 0 if v > 127 else 255)
            pages[os.path.basename(f)] = im.resize((im.width // 8, im.height // 8), Image.BOX).tobytes()
    return pages


def ink_apart(a, b):
    """0: the same pictures, 1: nothing in common."""
    apart = all_ = 0
    for name in set(a) | set(b):
        x, y = a.get(name, []), b.get(name, [])
        apart += sum(abs(p - q) for p, q in zip(x, y)) if len(x) == len(y) else 10**9
        all_ += sum(x) + sum(y)
    return apart / all_ if all_ else 1


bad = 0
for book in o.books:
    with tempfile.TemporaryDirectory() as d, ThreadPoolExecutor(2) as pool:
        name = os.path.basename(book)
        if o.plain: book = plain(book, d + "/plain.epub")
        (x, xe), (y, ye) = pool.map(lambda k: words(k[0], book, d + k[1]), [(o.cpfont, "/c"), (o.ttf, "/t")])
        apart = ink_apart(*pool.map(lambda k: ink(k[0], book, d + k[1]), [(o.cpfont, "/ci"), (o.ttf, "/ti")]))
    same = sum(p == q for p, q in zip(x, y))
    first = next((k for k, (p, q) in enumerate(zip(x, y)) if p != q), None)
    far = [max(abs(int(p) - int(q)) for p, q in zip(m.split()[1:], n.split()[1:])) for m, n in zip(x, y) if m[:2] == n[:2] == "B "] if len(x) == len(y) else []
    near = [m[:1] == n[:1] == "B" or m == n for m, n in zip(x, y)]
    ok = len(x) == len(y) and all(near) and max(far, default=99) <= 1 and len(x) > 2
    if ok and apart > 0.25:
        ok = False
        print("   the pictures are not the same")
    bad += not ok
    if not ok and len(x) == len(y): first = next((k for k, (m, n) in enumerate(zip(x, y)) if m != n and (m[:1] != "B" or max(abs(int(p) - int(q)) for p, q in zip(m.split()[1:], n.split()[1:])) > 1)), None)
    print("   %-10s %s: %d lines of output, %d the same%s" % (name[:20], os.path.basename(o.ttf.rstrip("/")), len(x), same, ", at most %d px beside, ink %.0f %% apart" % (max(far), 100 * apart) if ok else "  DIFFERENT"))
    if not ok:
        k = first if first is not None else min(len(x), len(y)) - 1
        print("      cpfont: %s\n      ttf:    %s\n      %s %s" % (ascii(x[k])[:150], ascii(y[k] if k < len(y) else "")[:150], xe.strip()[-150:], ye.strip()[-150:]))
sys.exit(1 if bad else 0)

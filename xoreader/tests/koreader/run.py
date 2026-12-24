#!/usr/bin/env python3
"""Compares chapter openings with KOReader, the reference for a page (GOALS.md).

    tests/koreader/run.py [--size PT] [--pages N] [--out DIR] [--jobs N] BOOK.epub|FOLDER...

Needs KOReader for macOS in out/koreader/KOReader.app (nightly release "ota" of
github.com/koreader/koreader, koreader-macos-*-arm64*.7z) and the Bitter files
of the font builder in out/koreader/fonts. Both programs draw with Bitter in the
same size, margins and line height. A page is a list of lines (their ink: top,
left, right). The score of a page: how far its first lines are apart, before the
line breaks differ. Writes OUT/report.txt (worst first), OUT/report.json and a
picture of each pair (left KOReader, right XOReader). It has names and text of
books: not for git.
"""
import argparse, json, os, re, shutil, struct, subprocess, sys, tempfile, zlib
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
KO = os.path.join(ROOT, "out", "koreader")
a = argparse.ArgumentParser()
a.add_argument("books", nargs="+")
a.add_argument("--size", type=float, default=14)
a.add_argument("--pages", type=int, default=1)
a.add_argument("--jobs", type=int, default=6)
a.add_argument("--out", default=os.path.join(KO, "compare"))
a.add_argument("--fonts", default=os.path.join(KO, "fonts"), help="TTF files of another font; its name in XO_FACE")
a.add_argument("--cpfont", default=os.path.join(ROOT, "out", "x4-fonts", "XO-Bitter-CJK"))
o = a.parse_args()
px = int(o.size * 150 / 72 + 0.5)
books = []
for b in o.books:
    books += [os.path.join(d, f) for d, _, fs in os.walk(b) for f in fs if f.endswith(".epub")] if os.path.isdir(b) else [b]
os.makedirs(o.out, exist_ok=True)


def read_png(path):
    """A gray PNG as rows of bytes (0 black, 255 white)."""
    data = open(path, "rb").read()
    at, idat, plte = 8, b"", None
    while at < len(data):
        n, kind = struct.unpack(">I4s", data[at:at + 8])
        body = data[at + 8:at + 8 + n]
        if kind == b"IHDR":
            w, h, depth, color = struct.unpack(">IIBB", body[:10])
        elif kind == b"IDAT":
            idat += body
        at += 12 + n
    assert color == 0, (path, color)
    raw, stride, rows, before = zlib.decompress(idat), (w * depth + 7) // 8, [], None
    for y in range(h):
        f, row = raw[y * (stride + 1)], bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        up = before or bytes(stride)
        step = max(1, depth // 8)
        if f:
            for x in range(stride):
                l, u, c = row[x - step] if x >= step else 0, up[x], up[x - step] if x >= step else 0
                if f == 1: p = l
                elif f == 2: p = u
                elif f == 3: p = (l + u) // 2
                else:
                    q = l + u - c
                    pa, pb, pc = abs(q - l), abs(q - u), abs(q - c)
                    p = l if pa <= pb and pa <= pc else u if pb <= pc else c
                row[x] = (row[x] + p) & 255
        before = bytes(row)
        if depth == 8:
            rows.append(before)
        else:
            m, k = (1 << depth) - 1, 8 // depth
            rows.append(bytes(((v >> (8 - depth * (i + 1))) & m) * 255 // m for v in before for i in range(k))[:w])
    return rows


def lines_of(rows):
    """The lines of a page: (top, bottom, left, right) of their ink. Marks above a line belong to it."""
    out, start = [], None
    ink = [[x for x, v in enumerate(r) if v < 128] if min(r) < 128 else [] for r in rows]
    for y in range(len(rows) + 1):
        on = y < len(rows) and bool(ink[y])
        if on and start is None:
            start = y
        elif not on and start is not None:
            cols = [c for k in range(start, y) for c in ink[k][:1] + ink[k][-1:]]
            out.append([start, y, min(cols), max(cols)])
            start = None
    joined = []
    for l in out:
        if joined and l[0] - joined[-1][1] <= 3 and min(l[1] - l[0], joined[-1][1] - joined[-1][0]) < px * 0.35:
            j = joined[-1]
            joined[-1] = [j[0], l[1], min(j[2], l[2]), max(j[3], l[3])]
        else:
            joined.append(l)
    return joined


def score(ko, xo):
    """(points, what): the first difference of the lines that a reader sees."""
    if not ko or not xo:
        return (0, "") if not ko and not xo else (300, "one page is empty")
    n, shift = min(len(ko), len(xo), 10), 0
    for i in range(n):
        k, x = ko[i], xo[i]
        base = (x[1] - k[1]) - shift  # against the lines before
        if abs(base) > px * 0.4:
            return abs(base) + 20 * max(0, 6 - i), "line %d is %+d px (%.1f lines) lower" % (i + 1, base, base / (px * 1.2))
        shift += base
        left, right = x[2] - k[2], x[3] - k[3]
        if abs((left + right) / 2) > px * 0.4 and abs(left) > px * 0.4:
            return abs(left) + 20 * max(0, 6 - i), "line %d starts %+d px to the right" % (i + 1, left)
        if abs(right) > px * 0.8:
            return (0, "line breaks differ from line %d on" % (i + 1)) if i > 0 or k[3] > 300 else (abs(right), "line 1 has another width (%+d px)" % right)
    return 0, ""


def one(book):
    name = re.sub(r"[^\w-]+", "-", os.path.splitext(os.path.basename(book))[0])[:60]
    d, found = tempfile.mkdtemp(prefix="ko"), []
    try:
        os.makedirs(d + "/ko")
        shutil.copy(book, d + "/b.epub")
        env = dict(os.environ, KO_HOME=os.path.join(KO, "home"))
        ko = subprocess.run(["./luajit", os.path.join(ROOT, "tests/koreader/render.lua"), d + "/b.epub", d + "/ko", str(px), "100", "24,20,24,20",
                             os.path.abspath(o.fonts), str(o.pages)], cwd=os.path.join(KO, "KOReader.app/Contents/koreader"), env=env, capture_output=True, timeout=300)
        chapters = {int(m[1]): int(m[3]) for m in re.finditer(r"^C (\d+) (\d+) (\d+)$", ko.stdout.decode("utf8", "replace"), re.M)}
        xo = subprocess.run([os.path.join(ROOT, os.environ.get("XO_BIN", "build/xo/bin") + "/xo-render"), "--cpfont", o.cpfont, "--size", str(int(o.size)), "--pages", str(o.pages), "--out", d + "/xo", "--cache", d + "/c",
                             d + "/b.epub"], capture_output=True, timeout=300)
        for c in sorted(chapters):
            for p in range(o.pages):
                pair = [d + "/ko/ch%03d_p%03d.png" % (c, p), d + "/xo/b/ch%03d_p%03d.png" % (c, p)]
                if not all(map(os.path.exists, pair)):
                    if os.path.exists(pair[0]) != os.path.exists(pair[1]):
                        found.append((0, name, c, p, "only one has this page", None))
                    continue
                points, what = score(*(lines_of(read_png(f)) for f in pair))
                shot = os.path.join(o.out, "%s_ch%03d_p%d.png" % (name, c, p))
                if points > 0:
                    subprocess.run(["magick", *pair, "-bordercolor", "gray", "-border", "2", "+append", shot], stdin=subprocess.DEVNULL)
                found.append((round(points), name, c, p, what, shot if points > 0 else None))
        if not chapters:
            found.append((999, name, 0, 0, "KOReader does not open it: " + ko.stderr.decode("utf8", "replace")[-100:], None))
    except subprocess.TimeoutExpired:
        found.append((999, name, 0, 0, "too slow", None))
    finally:
        shutil.rmtree(d, ignore_errors=True)
    return found


with ThreadPoolExecutor(o.jobs) as ex:
    every = [x for r in ex.map(one, books) for x in r]
every.sort(key=lambda x: (-x[0], x[1], x[2]))
same = sum(x[4] == "" for x in every)
breaks = sum(x[4].startswith("line breaks") for x in every)
head = "%d books, %d pages: %d the same, %d with the same places but other line breaks, %d different" % (len(books), len(every), same, breaks, sum(x[0] > 0 for x in every))
with open(os.path.join(o.out, "report.txt"), "w") as f:
    f.write(head + "\n" + "\n".join("%4d %s ch %d p %d: %s" % x[:5] for x in every if x[4]) + "\n")
json.dump(every, open(os.path.join(o.out, "report.json"), "w"))
print(head)
for x in every[:25]:
    if x[0] > 0:
        print("%4d %-32s ch %d p %d: %s" % (x[0], x[1][:32], *x[2:5]))

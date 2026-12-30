#!/usr/bin/env python3
# How even are the distances between the letters of a word? A letter can stand only on
# a whole pixel. This finds each letter of the common words on the page, compares it
# with its place without pixels, and looks at the error from one letter to the next.
#
#   distances.py XO_RENDER DUMP WORK FOLDER REGULAR.ttf ITALIC.ttf [PT...]   default: 12 14 17
#
# The two files are the fonts with the weight that WEIGHT names. LIMIT: the part of the
# distances that can be wrong by more than 0.6 px (0.02).
import html, os, re, statistics, subprocess, sys, zipfile
import freetype as ft
import uharfbuzz as hb
from PIL import Image

render, dump, work, folder, regular, italic, *pts = sys.argv[1:]
here = os.path.dirname(os.path.abspath(__file__))
SINGLE = [w for w in re.search(r'WORDS = """(.*?)"""', open(here + "/words.py").read(), re.S)[1].split() if len(w) > 2 and "f" not in w]
WORDS = [a + " " + b for a, b in zip(SINGLE, SINGLE[1:])]  # two on a line: the space counts too
os.makedirs(work, exist_ok=True)
env = {**os.environ, "XO_TTF_WEIGHT": os.environ.get("WEIGHT", "400"), "XO_TTF_BOLD": "700"}
book = work + "/distances.epub"
with zipfile.ZipFile(book, "w") as z:
    z.writestr("META-INF/container.xml", '<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles><rootfile full-path="p.opf" media-type="application/oebps-package+xml"/></rootfiles></container>')
    z.writestr("p.opf", '<package xmlns="http://www.idpf.org/2007/opf" version="3.0"><metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:title>w</dc:title><dc:language>en</dc:language></metadata><manifest><item id="a" href="a.xhtml" media-type="application/xhtml+xml"/><item id="b" href="b.xhtml" media-type="application/xhtml+xml"/></manifest><spine><itemref idref="a"/><itemref idref="b"/></spine></package>')
    for n, a, b in (("a", "", ""), ("b", "<i>", "</i>")):
        z.writestr(n + ".xhtml", '<html xmlns="http://www.w3.org/1999/xhtml"><head><title>t</title><style>p{margin:0 0 1em 0;text-indent:0;text-align:left}</style></head><body>'
                   + "".join(f"<p>{a}{html.escape(w)}{b}</p>" for w in WORDS) + "</body></html>")
# A page stores the start of a word as a whole pixel, so the renderer does not know up to
# half a pixel of a space. Without the places of WordPlaces.h: up to 29 %.
SPACES = 0.2
bad = 0
for pt in map(int, pts or ("12", "14", "17")):
    out = f"{work}/d{pt}"
    subprocess.run([render, "--size", str(pt), "--no-hyphenate", "--cpfont", folder, "--out", out, "--cache", out + "-cache", book], capture_output=True, env=env)
    lines = []
    for name in sorted(os.path.join(r, n) for r, _, fs in os.walk(out) for n in fs if n.endswith(".png")):
        im = Image.open(name).convert("L")
        w, h = im.size
        ink = im.point(lambda v: 255 if v < 128 else 0)
        start = last = None
        for y in range(h + 40):
            if y < h and ink.crop((0, y, w, y + 1)).getbbox() is not None:
                start = y if start is None else start
                last = y
            elif start is not None and y - last > pt * 0.8:
                lines.append(ink.crop((0, start, w, last + 1)))
                start = None
    if len(lines) != 2 * len(WORDS):
        print(f"     {pt} pt: {len(lines)} words on the pages, not {2 * len(WORDS)}")
        bad += 1
        continue
    for s, file in enumerate((regular, italic)):
        pictures = {}
        for line in subprocess.run([dump, folder, work + "/cache", "pictures", str(2 * s)], capture_output=True, text=True, env=env).stdout.splitlines():
            _, size, cp, w, h, x, y, levels = line.split()
            if int(size) == pt:
                w, x = int(w), int(x)
                rows = [levels[k:k + w] for k in range(0, len(levels), w)]
                ink_of = lambda v: (0, 0.27, 0.5, 1)[int(v)]  # about the ink of a gray step
                total = sum(map(ink_of, levels))
                black = {(cx, int(y) + cy) for cy, row in enumerate(rows) for cx, v in enumerate(row) if v >= "2"}
                pictures[chr(int(cp))] = (x, sum((cx + 0.5) * ink_of(v) for row in rows for cx, v in enumerate(row)) / total, black)
        face = ft.Face(file)
        face.set_char_size(pt * 64, 0, 150, 150)
        middle = {}
        for c in set("".join(SINGLE)):
            face.load_char(c, ft.FT_LOAD_NO_HINTING | ft.FT_LOAD_RENDER)
            b = face.glyph.bitmap
            v = [(cx + 0.5, b.buffer[cy * b.pitch + cx]) for cy in range(b.rows) for cx in range(b.width)]
            middle[c] = face.glyph.bitmap_left + sum(a * q for a, q in v) / sum(q for _, q in v)
        shaped = hb.Font(hb.Face(hb.Blob.from_file_path(file)))
        unit = pt * 150 / 72 / shaped.face.upem
        errors, spaces = [], []
        for k, word in enumerate(WORDS):
            im = lines[s * len(WORDS) + k]
            box, px = im.getbbox(), im.load()
            ink = {(x - box[0], y) for y in range(im.height) for x in range(box[0], box[2]) if px[x, y]}
            top = min(y for c in word if c != " " for _, y in pictures[c][2])
            buffer = hb.Buffer()
            buffer.add_str(word)
            buffer.guess_segment_properties()
            hb.shape(shaped, buffer)
            if len(buffer.glyph_infos) != len(word):
                continue  # a ligature
            at, first, found = 0, None, []
            for c, pos in zip(word, buffer.glyph_positions):
                if c == " ":
                    at += pos.x_advance
                    gap = len(found)
                    continue
                x, center, black = pictures[c]
                if first is None:
                    first = min(cx for cx, _ in black)  # the first letter starts the picture of the word
                    place = -first
                else:
                    want = found[0][0] - pictures[word[0]][0] + x + at * unit
                    # All black pixels of the letter are there, and nothing between its lines.
                    place = max(range(round(want) - 2, round(want) + 3), key=lambda p: (sum((cx + p, cy - top) in ink for cx, cy in black), -abs(p - want)))
                found.append((place, place + center - (at * unit + middle[c])))
                at += pos.x_advance
            steps = [b[1] - a[1] for a, b in zip(found, found[1:])]
            spaces.append(steps.pop(gap - 1))
            errors += steps
        far, wide = (sum(abs(e) > 0.6 for e in v) / len(v) for v in (errors, spaces))
        print(f"   distances: {('regular', 'italic')[s]}, {pt} pt: {len(errors)} pairs, wrong by {statistics.mean(map(abs, errors)):.2f} px on average, {100 * far:.1f} % by more than 0.6 px; "
              f"spaces: {statistics.mean(map(abs, spaces)):.2f} px, {100 * wide:.1f} %")
        if far > float(os.environ.get("LIMIT", "0.02")) or wide > SPACES:
            print(f"     FAILED: more than {100 * float(os.environ.get('LIMIT', '0.02')):.0f} % of the pairs, or {100 * SPACES:.0f} % of the spaces")
            bad += 1
sys.exit(1 if bad else 0)

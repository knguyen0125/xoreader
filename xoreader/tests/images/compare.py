#!/usr/bin/env python3
"""Compares what a decoded picture shows with Pillow.

    out/font-venv/bin/python tests/images/compare.py [--books LIST] [--jobs N]

Without --books: pictures that this test makes, in all kinds of files, also damaged
ones. --books: a file with paths of EPUB files, separated by zero bytes; then each
picture of the books. The size on the page is as in a book at 14 pt. The difference
is the root of the mean square, in steps of gray (0 to 255), after both are blurred a
little: the two programs do not scale in the same way.
"""
import argparse, io, os, random, subprocess, sys, tempfile, zipfile
from concurrent.futures import ThreadPoolExecutor
from PIL import Image, ImageChops, ImageDraw, ImageFile, ImageFilter, ImageStat

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
a = argparse.ArgumentParser()
a.add_argument("--books")
a.add_argument("--jobs", type=int, default=3)
a.add_argument("--limit", type=float, default=10)
a.add_argument("--keep", default=os.path.join(ROOT, "out", "images-wrong"))
a.add_argument("--bin", default=os.path.join(ROOT, "build", "xo", "bin", "image-decode"))
o = a.parse_args()
Image.MAX_IMAGE_PIXELS = None
ImageFile.LOAD_TRUNCATED_IMAGES = True


def shown(w, h):
    """As the layout places it: CSS pixels grow with the text, but not over the column."""
    W, H = w * 29 // 16, h * 29 // 16
    if W > 432:
        W, H = 432, max(1, H * 432 // W)
    if H > 730:
        W, H = max(1, W * 730 // H), 730
    return max(1, W), max(1, H)


def gray(im):
    """What the paper shows: brightness, and white behind transparent parts."""
    if im.mode in ("RGBA", "LA", "PA") or "transparency" in im.info:
        im = im.convert("RGBA")
        paper = Image.new("RGBA", im.size, "white")
        paper.alpha_composite(im)
        im = paper
    if im.mode.startswith("I"):  # 16 bits
        im = im.convert("I").point(lambda v: v / 256).convert("L")
    return im.convert("RGB").convert("L")


def compare(items, folder):
    """items: (name, file bytes, reference image or None). Gives (name, difference, status, memory)."""
    lines, wanted = [], []
    for k, (name, data, ref) in enumerate(items):
        path = os.path.join(folder, "%d.pic" % k)
        open(path, "wb").write(data)
        try:
            im = ref if ref is not None else Image.open(io.BytesIO(data))
            size = shown(*im.size)
            im = gray(im)
        except Exception as e:
            wanted.append((name, None, (100, 100), str(e)))
            lines.append("%s\t100 100 %s.out" % (path, path))
            continue
        wanted.append((name, im, size, ""))
        lines.append("%s\t%d %d %s.out" % (path, *size, path))
    p = subprocess.run([o.bin, "48000"], input="\n".join(lines).encode() + b"\n", capture_output=True)
    got = p.stdout.decode().splitlines()
    if len(got) != len(lines):
        return [("%s: the program stopped: %s" % (items[len(got)][0], p.stderr.decode()[-300:]), 999, "crash", 0)]
    out = []
    for k, ((name, im, size, why), line) in enumerate(zip(wanted, got)):
        status, rows, memory = line.split()
        path = os.path.join(folder, "%d.pic" % k)
        d = -1
        if im is not None and int(rows) == size[1]:
            mine = Image.frombytes("L", size, open(path + ".out", "rb").read())
            soft = ImageFilter.GaussianBlur(1.5)
            d = ImageStat.Stat(ImageChops.difference(mine.filter(soft), im.resize(size, Image.BOX if size[0] <= im.width else Image.BILINEAR).filter(soft))).rms[0]
            if d > (30 if o.books else o.limit * 1.5) and not name.startswith("damaged"):
                os.makedirs(o.keep, exist_ok=True)
                both = Image.new("L", (size[0] * 2 + 8, size[1]), 128)
                both.paste(mine, (0, 0)), both.paste(im.resize(size), (size[0] + 8, 0))
                both.save(os.path.join(o.keep, "".join(c if c.isalnum() else "_" for c in name)[-70:] + ".png"))
        out.append((name, d, status + ("" if im is not None else " (Pillow: %s)" % why[:40]), int(memory)))
        for f in (path, path + ".out"):
            if os.path.exists(f):
                os.remove(f)
    return out


def scene(R, w, h):
    im = Image.new("RGB", (w, h), "white")
    d = ImageDraw.Draw(im)
    for x in range(w):
        d.line([(x, 0), (x, h // 3)], fill=(x * 255 // w, 255 - x * 255 // w, 128))
    for _ in range(14):
        x, y = R.randrange(w), R.randrange(h)
        d.ellipse([x, y, x + w // 5, y + h // 6], fill=tuple(R.randrange(256) for _ in range(3)), outline="black")
    for y in range(h // 2, h, 14):
        d.text((4, y), "The rain moved over the roof 0123456789 " * 3, fill="black")
    return im


def made():
    R = random.Random(7)
    items = []

    def add(name, im, ref=None, **kw):
        b = io.BytesIO()
        im.save(b, **kw)
        items.append((name, b.getvalue(), ref))
        return b.getvalue()

    sizes = [(1, 1), (7, 9), (8, 8), (17, 16), (60, 200), (333, 257), (640, 480), (900, 700), (1201, 333), (1800, 1300), (3001, 200)]
    for w, h in sizes:
        im = scene(R, w, h) if w > 8 and h > 8 else Image.new("RGB", (w, h), (90, 120, 40))
        for progressive in (False, True):
            for sub in (0, 1, 2):
                add("jpeg %dx%d %s sub %d" % (w, h, "progressive" if progressive else "baseline", sub), im, format="JPEG", quality=R.choice([30, 75, 95]), progressive=progressive, subsampling=sub,
                    optimize=R.random() < 0.5)
            add("jpeg %dx%d gray %s" % (w, h, progressive), im.convert("L"), format="JPEG", quality=80, progressive=progressive)
            add("jpeg %dx%d cmyk %s" % (w, h, progressive), im.convert("CMYK"), format="JPEG", quality=85, progressive=progressive)
            add("jpeg %dx%d restart %s" % (w, h, progressive), im, format="JPEG", quality=80, progressive=progressive, restart_marker_blocks=R.choice([1, 5, 40]))
            add("jpeg %dx%d rgb %s" % (w, h, progressive), im, format="JPEG", quality=85, progressive=progressive, keep_rgb=True)
        with tempfile.TemporaryDirectory() as t:
            im.save(t + "/a.png")
            for kind, args in (("png", []), ("gif", []), ("png gray 16 bits", ["-colorspace", "Gray", "-depth", "16"]), ("png palette", ["-colors", "16"])):
                e = kind.split()[0]
                for lace in ("none", "PNG" if e == "png" else "GIF"):
                    if subprocess.run(["magick", t + "/a.png", *args, "-interlace", lace, t + "/b." + e], capture_output=True).returncode == 0:
                        items.append(("%s %dx%d interlace %s" % (kind, w, h, lace), open(t + "/b." + e, "rb").read(), None))
    good = [i for i in items if len(i[1]) > 2000]
    broken = []
    for k in range(400):  # they must end, without a crash; what they show does not matter
        name, data, _ = R.choice(good)
        d = bytearray(data)
        if k % 3 == 0:
            d = d[:R.randrange(20, len(d))]
        else:
            for _ in range(R.choice([1, 3, 30])):
                d[R.randrange(2 if k % 3 == 1 else 600, min(700, len(d)) if k % 3 == 1 else len(d))] = R.randrange(256)
        broken.append(("damaged %d %s" % (k, name), bytes(d), Image.new("L", (300, 200))))
    return items, broken


def of_book(path):
    out = []
    try:
        z = zipfile.ZipFile(path)
    except Exception:
        return out
    with tempfile.TemporaryDirectory() as t:
        names = [n for n in z.namelist() if n.lower().endswith((".jpg", ".jpeg", ".png", ".gif"))]
        for k in range(0, len(names), 40):
            out += compare([(os.path.basename(path)[:40] + " " + n, z.read(n), None) for n in names[k:k + 40]], t)
    return out


if o.books:
    books = [b for b in open(o.books, "rb").read().decode().split("\0") if b.endswith(".epub")]
    with ThreadPoolExecutor(o.jobs) as ex:
        results = [r for part in ex.map(of_book, books) for r in part]
    broken = []
else:
    items, damaged = made()
    with tempfile.TemporaryDirectory() as t:
        results = compare(items, t)
        broken = compare(damaged, t)


def limit(r):  # less detail on purpose: see RowBand and JpegScans in the engine
    if o.books:  # thin black lines: the sharpness differs more
        return 30
    return o.limit * 1.5 if "interlace PNG" in r[0] or "interlace GIF" in r[0] or "cmyk True" in r[0] else o.limit


wrong = sorted((r for r in results if r[1] > limit(r) or (r[1] < 0 and "Pillow" not in r[2])), key=lambda r: -r[1])
for r in wrong[:20]:
    print("   %s: difference %.1f, %s, %d B" % r)
crashes = [r for r in broken if r[2] == "crash"]
for r in crashes:
    print("   " + r[0])
known = [r[1] for r in results if r[1] >= 0]
print("   %d pictures against Pillow: %d wrong, mean difference %.1f, at most %d B of memory%s" % (
    len(results), len(wrong), sum(known) / max(1, len(known)), max([r[3] for r in results] + [0]), "" if o.books else "; %d damaged ones: %d crashes" % (len(broken), len(crashes))))
sys.exit(1 if wrong or crashes else 0)

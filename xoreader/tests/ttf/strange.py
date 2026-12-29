#!/usr/bin/env python3
"""Damaged TTF and OTF fonts, and damaged files of the engine (index, images).

  tests/ttf/strange.py --first N --count N FONT_FOLDER...   build first: BUILD_NAME=asan (test.sh)

Each round copies a family, damages one of its fonts or one of the files that
the engine made from it, and draws a book with the memory checker. A fault: a
crash, a memory error, more than 60 s of processor time. (The index has a check
sum for its first sector only: it has up to 2 MB, and each opening of a book reads it.)
"""
import argparse, glob, hashlib, os, random, re, shutil, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../..")
a = argparse.ArgumentParser()
a.add_argument("folders", nargs="+")
a.add_argument("--first", type=int, default=1)
a.add_argument("--count", type=int, default=60)
a.add_argument("--jobs", type=int, default=6)
a.add_argument("--bin", default=os.path.join(ROOT, "build/asan/bin"))
a.add_argument("--book", default=os.path.join(ROOT, "build/se-probe.epub"))
o = a.parse_args()


def draw(fonts, cache, out, size):
    shutil.rmtree(out, ignore_errors=True)
    p = subprocess.run(["sh", "-c", 'ulimit -t 60; exec "$0" "$@"', os.path.join(o.bin, "xo-render"), "--size", str(size), "--cpfont", fonts,
                        "--out", out, "--cache", cache, o.book], capture_output=True, stdin=subprocess.DEVNULL, timeout=900,
                       env={**os.environ, "XO_TTF_SMALL": "1"})
    err = p.stderr.decode("utf8", "replace")
    m = re.search(r"(ERROR: AddressSanitizer: \S+|[\w.]+:\d+:\d+: runtime error: .*)", err)
    if m or p.returncode < 0:
        at = re.search(r"#\d+ \S+ in (?!__|abort|raise|operator|std::)(\S+)[^\n]*?([\w.]+:\d+)", err)
        return "crash: %s %s" % (m[1] if m else -p.returncode, at[0] if at else ""), None
    pages = sorted(glob.glob(out + "/**/*.png", recursive=True))
    return None, [hashlib.sha256(open(f, "rb").read()).hexdigest() for f in pages]


def damage(path, r):
    data = bytearray(open(path, "rb").read())
    kind = r.choice(["bytes", "bytes", "tables", "cut", "zero", "numbers"])
    if not data: return kind
    if kind == "cut": data = data[:r.randrange(len(data))]
    elif kind == "zero":
        at = r.randrange(len(data)); data[at:at + r.choice([4, 64, 512, 4096])] = b"\0" * min(4096, len(data) - at)
    elif kind == "tables":  # the list of tables, or the first bytes of a table
        for _ in range(r.randint(1, 6)): data[r.randrange(min(len(data), 12 + 16 * 20))] = r.randrange(256)
    elif kind == "numbers":  # small numbers become the largest ones
        for _ in range(r.randint(1, 30)):
            at = r.randrange(max(1, len(data) - 2)); data[at:at + 2] = r.choice([b"\xff\xff", b"\x7f\xff", b"\x80\x00", b"\0\0"])
    else:
        for _ in range(r.choice([1, 5, 50, 1000])): data[r.randrange(len(data))] = r.randrange(256)
    open(path, "wb").write(data)
    return kind


def round_(n):
    r = random.Random(n)
    source = r.choice(o.folders); size = r.choice([8, 12, 14, 20, 24])
    with tempfile.TemporaryDirectory() as d:
        fonts = d + "/fonts"; shutil.copytree(source, fonts)
        what = r.choice(["font", "font", "font", "index", "images"])
        name = "%d %s %d pt %s" % (n, os.path.basename(source), size, what)
        if what == "font":
            f = r.choice(sorted(glob.glob(fonts + "/*"))); kind = damage(f, r)
            fault, _ = draw(fonts, d + "/cache", d + "/out", size)
            return fault and "%s %s %s: %s" % (name, os.path.basename(f), kind, fault)
        fault, good = draw(fonts, d + "/cache", d + "/out", size)
        if fault: return "%s: %s" % (name, fault)
        files = sorted(glob.glob(d + "/cache/ttf/*")); f = d + "/cache/ttf/index.bin" if what == "index" else r.choice([x for x in files if "index" not in x] or files)
        kind = damage(f, r)
        for x in glob.glob(d + "/cache/*"):  # the page files go, the font files stay
            if not x.endswith("/ttf"): shutil.rmtree(x, ignore_errors=True)
        fault, again = draw(fonts, d + "/cache", d + "/out", size)
        if fault: return "%s %s %s: %s" % (name, os.path.basename(f), kind, fault)
        return None


bad = 0
with ThreadPoolExecutor(o.jobs) as pool:
    for fault in pool.map(round_, range(o.first, o.first + o.count)):
        if fault: bad += 1; print("  ", fault)
print("   damaged fonts: %d rounds, %d faults" % (o.count, bad))
sys.exit(bad > 0)

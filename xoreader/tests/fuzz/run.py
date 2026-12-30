#!/usr/bin/env python3
"""Stress test with books that nobody expects (tests/fuzz/make.py).

    tests/fuzz/run.py [--first N] [--count N] [--jobs N] [--keep DIR] [--bin DIR]

The programs are the ones with the memory checker (build/asan). Each book is
laid out at a random text size, and prepared with random stops in the memory
that the X4 lends. Faults: a crash, a memory error, more than 60 s of processor time, and
for books without damage: a book or a chapter that does not open, other pages
with stops than without, and words that are on no page. One book: --first N --count 1.
"""
import argparse, collections, os, random, re, shutil, subprocess, sys, tempfile, time, zipfile
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
a = argparse.ArgumentParser()
a.add_argument("--first", type=int, default=1)
a.add_argument("--count", type=int, default=200)
a.add_argument("--jobs", type=int, default=7)
a.add_argument("--keep", default=os.path.join(ROOT, "out", "fuzz"))
a.add_argument("--bin", default=os.path.join(ROOT, "build", "asan", "bin"))
a.add_argument("--cpfont", default=os.path.join(ROOT, "out", "fonts", "XO-Bitter"))
o = a.parse_args()


def run(name, args, env=None):
    try:
        p = subprocess.run(["sh", "-c", 'ulimit -t 60; exec "$0" "$@"', os.path.join(o.bin, name), "--cpfont", o.cpfont] + args, capture_output=True, timeout=900, stdin=subprocess.DEVNULL,
                           env={**os.environ, **(env or {})})
    except subprocess.TimeoutExpired:
        return None, "endless work (%s)" % name
    if p.returncode in (-24, -9):  # the limit counts the time of the processor: a busy computer does not break it
        return None, "endless work (%s)" % name
    err = p.stderr.decode("utf8", "replace")
    m = re.search(r"(ERROR: AddressSanitizer: \S+|runtime error: .*|Assertion.*)", err)
    if m or p.returncode < 0:
        at = re.search(r"#\d+ \S+ in (?!__|abort|raise|operator|std::)(\S+).*?([\w.]+:\d+)", err)
        where = re.search(r"([\w.]+\.(?:cpp|h|c|inc):\d+)[:\d]*: runtime error", err)
        return None, "crash (%s): %s %s" % (name, m.group(1)[:90] if m else "signal %d" % -p.returncode, where.group(1) if where else at.group(2) if at else "")
    return p.stdout.decode("utf8", "replace"), None


def shown_text(places):
    """The words of all pages by their place in the text: a cut word is in one piece again."""
    text = ""
    for part in re.split(r"^C .*$", places, flags=re.M):
        words = [(int(a), int(b), w) for a, b, w in re.findall(r"^W (\d+) (\d+) \d (.*)$", part, re.M)]
        text += "".join(w for a, b, w in sorted(words, key=lambda x: x[0]) if a < b) + " "
    return text.lower()


def one(seed):
    damage = seed % 3 == 0
    d = tempfile.mkdtemp(prefix="fuzz")
    faults = []
    try:
        book = os.path.join(d, "b.epub")
        subprocess.run([sys.executable, "-I", os.path.join(ROOT, "tests/fuzz/make.py"), str(seed), book] + (["--damage"] if damage else []), check=True)
        # Every fourth book is a Japanese one with vertical lines.
        upright = []
        if seed % 4 == 1:
            subprocess.run([sys.executable, "-I", os.path.join(ROOT, "tests/cjk/turn.py"), book, book + "v", "ja"], check=False, stderr=subprocess.DEVNULL)
            if os.path.exists(book + "v") and os.path.getsize(book + "v") > 100:  # a damaged ZIP file stays as it is
                os.replace(book + "v", book)
            upright = ["--vertical", "1"]
        size = str(random.Random(seed).choice([8, 10, 12, 14, 14, 16, 20, 28, 38]))
        tracking = ["--tracking", str(seed % 11 - 5)]  + upright  # all steps of the setting
        check, e = run("xo-check", tracking + ["--size", size, "--out", d + "/k", book])
        if e:
            faults.append(e)
        prepared, e = run("xo-render", tracking + ["--crosspoint", "--interrupt", str(seed), "--no-png", "--size", size, "--out", d + "/r", "--cache", d + "/rc", book], {"XO_LENT": "48000"})
        if e:
            faults.append(e)
        places, e = run("xo-panel", tracking + ["--places", "--out", d + "/p", book])
        if e:
            faults.append(e)
        if not damage and check is not None:
            if "\nE " in "\n" + check:
                faults.append("does not open: " + re.search(r"^E (.*)", check, re.M).group(1)[:80])
            m = re.search(r"^F chapter (\d+) .*?(status.*|the page.*)", check, re.M)
            if m:
                faults.append("chapter " + m.group(2))
            n, r = re.search(r"^S chapters \d+ pages (\d+)", check, re.M), re.search(r"\), (\d+) pages", prepared or "")
            if n and r and n.group(1) != r.group(1):
                faults.append("other pages with stops: %s, %s" % (n.group(1), r.group(1)))
            for k in re.findall(r"^P (outside|over|blank|low) \d+", check, re.M):
                faults.append("page: " + k)
        if not damage and places:
            with zipfile.ZipFile(book) as z:
                source = "".join(z.read(x).decode("utf8", "surrogatepass") for x in sorted(z.namelist()) if x.endswith(".xhtml"))
            source = re.sub(r"(?s)<style>.*?</style>", " ", source)
            shown = shown_text(places)
            pages = "".join(re.findall(r"^W \d+ \d+ \d (.*)$", places, re.M)).lower()  # as they are on the pages
            # The reading of a ruby can stand between two parts of its base.
            readings = set(re.findall(r"q[a-z]{4}", re.sub(r"<[^>]*>", " ", " ".join(re.findall(r"(?s)<rt>(.*?)</rt>", source)))))
            alone = lambda text: re.sub("|".join(readings), "", text) if readings else text
            shown += " " + alone(shown)
            pages += " " + alone(pages)
            words = [w for w in re.findall(r"q[a-z]{4}", re.sub(r"<[^>]*>", " ", source)) if w not in shown]
            # Without the text that is not from the book there: a repeated table header can stand between two parts of a word.
            own = "".join(w for a, b, w in re.findall(r"^W (\d+) (\d+) \d (.*)$", places, re.M) if a != b).lower()
            lost = [w for w in words if w not in pages and w not in own]
            if lost:
                faults.append("lost words: %d, first %s" % (len(lost), lost[0]))
            elif words:
                faults.append("page: wrong places: %d, first %s" % (len(words), words[0]))
        if any(not f.startswith("page:") for f in faults):
            os.makedirs(o.keep, exist_ok=True)
            shutil.copy(book, os.path.join(o.keep, "%d.epub" % seed))
    finally:
        shutil.rmtree(d, ignore_errors=True)
    return seed, size, faults


start = time.time()
kinds = collections.defaultdict(list)
with ThreadPoolExecutor(o.jobs) as ex:
    for seed, size, faults in ex.map(one, range(o.first, o.first + o.count)):
        for f in faults:
            kinds[re.sub(r"\d+, first \w+|: \d+, \d+", "", f)].append((seed, size, f))
print("%d books in %d s" % (o.count, time.time() - start))
bad = 0
for k, v in sorted(kinds.items(), key=lambda x: -len(x[1])):
    bad += not k.startswith("page:")
    print("  %4d x %s   books %s" % (len(v), k, " ".join("%d@%s" % x[:2] for x in v[:6])))
sys.exit(1 if bad else 0)

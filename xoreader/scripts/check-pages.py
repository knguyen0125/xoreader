#!/usr/bin/env python3
"""Looks for wrong pages in many books (build/xo/bin/xo-check, which explains the kinds of faults).

    scripts/check-pages.py [--sizes 10,14,20] [--png N] [--out DIR] [--jobs N] [--cpfont DIR] BOOK.epub|FOLDER...

Writes OUT/report.txt (every book with faults, the first faults of each kind),
OUT/report.json and pictures. The names of books are in the report: OUT is not for git.
"""
import argparse, collections, json, os, re, shutil, subprocess, sys, time
from concurrent.futures import ThreadPoolExecutor, as_completed

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
a = argparse.ArgumentParser()
a.add_argument("books", nargs="+")
a.add_argument("--sizes", default="10,14,20")
a.add_argument("--png", type=int, default=1)
a.add_argument("--out", default=os.path.join(ROOT, "out", "check"))
a.add_argument("--jobs", type=int, default=6)
a.add_argument("--timeout", type=int, default=300)
a.add_argument("--cpfont", default=os.path.join(ROOT, "out", "x4-fonts", "XO-Bitter-CJK"))
o = a.parse_args()

books = []
for b in o.books:
    if os.path.isdir(b):
        books += [os.path.join(d, f) for d, _, fs in os.walk(b) for f in fs if f.lower().endswith(".epub")]
    else:
        books.append(b)
books.sort(key=lambda b: -os.path.getsize(b))  # the long ones first: the jobs end together
os.makedirs(o.out, exist_ok=True)
sizes = [int(s) for s in o.sizes.split(",")]


def run(k, book, size):
    d = os.path.join(o.out, "b%04d-%d" % (k, size))
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    r = {"book": os.path.basename(book), "path": book, "size": size, "dir": d, "faults": {}, "examples": [], "missing": {}, "with": {}}
    try:
        p = subprocess.run([os.path.join(ROOT, "build/xo/bin/xo-check"), "--cpfont", o.cpfont, "--size", str(size), "--png", str(o.png),
                            "--out", d, book], capture_output=True, timeout=o.timeout, stdin=subprocess.DEVNULL)
        text = p.stdout.decode("utf8", "replace")
        for line in text.splitlines():
            if line[:2] == "F ":
                r["examples"].append(line[2:])
            elif line[:2] == "M ":
                r["missing"][line.split()[1]] = int(line.split()[2])
            elif line[:2] == "P ":
                r["with"][line.split()[1]] = int(line.split()[2])
            elif line[:2] == "E ":
                r["error"] = line[2:]
            elif line[:2] == "S ":
                w = line[2:].split()
                n = dict(zip(w[::2], map(int, w[1::2])))
                r["pages"], r["lines"], r["checked"], r["wide"] = (n.pop(x) for x in ("pages", "lines", "checked", "wide"))
                n.pop("chapters")
                r["faults"] = n
        if p.returncode < 0:
            r["error"] = "crash, signal %d" % -p.returncode
        elif "pages" not in r and "error" not in r:
            r["error"] = "no result: " + p.stderr.decode("utf8", "replace")[-200:]
    except subprocess.TimeoutExpired:
        r["error"] = "not ready after %d s" % o.timeout
    shutil.rmtree(os.path.join(d, "check-cache"), ignore_errors=True)
    if not os.listdir(d):
        os.rmdir(d)
    return r


start = time.time()
results = []
with ThreadPoolExecutor(o.jobs) as ex:
    jobs = [ex.submit(run, k, b, s) for k, b in enumerate(books) for s in sizes]
    for j in as_completed(jobs):
        results.append(j.result())
        if len(results) % 100 == 0:
            print("%d of %d, %d s" % (len(results), len(jobs), time.time() - start), flush=True)
results.sort(key=lambda r: (r["book"], r["size"]))
json.dump(results, open(os.path.join(o.out, "report.json"), "w"), ensure_ascii=False)
total, inBooks, missing = collections.Counter(), collections.defaultdict(set), collections.defaultdict(set)
with open(os.path.join(o.out, "report.txt"), "w") as f:
    for r in results:
        for m in r["missing"]:
            missing[m].add(r["path"])
        for kind, n in r["faults"].items():
            total[kind, r["size"]] += r["with"].get(kind, n)
            inBooks[kind].add(r["path"])
        if r["faults"] or "error" in r:
            f.write("%s, %d pt: %s %s\n" % (r["book"], r["size"], r.get("error", ""), r["faults"]))
            f.writelines("    %s\n" % e for e in r["examples"])
good = [r for r in results if "pages" in r]
print("%d books, %d runs in %d s, %d without a result" % (len(books), len(results), time.time() - start, len(results) - len(good)))
print("%d pages, %d lines, %d of them compared, %d with wide gaps" % tuple(sum(r[x] for r in good) for x in ("pages", "lines", "checked", "wide")))
print("pages with a fault:")
print("%-9s%s   books" % ("fault", "".join("%9s" % ("%d pt" % s) for s in sizes)))
for kind in sorted(inBooks, key=lambda k: -len(inBooks[k])):
    print("%-9s%s%8d" % (kind, "".join("%9d" % total[kind, s] for s in sizes), len(inBooks[kind])))
print("missing characters (books):", " ".join("%s:%d" % (m, len(b)) for m, b in sorted(missing.items(), key=lambda x: -len(x[1]))[:20]))
for r in results:
    if "error" in r:
        print("error:", r["book"][:50], r["size"], r["error"][:100])

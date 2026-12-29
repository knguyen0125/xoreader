#!/usr/bin/env python3
"""Books with marks that nobody expects, with the memory checker (build/asan, see test.sh).

    tests/marks/strange.py [--first N] [--count N] [--jobs N] [--keep DIR] [--cpfont DIR]

Even numbers: random text in three spellings that mean the same: joined
letters, letters with all marks apart, and a mix with the marks in another
sequence. The pages must be the same. Odd numbers: nonsense (marks alone, 300
marks on one letter, marks cut off by tags, parts of Korean syllables in a wrong
sequence). No crash, no endless work, no lost word, no wrong place.
"""
import argparse, hashlib, os, random, re, shutil, subprocess, sys, tempfile, unicodedata as u, zipfile
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
a = argparse.ArgumentParser()
a.add_argument("--first", type=int, default=1)
a.add_argument("--count", type=int, default=100)
a.add_argument("--jobs", type=int, default=6)
a.add_argument("--keep", default=os.path.join(ROOT, "out", "marks-strange"))
a.add_argument("--bin", default=os.path.join(ROOT, "build", "asan", "bin"))
a.add_argument("--cpfont", default=os.path.join(ROOT, "out", "fonts", "XO-Bitter"))
o = a.parse_args()
nfc, nfd = (lambda t: u.normalize("NFC", t)), (lambda t: u.normalize("NFD", t))
LETTERS = [chr(c) for r in ((0xC0, 0x17F), (0x1A0, 0x1A2), (0x1AF, 0x1B1), (0x1EA0, 0x1EFA)) for c in range(*r) if nfd(chr(c)) != chr(c)]
KOREAN, KANA = [chr(c) for c in range(0xAC00, 0xD7A4, 97)], list("がぎぐげござじずぜぞだばぱびぴヴガパ")


def mixed(R, ch):
    """Another spelling of a character with the same meaning."""
    parts = nfd(ch)
    if len(parts) == 1 or 0xAC00 <= ord(ch) <= 0xD7A3:
        return R.choice([ch, parts])
    marks = list(parts[1:])
    R.shuffle(marks)
    for text in (parts[0] + "".join(marks), nfc(parts[0] + marks[0]) + "".join(marks[1:]), parts):
        if nfc(text) == nfc(ch) and R.random() < 0.6:
            return text
    return ch


def text_of(R, words):
    out = []
    for _ in range(words):
        kind = R.random()
        n = R.choice([1, 2, 3, 5, 8, 13]) if R.random() < 0.97 else R.choice([60, 400])
        if kind < 0.8:
            out.append("".join(R.choice(LETTERS) if R.random() < 0.6 else R.choice("abcdefghiklmnopqrstuvwxyz") for _ in range(n)))
        else:
            out.append("".join(R.choice(KOREAN if kind < 0.9 else KANA) for _ in range(min(n, 40))))
        if R.random() < 0.1:
            out[-1] = R.choice(["“%s”", "%s,", "(%s)", "%s-", "1%s", "%s⁄2", "%s\u00ad", "\u00a0%s"]) % out[-1]
    return " ".join(out)


def css(R):
    return ("p{text-indent:%s;text-align:%s;letter-spacing:%s} .d::first-letter{float:left;font-size:3em} .s{font-variant:%s} .u{text-transform:%s} "
            ".b::before{content:'%s'} .n{width:3em} td{border:1px solid}" % (
                R.choice(["0", "1em", "9em"]), R.choice(["justify", "left", "center"]), R.choice(["normal", "0.1em"]), R.choice(["small-caps", "all-small-caps"]),
                R.choice(["uppercase", "lowercase", "capitalize"]), R.choice(["e", "* ", "\u0301", ""])))


def same_body(R):
    """The same tags for each spelling: a list of texts and tags."""
    out = []
    if R.random() < 0.2:  # a paragraph with more readings than the layout keeps at a time
        out.append((0, "<p>"))
        for _ in range(R.choice([18, 25, 90])):
            out += [(0, "<ruby>"), (1, "".join(R.choice(KOREAN + KANA) for _ in range(R.choice([1, 2, 2, 5])))), (0, "<rt>"),
                    (1, "".join(R.choice(KANA) for _ in range(R.choice([1, 3, 4, 9])))), (0, "</rt></ruby>"), (1, R.choice(["", "と", ", ", " " + R.choice(LETTERS) + " "]))]
        out.append((0, "</p>\n"))
    for _ in range(R.choice([3, 8, 20])):
        text = [text_of(R, R.choice([1, 2, 10, 60, 300]))]
        wrap = R.choice([('<p>', '</p>'), ('<p class="d">', '</p>'), ('<p class="s">', '</p>'), ('<p class="u">', '</p>'), ('<h2>', '</h2>'),
                         ('<div class="n"><p>', '</p></div>'), ('<pre>', '</pre>'), ('<ul><li>', '</li></ul>'), ('<p>x <b><i>', '</i></b></p>'),
                         ('<table><tr><td>a</td><td>', '</td></tr></table>'), ('<p><ruby>', '<rt>%s</rt></ruby></p>')])
        end = wrap[1]
        if "%s" in end:
            text = [" ".join(text[0].split()[:3])]
            out += [(0, wrap[0]), (1, text[0]), (0, "<rt>"), (1, text_of(R, R.choice([1, 1, 12]))), (0, "</rt></ruby></p>\n")]
        else:
            # A size near the end of the text buffer of a paragraph (2,048 bytes on the X4).
            if R.random() < 0.15:
                text = ["a" * R.randint(0, 9) + " " + "ộ" * R.randint(675, 690) + " " + text[0]]
            out += [(0, wrap[0]), (1, text[0]), (0, end + "\n")]
    return out


WORD = [0]


def word():
    WORD[0] += 1
    n, w = WORD[0], ""
    for _ in range(4):
        w, n = "bcdfghklmn"[n % 10] + w, n // 10
    return "q" + w


def nonsense(R):
    any_mark = lambda: chr(R.choice([R.randint(0x300, 0x36F), 0x301, 0x323, 0x302, 0x3099, 0x309A, 0x653, 0x1161, 0x1175, 0x11A8, 0x11C2, 0x345, 0x35C, 0x20DD, 0x1AB0]))
    out = []
    for _ in range(R.choice([5, 20, 60])):
        base = R.choice(["e", "", " ", "\u00a0", "\n", "x", "ß", "ŉ", "ı", "1", "1⁄", "—", "“", "\u00ad", "\u200b", "\u200d", "\ufeff", "\U0001F600", "\U0001F469\u200d\U0001F467",
                         "漢", "가", "각", "\u1100", "\u1100\u1100", "\u1161", "\u11a8", "\u1112\u119e\u11ab", "か", "は", "א", "ب", "क", "ก", "\ue800", "\ueb05", "\uffff"[:0], "&#x65;", "ﬁ", "Ǖ", "ΐ", "ộ"])
        marks = "".join(any_mark() for _ in range(R.choice([1, 1, 2, 3, 7, 30, 300])))
        if R.random() < 0.3:
            marks = "".join("&#x%X;" % ord(m) for m in marks)
        piece = R.choice(["%s%s", "<i>%s</i>%s", "%s<b>%s</b>", "%s<!-- -->%s", "%s<![CDATA[%s]]>" if "&" not in marks else "%s%s", "%s<br/>%s", "%s<span class='b'></span>%s",
                          "<span class='s'>%s%s</span>", "<span class='u'>%s%s</span>", "<ruby>%s<rt>%s</rt></ruby>", "<ruby>a<rt>%s%s</rt></ruby>", "%s<sup>%s</sup>",
                          "%s<img src='none.png' alt=''/>%s", "<a href='#x'>%s</a>%s"]) % (base, marks)
        out.append(R.choice(["%s", "%s", "</p>\n<p class='d'>%s", "</p>\n<p class='b'>%s", "</p>\n<p>%s</p>\n<p>", "</p>\n<ul><li>%s</li></ul>\n<p>",
                             "</p>\n<table><tr><td>%s</td><td>b</td></tr></table>\n<p>", "</p>\n<pre>\t%s</pre>\n<p>"]) % piece)
        out.append(" %s " % " ".join(word() for _ in range(R.choice([1, 3, 12]))))
    return "<p>" + "".join(out) + "</p>"


def book(path, bodies, style):
    with zipfile.ZipFile(path, "w") as z:
        z.writestr("META-INF/container.xml", '<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles><rootfile '
                   'full-path="p.opf" media-type="application/oebps-package+xml"/></rootfiles></container>')
        n = range(len(bodies))
        z.writestr("p.opf", '<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="i"><metadata xmlns:dc="http://purl.org/dc/elements/1.1/">'
                   '<dc:identifier id="i">m</dc:identifier><dc:title>M</dc:title><dc:language>en</dc:language></metadata><manifest>'
                   + "".join('<item id="c%d" href="c%d.xhtml" media-type="application/xhtml+xml"/>' % (k, k) for k in n)
                   + '</manifest><spine>' + "".join('<itemref idref="c%d"/>' % k for k in n) + "</spine></package>")
        for k in n:
            z.writestr("c%d.xhtml" % k, '<html xmlns="http://www.w3.org/1999/xhtml"><head><title>t</title><style>%s</style></head><body>%s</body></html>' % (style, bodies[k]))


def source_text(body):
    """The text as the places count it: without tags and comments."""
    body = re.sub(r"(?s)<!--.*?-->", "", body)
    body = re.sub(r"(?s)<!\[CDATA\[(.*?)\]\]>|<[^>]*>", lambda m: m[1] or "", body)
    return re.sub(r"&#x([0-9A-Fa-f]+);", lambda m: chr(int(m[1], 16)), body)


def run(name, args, env=None):
    try:
        p = subprocess.run(["sh", "-c", 'ulimit -t 120; exec "$0" "$@"', os.path.join(o.bin, name), "--cpfont", o.cpfont] + args, capture_output=True, timeout=900, stdin=subprocess.DEVNULL, env={**os.environ, **(env or {})})
    except subprocess.TimeoutExpired:
        return "", "endless work (%s)" % name
    if p.returncode in (-24, -9):  # the limit counts the time of the processor: a busy computer does not break it
        return "", "endless work (%s)" % name
    m = re.search(rb"(ERROR: AddressSanitizer: \S+|[\w.]+:\d+:\d+: runtime error: .*)", p.stderr)
    if m or p.returncode < 0:
        return "", "crash (%s): %s" % (name, m[1].decode()[:120] if m else -p.returncode)
    return p.stdout.decode("utf8", "replace"), None


def one(seed):
    R = random.Random(seed)
    d = tempfile.mkdtemp(prefix="marks")
    faults, books = [], []
    try:
        size, style = str(R.choice([10, 14, 20, 38])), css(R)
        if seed % 2 == 0:
            bodies = [same_body(R) for _ in range(2)]
            S = random.Random(seed + 1)
            # A joined form that would change the text (the kelvin sign) is in no form of the book.
            for name, spell in (("one", nfc), ("apart", nfd), ("mixed", lambda t: "".join(mixed(S, c) for c in nfc(t)))):
                books.append((name, ["".join(spell(t) if is_text else t for is_text, t in b) for b in bodies]))
        else:
            books.append(("nonsense", [nonsense(R) for _ in range(2)]))
        shots = {}
        for name, bodies in books:
            path = os.path.join(d, name + ".epub")
            book(path, bodies, style)
            out, e = run("xo-render", ["--size", size, "--hyphenate", "--out", d + "/r" + name, "--cache", d + "/c" + name, path])
            faults += [e] if e else []
            if not e and "0 failed" not in out:
                faults.append("does not open")
            pages = d + "/r" + name + "/" + name
            shots[name] = [hashlib.sha256(open(os.path.join(pages, f), "rb").read()).hexdigest() for f in sorted(os.listdir(pages)) if f.endswith(".png")] if os.path.isdir(pages) else []
            _, e = run("xo-render", ["--crosspoint", "--interrupt", str(seed), "--no-png", "--size", size, "--out", d + "/i", "--cache", d + "/ic" + name, path], {"XO_LENT": "48000"})
            faults += [e] if e else []
            out, e = run("xo-panel", ["--places", "--out", d + "/p" + name, path])
            faults += [e] if e else []
            if e:
                continue
            p = subprocess.run([sys.executable, "-I", os.path.join(ROOT, "tests", "places.py"), path], input=out.encode(), capture_output=True)
            m = re.search(r"(\d+) wrong", p.stdout.decode())
            if m is None or (int(m[1]) > 0 and seed % 2 == 0):
                faults.append("wrong places in %s: %s" % (name, m[1] if m else p.stderr.decode()[-80:]))
            elif int(m[1]) > 0:
                faults.append("page: wrong places")
            if seed % 2:
                text = ""
                for line in out.split("\n"):
                    part = line.split(" ", 4)
                    if part[0] == "C":
                        text = source_text(bodies[int(part[1])])
                    elif part[0] == "W" and re.fullmatch(r"q[b-n]{4}", part[4]) and text[int(part[1]):int(part[2])] != part[4]:
                        faults.append("wrong place of a word: %s" % part[4])
                        break
                shown = "".join(re.findall(r"^W \d+ \d+ \d (.*)$", out, re.M)).lower()
                lost = [w for w in re.findall(r"q[b-n]{4}", " ".join(bodies)) if w not in shown]
                if lost:
                    faults.append("lost words: %d, first %s" % (len(lost), lost[0]))
        for name in shots:
            if shots[name] != shots[books[0][0]]:
                k = next((k for k, (x, y) in enumerate(zip(shots[name], shots[books[0][0]])) if x != y), -1)
                faults.append("other pages in %s: first %d of %d, %d" % (name, k, len(shots[name]), len(shots[books[0][0]])))
        if any(not f.startswith("page:") for f in faults) or o.count == 1:
            os.makedirs(o.keep, exist_ok=True)
            for name, _ in books:
                shutil.copy(os.path.join(d, name + ".epub"), os.path.join(o.keep, "%d-%s.epub" % (seed, name)))
    finally:
        shutil.rmtree(d, ignore_errors=True)
    return seed, size, faults


bad = 0
with ThreadPoolExecutor(o.jobs) as ex:
    for seed, size, faults in ex.map(one, range(o.first, o.first + o.count)):
        for f in faults:
            bad += not f.startswith("page:")
            print("   book %d at %s pt: %s" % (seed, size, f))
print("   %d strange books, %d faults" % (o.count, bad))
sys.exit(1 if bad else 0)

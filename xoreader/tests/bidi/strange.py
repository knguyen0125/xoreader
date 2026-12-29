#!/usr/bin/env python3
"""Books with text in both directions that nobody expects, with the memory checker.

    tests/bidi/strange.py [--first N] [--count N] [--jobs N] [--keep DIR] [--bin DIR]

Hebrew with and without points, Arabic with and without vowels, Persian, Urdu, Latin, numbers, brackets, emoji and
direction signs, in nested <span dir>, <bdi>, <bdo>, with tags inside of words,
in lists, tables, ruby, floats, drop caps, narrow blocks and long paragraphs, at
sizes from 8 to 38 pt. No crash, no endless work, the same pages after stops at
random moments, no letter lost or twice, and each word at its place.
"""
import argparse, os, random, re, shutil, subprocess, sys, tempfile, unicodedata, zipfile
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
a = argparse.ArgumentParser()
a.add_argument("--first", type=int, default=1)
a.add_argument("--count", type=int, default=60)
a.add_argument("--jobs", type=int, default=6)
a.add_argument("--keep", default=os.path.join(ROOT, "out", "bidi-strange"))
a.add_argument("--bin", default=os.path.join(ROOT, "build", "asan", "bin"))
o = a.parse_args()
FONTS = [f for f in ("out/indic-fonts/NotoSerifHebrew", "out/indic-fonts/NotoNaskhArabic", "out/indic-fonts/NotoNastaliqUrdu", "out/x4-fonts/XO-Bitter-CJK", "out/fonts/XO-Bitter") if os.path.isdir(os.path.join(ROOT, f))]
LETTERS = "אבגדהוזחטיכלמנסעפצקרשתךםןףץ"
ARABIC = "ابتثجحخدذرزسشصضطظعغفقكلمنهويىةپچژگٹڈڑںھہےۓکی"
VOWELS = "\u064b\u064c\u064d\u064e\u064f\u0650\u0651\u0652\u0670\u0653\u0654\u0655\u06d6\u06ed"
POINTS = "".join(map(chr, [*range(0x591, 0x5BE), 0x5BF, 0x5C1, 0x5C2, 0x5C4, 0x5C5, 0x5C7]))
SIGNS = "\u200e\u200f\u202a\u202b\u202c\u202d\u202e\u2066\u2067\u2068\u2069"
HIDDEN = SIGNS + "\u00ad\u200b\u200c\u200d\u2060\ufeff"


def word(R):
    return R.choice([
        lambda: "".join(R.choices(LETTERS, k=R.randint(1, 8))),
        lambda: "".join(R.choices(LETTERS, k=R.randint(1, 8))),
        lambda: "".join(c + "".join(R.choices(POINTS, k=R.choice([0, 1, 1, 2, 5]))) for c in R.choices(LETTERS, k=R.randint(1, 7))),
        lambda: R.choice(["בְּרֵאשִׁית", "עַל־פְּנֵי", "צה״ל", "ג׳ורג׳", "\ufb2a\ufb35", "יִ", "ﬠ"]),
        lambda: "".join(R.choices("abcdefghijklmnop", k=R.randint(1, 9))),
        lambda: R.choice(["12", "3.14", "1,000", "50%", "$5", "10:30", "25/12/2026", "+972-3", "٣٤٥", "а1", "漢字", "한국", "😀", "é", "e\u0301"]),
        lambda: "".join(R.choices(ARABIC, k=R.randint(1, 7))),
        lambda: "".join(c + "".join(R.choices(VOWELS, k=R.choice([0, 1, 1, 2, 5]))) for c in R.choices(ARABIC, k=R.randint(1, 7))),
        lambda: R.choice(["الله", "لا", "لِأَنَّ", "می\u200cرود", "كتـــاب", "\u06dd١٢", "\u06dd", "\u0600٣", "۱۴۶۷", "\ufefb", "\ufdfa", "؟", "،", "۔", "\u0640" * R.choice([1, 40])]),
        lambda: "".join(R.choices(ARABIC, k=R.choice([20, 90, 400]))) if R.random() < 0.1 else "و",
        lambda: "".join(R.choices("()[]{}«»“”\"'!?.,:;-–—…/*", k=R.randint(1, 3))),
        lambda: R.choice(SIGNS) + "".join(R.choices(LETTERS, k=2)) + R.choice(SIGNS),
        lambda: "".join(R.choices(LETTERS, k=R.choice([20, 90, 400]))) if R.random() < 0.1 else "ו",
        lambda: "א" + "".join(R.choices(POINTS, k=R.choice([30, 200]))) if R.random() < 0.1 else "אֿ",
    ])()


def text(R, n, depth=0):
    out = []
    for _ in range(n):
        if depth < 7 and R.random() < 0.1:
            t = text(R, R.randint(1, 6), depth + 1)
            d = R.choice(["rtl", "ltr", "auto", "RTL", "nonsense"])
            out.append(R.choice(["<span dir='%s'>%%s</span>" % d, "<bdi>%s</bdi>", "<bdo dir='%s'>%%s</bdo>" % d, "<i>%s</i>", "<b>%s</b>", "<u>%s</u>", "<sup>%s</sup>",
                                 "<a href='#x'>%s</a>", "<span class='r'>%s</span>", "<span class='o'>%s</span>", "<code>%s</code>"]) % t)
        else:
            w = word(R).replace("&", "&amp;")
            if len(w) > 2 and R.random() < 0.05 and "&" not in w:
                k = R.randrange(1, len(w))
                w = w[:k] + R.choice(["<b>%s</b>", "<span dir='ltr'>%s</span>", "<br/>%s", "<!-- -->%s", "\u200b%s", "\u00ad%s"]) % w[k:]
            out.append(w)
        out.append(R.choice([" "] * 9 + ["", "\u00a0", "\n", "<br/>"]))
    return "".join(out)


def body(R):
    out = []
    for _ in range(R.choice([2, 6, 14])):
        t = text(R, R.choice([1, 3, 12, 60, 500]))
        d = R.choice([""] * 4 + [" dir='rtl'", " dir='rtl'", " dir='ltr'", " dir='auto'", " style='direction:rtl'"])
        out.append(R.choice(["<p%s>%s</p>"] * 6 + ["<h2%s>%s</h2>", "<div class='n'%s>%s</div>", "<ol%s><li>%s</li><li>ב</li></ol>", "<ul%s><li>א<ul><li>%s</li></ul></li></ul>",
                             "<blockquote%s>%s</blockquote>", "<pre%s>%s</pre>", "<div%s><p class='d'>%s</p></div>", "<div class='f'%s>%s</div><p>ג</p>",
                             "<table%s><thead><tr><th>א</th><th>b</th></tr></thead><tr><td>1</td><td>%s</td></tr><tr><td colspan='2'>ד</td></tr></table>",
                             "<div%s><p class='j'>%s</p></div>", "<div%s><p class='c'>%s</p></div>", "<div%s><p class='b'>%s</p></div>", "<p%s><ruby>א<rt>ב</rt></ruby> %s</p>"]) % (d, t))
    return "\n".join(out)


CSS = (".r{direction:rtl} .o{direction:rtl;unicode-bidi:bidi-override} .d::first-letter{float:left;font-size:3em} .n{width:4em} .f{float:right;width:40%} "
       ".j{text-align:justify;text-indent:2em} .c{text-align:center} .b::before{content:'(\u05d0'} .b::after{content:'\u05d1)'} td,th{border:1px solid;padding:.2em}")


def source_text(b):
    b = re.sub(r"(?s)<!--.*?-->", "", b)
    b = re.sub(r"<[^>]*>", "", b)
    return b.replace("&amp;", "&")


def run(name, args, env=None):
    try:
        p = subprocess.run(["sh", "-c", 'ulimit -t 120; exec "$0" "$@"', os.path.join(o.bin, name)] + args, capture_output=True, timeout=900, stdin=subprocess.DEVNULL, env={**os.environ, **(env or {})})
    except subprocess.TimeoutExpired:
        return "", "endless work (%s)" % name
    if p.returncode in (-24, -9):  # the limit counts the time of the processor: a busy computer does not break it
        return "", "endless work (%s)" % name
    m = re.search(rb"(ERROR: AddressSanitizer: \S+|[\w.]+:\d+:\d+: runtime error: .*)", p.stderr)
    if m or p.returncode < 0:
        at = re.search(rb"#\d+ \S+ in (?!__|abort|raise|operator|std::)(\S+)[^\n]*?([\w.]+:\d+)", p.stderr)
        return "", "crash (%s): %s %s" % (name, m[1].decode()[:110] if m else -p.returncode, at[2].decode() if at else "")
    return p.stdout.decode("utf8", "replace"), None


def one(seed):
    R = random.Random(seed)
    d, faults = tempfile.mkdtemp(prefix="bidi"), []
    try:
        bodies = [body(R) for _ in range(2)]
        book = os.path.join(d, "b.epub")
        with zipfile.ZipFile(book, "w") as z:
            z.writestr("META-INF/container.xml", '<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles><rootfile full-path="p.opf" media-type="application/oebps-package+xml"/></rootfiles></container>')
            z.writestr("p.opf", '<package xmlns="http://www.idpf.org/2007/opf" version="3.0"><metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:title>B</dc:title><dc:language>%s</dc:language></metadata><manifest>%s</manifest><spine>%s</spine></package>' % (
                R.choice(["he", "he-IL", "ar", "ur", "fa-IR", "yi", "en", "", "h"]), "".join('<item id="c%d" href="c%d.xhtml" media-type="application/xhtml+xml"/>' % (i, i) for i in range(2)), "".join('<itemref idref="c%d"/>' % i for i in range(2))))
            for i in range(2):
                z.writestr("c%d.xhtml" % i, '<html xmlns="http://www.w3.org/1999/xhtml"%s><head><title>t</title><style>%s</style></head><body%s>%s</body></html>' % (
                    R.choice(["", " dir='rtl'"]), CSS, R.choice(["", "", " dir='rtl'", " style='direction:rtl'"]), bodies[i]))
        size = str(R.choice([8, 10, 14, 14, 20, 38]))
        family = R.choice(FONTS[:3] * 2 + FONTS)
        font = ["--cpfont", os.path.join(ROOT, family), "--tracking", str(seed % 11 - 5)]
        n1, e = run("xo-render", font + ["--size", size, "--no-png", "--out", d + "/r", "--cache", d + "/c", book])
        faults += [e] if e else [] if "0 failed" in n1 else ["does not open"]
        n2, e = run("xo-render", font + ["--crosspoint", "--interrupt", str(seed), "--no-png", "--size", size, "--out", d + "/i", "--cache", d + "/ic", book], {"XO_LENT": "48000"})
        faults += [e] if e else []
        p1, p2 = (re.search(r"\), (\d+) pages", n) for n in (n1, n2))
        if p1 and p2 and p1[1] != p2[1]:
            faults.append("other pages with stops: %s, %s" % (p1[1], p2[1]))
        _, e = run("xo-check", font + ["--size", size, "--out", d + "/k", book])
        faults += [e] if e else []
        out, e = run("xo-panel", font + ["--places", "--out", d + "/p", book])
        faults += [e] if e else []
        for i, part in enumerate([] if e else re.split(r"^C .*$\n?", out, flags=re.M)[1:]):
            t = source_text(bodies[i])
            seen = [0] * len(t)
            # A joined form that the book has as one character (U+FEFB) shows as its letters, as "ﬁ" does.
            plain = lambda s: unicodedata.normalize("NFC", "".join(unicodedata.normalize("NFKC", c) if 0xFB50 <= ord(c) <= 0xFEFC else c for c in s if c not in HIDDEN))
            for at, to, w in ((int(x), int(y), w) for x, y, w in re.findall(r"^W (\d+) (\d+) \d (.*)$", part, re.M)):
                if at == to:
                    continue
                if any(c in LETTERS + ARABIC for c in w) and plain(t[at:to]) != plain(w) and plain(t[at:to]) not in plain(w):  # with ::before
                    faults.append("wrong place %d-%d: %s, not %s" % (at, to, ascii(w)[:60], ascii(t[at:to])[:60]))
                    break
                for c in range(at, min(to, len(t))):
                    seen[c] += 1
            lost = [c for c, n in enumerate(seen) if n != 1 and t[c] in LETTERS + ARABIC]
            if lost:
                faults.append("letters lost or twice: %d, first at %d %s" % (len(lost), lost[0], ascii(t[max(0, lost[0] - 6):lost[0] + 6])))
        if faults:
            os.makedirs(o.keep, exist_ok=True)
            shutil.copy(book, os.path.join(o.keep, "%d.epub" % seed))
    finally:
        shutil.rmtree(d, ignore_errors=True)
    return seed, "%s, %s pt" % (os.path.basename(family), size), faults


bad = 0
with ThreadPoolExecutor(o.jobs) as ex:
    for seed, what, faults in ex.map(one, range(o.first, o.first + o.count)):
        for f in faults:
            bad += 1
            print("   book %d (%s): %s" % (seed, what, f))
print("   %d strange books in two directions, %d faults" % (o.count, bad))
sys.exit(1 if bad else 0)

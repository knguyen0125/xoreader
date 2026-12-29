#!/usr/bin/env python3
"""Books in Indic scripts that nobody expects, with the memory checker (build/asan, see test.sh).

    tests/indic/strange.py [--first N] [--count N] [--jobs N] [--keep DIR] [--fonts DIR]

Real and random words and nonsense, with tags inside of syllables, in narrow
columns, tables, headings, ruby, drop caps, at sizes from 8 to 38 pt. Some books
use a font of another script, or a damaged font. The text of all pages together
must be the text of the book: no letter lost, none twice, each word at its place.
No crash, no endless work, and the same pages after stops at random moments.
"""
import glob, argparse, os, random, re, shutil, struct, subprocess, sys, tempfile, unicodedata, zipfile
from concurrent.futures import ThreadPoolExecutor

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from scripts import NAMES, Letters

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
a = argparse.ArgumentParser()
a.add_argument("--first", type=int, default=1)
a.add_argument("--count", type=int, default=100)
a.add_argument("--jobs", type=int, default=6)
a.add_argument("--damage", type=float, default=0.2, help="part of the books with damaged fonts and word lists")
a.add_argument("--keep", default=os.path.join(ROOT, "out", "indic-strange"))
a.add_argument("--bin", default=os.path.join(ROOT, "build", "asan", "bin"))
a.add_argument("--fonts", default=os.path.join(ROOT, "out", "indic-fonts"))
o = a.parse_args()
LETTERS = [Letters(k) for k in range(len(NAMES))]


def inside(R, word):
    """The word with tags or entities between its letters."""
    if len(word) < 2 or R.random() < 0.8:
        return "".join("&#x%X;" % ord(c) for c in word) if R.random() < 0.05 else word
    i = R.randrange(1, len(word))
    a, b = word[:i], word[i:]
    return R.choice(["%s<b>%s</b>", "<i>%s</i>%s", "%s<span>%s</span>", "%s<!-- -->%s", "<span class='l'>%s</span>%s", "%s<sup>%s</sup>", "%s&#x200B;%s", "%s<br/>%s", "%s<![CDATA[%s]]>"]) % (a, b)


def body(R, k, rtl):
    out = []
    L = LETTERS[k]
    for _ in range(R.choice([2, 6, 15])):
        words = []
        for _ in range(R.choice([1, 3, 12, 80, 400])):
            w = (L if R.random() < 0.9 else R.choice(LETTERS)).word(R)
            if R.random() < 0.02:
                w = "".join(L.word(R) for _ in range(R.choice([5, 20, 60])))  # wider than a line, or than a page
            if R.random() < 0.01:
                w += R.choice([L.virama, L.signs[0], "\u200d"]) * R.choice([3, 30, 300])
            w = inside(R, w)
            w = R.choice(["%s"] * 12 + ["%s।", "%s,", "(%s)", "“%s”", "%s-", "%s।।", "%s।" + w, "word%s", "%s123", "\u00a0%s", "%s\u00ad", "é%s", "漢%s字"] + ["א%s", "%s א"] * rtl) % w
            words.append(w)
        # Thai, Lao, Khmer and Myanmar: a space only behind some words.
        text = " ".join(words) if k < 10 or k > 13 else "".join(w + (" " if R.random() < 0.15 else "") for w in words)
        out.append(R.choice(["<p>%s</p>"] * 5 + ["<h2>%s</h2>", "<p class='d'>%s</p>", "<p class='s'>%s</p>", "<p class='u'>%s</p>", "<p class='l'>%s</p>", "<p class='c'>%s</p>",
                             "<div class='n'>%s</div>", "<ul><li>%s</li></ul>", "<ol><li>%s</li></ol>", "<pre>%s</pre>", "<blockquote>%s</blockquote>", "<p><a href='#x'>%s</a></p>",
                             "<p class='b'>%s</p>", "<table><thead><tr><th>" + L.words[0] + "</th></tr></thead><tr><td>x</td><td>%s</td></tr></table>",
                             "<p><ruby>" + L.words[0] + "<rt>%s</rt></ruby></p>"]) % text)
    return "\n".join(out)


CSS = (".d::first-letter{float:left;font-size:3em} .s{font-variant:small-caps} .u{text-transform:uppercase} .l{letter-spacing:.1em} .c{text-align:center} "
       ".n{width:3em} .b::before{content:'\u0915\u094d'} td{border:1px solid} p{text-indent:1em}")


def shapes(c):
    return 0x620 <= ord(c) < 0x660 or 0x900 <= ord(c) < 0xF00 or 0x1000 <= ord(c) < 0x10A0 or 0x1780 <= ord(c) < 0x1800


def ends_word(c):  # the signs that belong to no word (text/Indic.h)
    return c in "\u0964\u0965\u0e2f\u0e46\u0e5a\u0e5b\u0eaf\u0ec6\u104a\u104b\u104c\u104d\u104f\u17d4\u17d5\u17d6\u17d7\u17d8\u17da"


def source_text(b):
    b = re.sub(r"(?s)<!--.*?-->", "", b)
    b = re.sub(r"(?s)<!\[CDATA\[(.*?)\]\]>|<[^>]*>", lambda m: m[1] or "", b)
    return re.sub(r"&#x([0-9A-Fa-f]+);", lambda m: chr(int(m[1], 16)), b)


def damaged(R, family, d):
    """A copy of one font file with wrong bytes in the shaping data."""
    os.makedirs(d)
    name = os.path.basename(family)
    b = bytearray(open(os.path.join(family, name + "_14.cpfont"), "rb").read())
    at = struct.unpack_from("<I", b, 32 + 28)[0]
    kind = R.randrange(4)
    if kind == 0:
        struct.pack_into("<I", b, at + 12, R.choice([0, 63, 0xFFFFFFFF, 400000]))  # the size
    elif kind == 1:
        struct.pack_into("<I", b, 32 + 28, len(b) - R.choice([1, 8, 19, 40]))  # the place
    else:
        n = struct.unpack_from("<I", b, at + 12)[0]
        for _ in range(R.choice([1, 20, 2000])):
            b[at + 20 + R.randrange(n)] = R.randrange(256)
        if kind == 3:  # and a hash that fits: the shaper must survive the tables
            h = 2166136261
            for v in b[at + 20:at + 20 + n]:
                h = (h ^ v) * 16777619 & 0xFFFFFFFF
            struct.pack_into("<I", b, at + 16, h)
    open(os.path.join(d, name + "_14.cpfont"), "wb").write(b)
    for file in glob.glob(os.path.join(family, "*.words")):
        w = bytearray(open(file, "rb").read())
        kind = R.randrange(5)
        if kind == 0:
            w = w[:R.choice([0, 10, 64, 1000, len(w) - 1])]
        elif kind == 1:
            struct.pack_into("<I", w, 8, R.choice([0, 1, 2, len(w) - 66, 0xFFFFFFFF]))
        elif kind == 2:
            w[R.choice([4, 6, 7])] = R.randrange(256)
        else:
            for _ in range(R.choice([1, 50, 20000])):
                w[64 + R.randrange(len(w) - 64)] = R.randrange(256)
            for part in range(w[7] if kind == 4 else 0):  # with hashes that fit: the search must survive the tree
                h = 2166136261
                for v in w[64 + part * 131072:64 + (part + 1) * 131072]:
                    h = (h ^ v) * 16777619 & 0xFFFFFFFF
                struct.pack_into("<I", w, 16 + 4 * part, h | 1)
        open(os.path.join(d, os.path.basename(file)), "wb").write(w)


def run(name, args, env=None):
    try:
        p = subprocess.run(["sh", "-c", 'ulimit -t 120; exec "$0" "$@"', os.path.join(o.bin, name)] + args, capture_output=True, timeout=900, stdin=subprocess.DEVNULL, env={**os.environ, **(env or {})})
    except subprocess.TimeoutExpired:
        return "", "endless work (%s)" % name
    m = re.search(rb"(ERROR: AddressSanitizer: \S+|[\w.]+:\d+:\d+: runtime error: .*)", p.stderr)
    if m or p.returncode < 0:
        at = re.search(rb"#\d+ \S+ in (?!__|abort|raise|operator|std::)(\S+)[^\n]*?([\w.]+:\d+)", p.stderr)
        return "", "crash (%s): %s %s" % (name, m[1].decode()[:110] if m else -p.returncode, at[2].decode() if at else "")
    return p.stdout.decode("utf8", "replace"), None


def one(seed):
    R = random.Random(seed)
    if p.returncode in (-24, -9):  # the limit counts the time of the processor: a busy computer does not break it
        return "", "endless work (%s)" % name
    k = seed % len(NAMES)
    d, faults = tempfile.mkdtemp(prefix="indic"), []
    try:
        name = NAMES[k if R.random() < 0.9 else R.randrange(len(NAMES))]
        family = os.path.join(o.fonts, R.choice(["NotoNaskhArabic", "NotoNastaliqUrdu"]) if name == "Arabic" else "NotoSerif" + name)
        broken = R.random() < o.damage
        if broken:
            damaged(R, family, d + "/font")
            family = d + "/font"
        rtl = R.random() < 0.15  # with letters from right to left beside the words
        bodies = [body(R, k, rtl) for _ in range(2)]
        book = os.path.join(d, "b.epub")
        with zipfile.ZipFile(book, "w") as z:
            z.writestr("META-INF/container.xml", '<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles><rootfile '
                       'full-path="p.opf" media-type="application/oebps-package+xml"/></rootfiles></container>')
            z.writestr("p.opf", '<package xmlns="http://www.idpf.org/2007/opf" version="3.0"><metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:title>I</dc:title>'
                       '<dc:language>%s</dc:language></metadata><manifest>%s</manifest><spine>%s</spine></package>' % (
                           R.choice(["hi", "mr", "ne", "sa", "bn", "ta", "th", "km", "my", "en", "", "x" * 300]),
                           "".join('<item id="c%d" href="c%d.xhtml" media-type="application/xhtml+xml"/>' % (i, i) for i in range(2)),
                           "".join('<itemref idref="c%d"/>' % i for i in range(2))))
            for i in range(2):
                z.writestr("c%d.xhtml" % i, '<html xmlns="http://www.w3.org/1999/xhtml"><head><title>t</title><style>%s</style></head><body>%s</body></html>' % (CSS, bodies[i]))
        size = str(R.choice([8, 10, 14, 14, 20, 38]))
        font = ["--cpfont", family, "--tracking", str(seed % 11 - 5)]  # all steps of the setting
        n1, e = run("xo-render", font + ["--size", size, "--no-png", "--out", d + "/r", "--cache", d + "/c", book])
        faults += [e] if e else [] if "0 failed" in n1 else ["does not open"]
        n2, e = run("xo-render", font + ["--crosspoint", "--interrupt", str(seed), "--no-png", "--size", size, "--out", d + "/i", "--cache", d + "/ic", book], {"XO_LENT": "48000"})
        faults += [e] if e else []
        p1, p2 = (re.search(r"\), (\d+) pages", n) for n in (n1, n2))
        if p1 and p2 and p1[1] != p2[1]:
            faults.append("other pages with stops: %s, %s" % (p1[1], p2[1]))
        _, e = run("xo-check", font + ["--size", size, "--out", d + "/k", book])  # draws each page
        faults += [e] if e else []
        out, e = run("xo-panel", font + ["--places", "--out", d + "/p", book])
        faults += [e] if e else []
        if not e:
            for i, part in enumerate(re.split(r"^C .*$\n?", out, flags=re.M)[1:]):
                text = source_text(bodies[i])
                hidden = "\u00ad\u200b\u200c\u200d"
                seen = [0] * len(text)
                for at, to, word in ((int(x), int(y), w) for x, y, w in re.findall(r"^W (\d+) (\d+) \d (.*)$", part, re.M)):
                    if at == to:
                        continue  # generated text, a repeated header
                    if word.endswith("-") and text[to:to + 1] == "\u00ad":
                        word = word[:-1]  # the line ends at a soft hyphen
                    if any(shapes(c) for c in word) and not broken:
                        plain = lambda t: unicodedata.normalize("NFC", "".join(c for c in t if c not in hidden).casefold())  # Arabic: letters with a separate hamza
                        if plain(text[at:to]) != plain(word) and not plain(word).endswith("\u0915\u094d" + plain(text[at:to])):  # after ::before
                            faults.append("wrong place %d-%d: %s, not %s" % (at, to, ascii(word)[:60], ascii(text[at:to])[:60]))
                            break
                    for c in range(at, min(to, len(text))):
                        seen[c] += 1
                lost = [c for c, n in enumerate(seen) if n == 0 and shapes(text[c]) and not ends_word(text[c])]
                if lost:
                    faults.append("lost letters: %d, first at %d %s" % (len(lost), lost[0], ascii(text[max(0, lost[0] - 6):lost[0] + 6])))
        if faults:
            os.makedirs(o.keep, exist_ok=True)
            shutil.copy(book, os.path.join(o.keep, "%d.epub" % seed))
            if broken:
                shutil.copytree(family, os.path.join(o.keep, "%d-font" % seed), dirs_exist_ok=True)
    finally:
        shutil.rmtree(d, ignore_errors=True)
    return seed, "%s, %s pt%s" % (os.path.basename(family), size, ", damaged font" if broken else ""), faults


bad = 0
with ThreadPoolExecutor(o.jobs) as ex:
    for seed, what, faults in ex.map(one, range(o.first, o.first + o.count)):
        for f in faults:
            bad += 1
            print("   book %d (%s): %s" % (seed, what, f))
print("   %d strange Indic books, %d faults" % (o.count, bad))
sys.exit(1 if bad else 0)

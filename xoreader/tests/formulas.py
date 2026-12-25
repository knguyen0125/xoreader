#!/usr/bin/env python3
"""Formulas (MathML) in one line: the text that shows, and the places of its words.

    tests/formulas.py [--bin FOLDER] [--strange N] [--book OUT.epub]

--strange: N random formulas, also broken ones. They must not stop the engine, must
not lose a letter of the text around them, and must keep the places right.
"""
import argparse, html, os, random, re, subprocess, sys, tempfile, zipfile

root = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
a = argparse.ArgumentParser()
a.add_argument("--bin", default=os.path.join(root, "build", "xo", "bin"))
a.add_argument("--strange", type=int, default=0)
a.add_argument("--seed", type=int, default=1)
a.add_argument("--book")
a.add_argument("--font", default="XO-Bitter")
o = a.parse_args()


def i(s): return "<mi>%s</mi>" % s
def n(s): return "<mn>%s</mn>" % s
def op(s): return "<mo>%s</mo>" % html.escape(s)
def row(*p): return "<mrow>%s</mrow>" % "\n ".join(p)
def e(name, *p, **at): return "<%s%s>%s</%s>" % (name, "".join(' %s="%s"' % kv for kv in at.items()), " ".join(p), name)


CASES = [  # what the book has, what the reader sees
    (e("mfrac", n("1"), n("2")), "1/2"),
    (e("mfrac", row(n("1")), row(n("2"))), "1/2"),
    (e("mfrac", row(i("a"), op("+"), i("b")), row(i("c"))), "(a + b)/c"),
    (e("mfrac", i("a"), row(i("b"), op("-"), n("1"))), "a/(b − 1)"),
    (e("mfrac", e("msub", i("x"), n("1")), e("msup", i("y"), n("2"))), "x1/y2"),
    (e("mfrac", e("mfrac", i("a"), i("b")), i("c")), "(a/b)/c"),
    (e("mfrac", "<mtext>treated units</mtext>", "<mtext>all</mtext>"), "(treated units)/all"),
    (row(e("msub", i("β"), n("1")), i("x"), op("="), op("-"), n("3")), "β1x = −3"),
    (row(i("x"), op("-"), n("3"), op("<"), op("("), op("−"), i("y"), op(")")), "x − 3 < (−y)"),
    (e("msup", row(i("a"), op("+"), i("b")), n("2")), "(a + b)2"),
    (e("msup", row(op("("), i("a"), op("+"), i("b"), op(")")), n("2")), "(a + b)2"),
    (e("msup", i("e"), row(op("-"), i("x"), op("+"), n("1"))), "e−x+1"),
    (e("msup", i("x"), e("msub", i("a"), i("b"))), "xab"),
    (e("msqrt", i("x"), op("+"), n("1")), "√(x + 1)"),
    (e("mroot", i("x"), n("3")), "(x)1/3"),
    (row(e("munderover", op("∑"), row(i("i"), op("="), n("1")), i("n")), e("msub", i("x"), i("i"))), "∑i=1n xi"),
    (row(e("munder", op("lim"), row(i("n"), op("→"), i("∞"))), i("f")), "limn→∞ f"),
    (row(i("E"), op("["), i("Y"), op("|"), i("T"), op("="), n("1"), op("]"), op("+"), i("b")), "E[Y|T = 1] + b"),
    (row(i("f"), op("("), i("x"), op(","), i("y"), op(")")), "f(x, y)"),
    (e("mfenced", i("x"), i("y")), "(x, y)"),
    (e("mfenced", row(i("x"), op("+"), i("y")), open="[", close="]", separators=""), "[x + y]"),
    (row(op("["), e("mtable", *[e("mtr", *[e("mtd", n(v)) for v in r]) for r in ("12", "34")]), op("]")), "[1 2; 3 4]"),
    (row(i("sin"), op("\u2061"), i("x")), "sin x"),
    (row(i("a"), i("mod"), i("b")), "a mod b"),
    (e("mover", i("y"), op("^"), accent="true"), "ŷ"),
    (row(e("mover", i("β"), op("^"), accent="true"), op("="), n("2")), "β̂ = 2"),
    (e("mover", i("x"), op("→"), accent="true"), "x→"),
    (e("mover", row(i("A"), i("T"), i("E")), op("^"), accent="true"), "AT\u0302E"),
    (row(i("a"), op("+"), e("mover", e("msub", i("β"), n("1")), op("^"), accent="true"), op("+"), e("mover", e("msub", i("T"), i("i")), op("˜"), accent="true"), op("+"), i("b")), "a + β\u03021 + T\u0303i + b"),
    (e("mover", row(i("F"), op("("), i("T"), op(")")), op("¯"), accent="true"), "F\u0304(T)"),
    ("<mover><mrow><mi>S</mi><mi>E</mi></mrow><mo>^</mo></mover><mo>=</mo><mn>1</mn>", "ŜE = 1"),
    ("<mover><mrow><mi>T</mi><mi>E</mi></mrow><mo>^</mo></mover><mo>=</mo><mn>1</mn>", "T\u0302E = 1"),
    (e("mover", row(*[i(c) for c in "line"]), op("^"), accent="true"), "line^"),
    (e("msup", e("mover", i("ω"), op("^"), accent="true"), i("s")), "ω\u0302s"),
    (row(e("mover", i("y"), op("¯"), accent="true"), op("+"), e("msup", row(op("|"), op("|")), n("2")), e("mover", e("msub", i("β"), n("1")), op("^"), accent="true"), op("+"),
         e("mover", i("y"), op("¯"), accent="true"), e("mfrac", row(n("1")), row(i("a"), op("+"), i("b")))), "ȳ + ||2β\u03021 + ȳ1/(a + b)"),
    (e("munder", row(*[i(c) for c in "argmin"]), i("β")), "argminβ"),
    (row(*[i(c) for c in "BusinessSize"], op(","), e("msub", i("u"), i("y"))), "BusinessSize, uy"),
    ('<mi>y</mi><mo>=</mo><mtable><mtr><mtd><mn>1</mn></mtd></mtr><mtr><mtd><mn>2</mn></mtd></mtr></mtable>', "y = 12"),
    (row(e("msup", row(op("|"), i("x"), op("|")), n("2")), op("="), i("𝐘"), i("𝛽"), n("𝟏")), "|x|2 = Yβ1"),
    (row(e("mfrac", n("1"), i("n")), e("munder", op("∑"), i("i")), i("x")), "1/n ∑i x"),
    (e("munder", e("munder", row(i("a"), op("+"), i("b")), op("︸")), "<mtext>ATT</mtext>"), "(a + b)ATT"),
    (row("<mn>1</mn>", '<mspace width="4pt"/>', "<mtext>if</mtext>", '<mspace width="4pt"/>', "<mtext>true</mtext>"), "1 if true"),
    ("<semantics>%s<annotation>x^2 no</annotation></semantics>" % row(i("x"), op("="), n("1")), "x = 1"),
    (e("msup", i("f"), op("′")), "f′"),
    (row(e("mfrac", n("1"), n("2")), i("x")), "1/2 x"),
]


def strange(R, deep=0):
    if deep > 24 or R.random() < 0.35:
        return R.choice([i(R.choice(["x", "β", "sin", "", " ", "أ", "é", "é"])), n(R.choice(["1", "3.14", "", "⅓"])), op(R.choice(list("+-=()[]{}|,;∑^¯→⁡︸<") + ["lim", ""])),
                         "<mtext>%s</mtext>" % R.choice([" if ", "", "a b", "x"]), "<mspace/>", "loose", "<br/>", "<annotation>☒</annotation>", "<b>bold</b>"])
    name = R.choice("mrow mfrac msqrt mroot msub msup msubsup munder mover munderover mfenced mtable mtr mtd mstyle mphantom math p ruby span".split())
    at = R.choice(["", "", ' accent="true"', ' open="" close="|" separators=""', ' separators=";,"', ' display="block"', ' style="display:none"', ' style="display:block"', ' mathvariant="bold"'])
    gap = R.choice(["", " ", "\n  "])
    return "<%s%s>%s</%s>" % (name, at, gap.join(strange(R, deep + 1) for _ in range(R.choice([0, 1, 1, 2, 2, 3, 6] if deep < 6 else [1]))), name)


body, wanted = "", []
if o.strange:
    R = random.Random(o.seed)
    for k in range(o.strange):
        if R.random() < 0.3:  # a missing picture: its description can be longer than a page
            body += "<p>%s<img src=\"gone.png\" alt=\"%s\"/>%s</p>\n" % (R.choice(["", "Look "]), "A long description. " * R.choice([1, 5, 60]), R.choice(["", " here"]))
        body += "<p>before%d <math%s>%s</math> after%d %s</p>\n" % (k, R.choice(["", ' display="block"']), "".join(strange(R) for _ in range(R.choice([1, 2, 5, 40]))), k, "word " * R.randrange(20))
        wanted += ["before%d" % k, "after%d" % k]
else:
    for k, (book, reader) in enumerate(CASES):
        body += "<p>n%d <math xmlns=\"http://www.w3.org/1998/Math/MathML\">\n%s\n</math> end</p>\n" % (k, book)
with tempfile.TemporaryDirectory() as d:
    book = o.book or os.path.join(d, "m.epub")
    with zipfile.ZipFile(book, "w") as z:
        z.writestr("META-INF/container.xml", '<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles><rootfile '
                   'full-path="p.opf" media-type="application/oebps-package+xml"/></rootfiles></container>')
        z.writestr("p.opf", '<package xmlns="http://www.idpf.org/2007/opf" version="3.0"><metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:title>M</dc:title>'
                   '<dc:language>en</dc:language></metadata><manifest><item id="c" href="c.xhtml" media-type="application/xhtml+xml"/></manifest>'
                   '<spine><itemref idref="c"/></spine></package>')
        z.writestr("c.xhtml", '<html xmlns="http://www.w3.org/1999/xhtml"><head><title>t</title></head><body>%s</body></html>' % body)
    p = subprocess.run([os.path.join(o.bin, "xo-panel"), "--cpfont", os.path.join(root, "out", "fonts", o.font), "--places", "--out", d, book], capture_output=True)
    shown = " ".join(re.findall(r"^R (.*)$", p.stdout.decode("utf8", "replace"), re.M))
    words = re.findall(r"^W \d+ \d+ \d (.*)$", p.stdout.decode("utf8", "replace"), re.M)
    places = subprocess.run([sys.executable, "-I", os.path.join(root, "tests", "places.py"), book, "--formulas"], input=p.stdout, capture_output=True).stdout.decode()
bad = 0
if p.returncode != 0:
    print("   formulas: xo-panel stopped (%d): %s" % (p.returncode, p.stderr.decode("utf8", "replace")[-400:]))
    bad += 1
if o.strange:
    have = set(words)
    lost = [w for w in wanted if w not in have and w not in shown]
    bad += len(lost)
    print("   strange formulas: %d, %d words around them lost %s" % (o.strange, len(lost), lost[:3]))
else:
    for k, (_, reader) in enumerate(CASES):
        m = re.search(r"n%d (.*?) ?end(?=n| n|$)" % k, shown)
        got = re.sub(r"[-]", lambda c: str((ord(c.group()) - 0xEB00) % 10), m[1]) if m else "nothing"
        if re.sub(r"\s", "", got) != re.sub(r"\s", "", reader):
            bad += 1
            print("   formula %d: %r, wanted %r" % (k, got, reader))
wrong = re.search(r"(\d+) wrong", places)
print("   formulas: %d wrong, %s places wrong" % (bad, wrong[1] if wrong else "?"))
if not wrong or wrong[1] != "0":
    print("\n".join(line for line in places.split("\n") if " text" not in line)[-900:])
sys.exit(1 if bad or wrong is None or wrong[1] != "0" else 0)

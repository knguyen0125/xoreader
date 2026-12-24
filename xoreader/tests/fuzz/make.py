#!/usr/bin/env python3
"""Makes books that nobody expects: random structure, CSS, scripts, packages and damage.

    make.py SEED OUT.epub [--damage]

The same seed gives the same book. Every ordinary word is counted (qaaaa,
qaaab, ...), so tests/fuzz/run.py finds words that are lost. --damage: bytes
of the files or of the ZIP are changed, too; then only crashes and endless
work are faults. All texts are made here.
"""
import io, random, re, struct, sys, zipfile, zlib

seed, out = int(sys.argv[1]), sys.argv[2]
damage = "--damage" in sys.argv
R = random.Random(seed)
count = 0

OTHER = ["1\u20442", "13\u204416 7", "\ufb01n 3\u2044", "e\u0302\u0323 o\u031b\u0300 x\u0304\u0301\u0302 \u0301a", "\u1112\u1161\u11ab\u1100\u116e\u11a8 \u304b\u3099", "العربية نص طويل جدا", "עברית מימין לשמאל", "ภาษาไทยไม่มีช่องว่างระหว่างคำ", "हिन्दी पाठ क्षत्रिय", "漢字仮名交じり文の長い段落です。", "한국어 문장입니다",
         "👩‍👩‍👧‍👦 👍🏽 🇻🇳", "Z̸̢̛͉̱͎̐̌a̷̛̖̭͗̈́l̶̢̛̗̏g̵̛̳̈o̴̢̎", "\u00ad\u200b\u2060\ufeff", "\ue000\ue001\uf000\uf8ff\ueb00\ueb05", "\u202eabc\u202c", "Ậ Ế Ở ữ ỵ",
         "½ ¾ ⅞ № ℃ ∑ ∫ √ ≠", "…—–‒―", "\u00a0\u00a0\u00a0\u00a0", "ﬁ ﬂ ﬃ", "𝔘𝔫𝔦𝔠𝔬𝔡𝔢", "\u3000", "a\u0301\u0302\u0303\u0304\u0305"]
LENGTHS = ["0", "1px", "-1px", "3em", "-3em", "40em", "-40em", "50%", "-50%", "150%", "9999px", "-9999px", "1e9px", "0.0001em", "10vw", "100vh",
           "auto", "inherit", "calc(100% - 2em)", "2rem", "12pt", "3cm", "5", "px", "NaNpx", "1.5"]
PROPS = {
    "margin": lambda: " ".join(R.choice(LENGTHS) for _ in range(R.randint(1, 5))), "margin-left": lambda: R.choice(LENGTHS),
    "margin-right": lambda: R.choice(LENGTHS), "margin-top": lambda: R.choice(LENGTHS), "padding": lambda: R.choice(LENGTHS),
    "padding-left": lambda: R.choice(LENGTHS), "text-indent": lambda: R.choice(LENGTHS), "width": lambda: R.choice(LENGTHS),
    "max-width": lambda: R.choice(LENGTHS), "height": lambda: R.choice(LENGTHS),
    "font-size": lambda: R.choice(["0", "1px", "5px", "50%", "300%", "9999px", "12em", "0.1em", "smaller", "larger", "xx-large", "xx-small", "-2em", "1.2rem"]),
    "line-height": lambda: R.choice(["0", "0.1", "0.8", "1", "3", "20", "normal", "10px", "200%", "-1", "9999px", "1e6"]),
    "float": lambda: R.choice(["left", "right", "none"]), "clear": lambda: R.choice(["both", "left"]),
    "display": lambda: R.choice(["block", "inline", "inline-block", "table", "table-cell", "table-row", "list-item", "flex", "grid", "run-in"]),
    "text-align": lambda: R.choice(["left", "right", "center", "justify", "start", "end", "initial", "inherit", "unset"]),
    "font-family": lambda: R.choice(["monospace", "serif", "Courier New, monospace", "inherit", "initial"]),
    "white-space": lambda: R.choice(["pre", "nowrap", "pre-wrap", "pre-line", "normal"]), "letter-spacing": lambda: R.choice(["1em", "-1em", "0.1em", "5px", "99em"]),
    "word-spacing": lambda: R.choice(["1em", "-1em"]), "text-transform": lambda: R.choice(["uppercase", "capitalize", "lowercase"]),
    "font-variant": lambda: R.choice(["small-caps", "normal"]), "font-style": lambda: "italic", "font-weight": lambda: R.choice(["bold", "100", "900", "bolder"]),
    "vertical-align": lambda: R.choice(["super", "sub", "top", "middle", "5em", "-5em", "50%"]), "position": lambda: R.choice(["absolute", "relative", "fixed"]),
    "page-break-before": lambda: R.choice(["always", "avoid"]), "page-break-after": lambda: R.choice(["always", "avoid"]),
    "page-break-inside": lambda: "avoid", "orphans": lambda: R.choice(["0", "2", "99", "-1"]), "widows": lambda: R.choice(["0", "2", "99", "-1"]),
    "border": lambda: R.choice(["1px solid", "30px solid", "9999px solid black", "thin dotted red", "0 none"]), "border-left": lambda: "5px solid",
    "list-style-type": lambda: R.choice(["none", "square", "decimal", "upper-roman", "lower-alpha", "hebrew"]), "list-style-position": lambda: "inside",
    "text-decoration": lambda: R.choice(["underline", "line-through", "underline overline"]), "direction": lambda: R.choice(["rtl", "ltr"]),
    "border-collapse": lambda: "collapse", "border-spacing": lambda: R.choice(LENGTHS), "column-count": lambda: "3", "background": lambda: "url(x.png) red",
    "hyphens": lambda: R.choice(["none", "auto", "manual"]), "quotes": lambda: R.choice(["none", "auto"]), "min-height": lambda: R.choice(["98vh", "calc(98vh - 3em)", "0"]),
    "flex-direction": lambda: "column", "justify-content": lambda: "center", "align-items": lambda: "center", "margin-bottom": lambda: R.choice(LENGTHS),
    "font": lambda: R.choice(["bold 3em/0.2 serif", "1em/1 monospace", "italic", "0/0 a", "12px"]), "transform": lambda: "rotate(90deg)",
}


def word():
    global count
    n, w = count, ""
    count += 1
    for _ in range(4):
        w = "abcdefghijklmnoprstuvwyz"[n % 24] + w
        n //= 24
    return "q" + w  # no other word has a q


def cls():
    return "" if R.random() < 0.35 else ' class="%s"' % " ".join("c%d" % R.randrange(14) for _ in range(R.randint(1, 2)))


def style():
    if R.random() < 0.85:
        return ""
    return ' style="%s"' % declarations(R.randint(1, 3)).replace('"', "'")


def declarations(n):
    return "; ".join("%s: %s%s" % (p, PROPS[p](), " !important" if R.random() < 0.05 else "") for p in R.sample(sorted(PROPS), n))


def inline(depth=0):
    k = R.random()
    if k < 0.62 or depth > 6:
        return " ".join(word() for _ in range(R.choice([1, 1, 2, 5, 12, 30])))
    if k < 0.69:
        return R.choice(OTHER)
    if k < 0.71:
        return R.choice(["<br/>", "<br/><br/>", "<br/>" * 40])
    if k < 0.75:
        return '<img src="%s"%s%s alt="%s"/>' % (R.choice(["i0.png", "i1.png", "i2.png", "i3.gif", "gone.png", "", "../x.jpg", "c0.xhtml"]), cls(), style(), "A picture")
    if k < 0.76:
        return "<ruby>%s<rt>%s</rt>%s</ruby>" % (word(), " ".join(word() for _ in range(R.choice([0, 1, 1, 3, 20]))), R.choice(["", word(), "%s<rt>%s</rt>" % (word(), word())]))
    if k < 0.77:
        return '<a href="%s">%s</a>' % (R.choice(["c0.xhtml", "#n1", "c0.xhtml#n2", "http://example.com", "", "%zz", "c9.xhtml#x"]), inline(depth + 1))
    if k < 0.78:
        return "".join(word() for _ in range(R.choice([4, 40, 300])))  # a very long word
    t = R.choice(["span", "i", "b", "em", "strong", "sup", "sub", "small", "big", "code", "u", "s", "q", "cite", "abbr", "ruby", "font", "tt", "x-unknown"])
    return "<%s%s%s>%s</%s>" % (t, cls(), style(), " ".join(inline(depth + 1) for _ in range(R.randint(0, 3))), t)


def paragraph():
    return " ".join(inline() for _ in range(R.choice([0, 1, 1, 2, 4, 8, 25])))


def block(depth=0):
    k = R.random()
    ident = ' id="n%d"' % R.randrange(5) if R.random() < 0.1 else ""
    if k < 0.45 or depth > 12:
        return "<p%s%s%s>%s</p>" % (ident, cls(), style(), paragraph())
    if k < 0.52:
        h = "h%d" % R.randint(1, 6)
        return "<%s%s%s>%s</%s>" % (h, ident, cls(), inline(), h)
    if k < 0.60:
        t = R.choice(["ul", "ol"])
        items = "".join("<li%s%s>%s</li>" % (cls(), style(), R.choice([paragraph, lambda: block(depth + 1)])()) for _ in range(R.choice([0, 1, 3, 15])))
        return "<%s%s%s>%s</%s>" % (t, cls(), R.choice(["", ' start="99998"', ' start="-5"', ' start="x"']) if t == "ol" else "", items, t)
    if k < 0.68:
        return table(depth)
    if k < 0.72:
        return "<pre%s>%s</pre>" % (cls(), "\n".join(R.choice(["", "\t", "    " * 9]) + inline(9) for _ in range(R.choice([1, 5, 60]))))
    if k < 0.75:
        return R.choice(["<hr/>", "<p></p>", "<div></div>", "<p>&#160;</p>" * 5, "<!-- a comment -->", "<svg xmlns='http://www.w3.org/2000/svg'><text>x</text></svg>",
                         "<math xmlns='http://www.w3.org/1998/Math/MathML'><mi>x</mi></math>", "<video src='x'></video>", "<style>p { color: red }</style>"])
    if k < 0.77:
        return "<dl>" + "".join("<dt>%s</dt><dd>%s</dd>" % (inline(), paragraph()) for _ in range(3)) + "</dl>"
    if k < 0.79:
        return paragraph()  # text without a block
    t = R.choice(["div", "section", "blockquote", "aside", "figure", "article", "center", "header"])
    return "<%s%s%s%s>%s</%s>" % (t, ident, cls(), style(), "".join(block(depth + 1) for _ in range(R.randint(0, 4))), t)


def table(depth):
    rows = []
    cols = R.choice([1, 2, 3, 4, 7, 20])
    for _ in range(R.choice([0, 1, 3, 12])):
        cells = []
        for _ in range(R.randint(0, cols)):
            span = R.choice(["", "", "", ' colspan="2"', ' rowspan="3"', ' colspan="0"', ' colspan="999"', ' rowspan="999"', ' colspan="-1"'])
            cells.append("<%s%s%s%s>%s</%s>" % ("td", span, cls(), style(), block(depth + 1) if R.random() < 0.15 and depth < 6 else inline(4), "td"))
        rows.append("<tr%s>%s</tr>" % (cls(), "".join(cells)))
    head = "<thead><tr><th>%s</th></tr></thead>" % inline(5) if R.random() < 0.3 else ""
    colgroup = "<colgroup>%s</colgroup>" % ("<col width='%s'/>" % R.choice(LENGTHS) * R.randint(1, 5)) if R.random() < 0.2 else ""
    return "<table%s%s>%s%s%s</table>" % (cls(), style(), colgroup, head, "".join(rows))


def stylesheet():
    css = []
    for k in range(14):
        sel = ".c%d%s" % (k, R.choice(["", "", "", ":first-child", "::first-letter", "::before", "::after", " p", " > *", " + p", ":not(.c1)", ":nth-child(2n+1)", "[id]", ", td"]))
        body = declarations(R.randint(1, 5))
        if "before" in sel or "after" in sel:
            body += "; content: %s" % R.choice(['"* "', '"\\201C"', "counter(x)", "open-quote", '"' + "x" * 300 + '"', "attr(id)", "none"])
        if "first-letter" in sel:
            body += "; float: left; font-size: %s" % R.choice(["3em", "0.1em", "40em"])
        css.append("%s { %s }" % (sel, body))
    if R.random() < 0.3:
        css.insert(R.randrange(len(css)), R.choice(["}", "{", "@media screen {", "/* open", "@import 's.css';", "@font-face { src: url(x) }", "a { b: 'x", "@page { margin: 5em }", "\\",
                                                    "p" + " p" * 200 + " { color: red }"]))
    if R.random() < 0.15:
        css += [".k%d .m%d { margin: %dpx }" % (i, i % 50, i % 9) for i in range(R.choice([500, 4000]))]
    if R.random() < 0.3:
        css.append("body { %s }" % declarations(R.randint(1, 3)))
    return "\n".join(css)


def png(w, h, gray=True):
    raw = b"".join(b"\0" + bytes((x * 7 + y * 3) & 255 for x in range(w)) for y in range(h))
    part = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    return b"\x89PNG\r\n\x1a\n" + part(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 0, 0, 0, 0)) + part(b"IDAT", zlib.compress(raw)) + part(b"IEND", b"")


def chapter():
    body = "\n".join(block() for _ in range(R.choice([0, 1, 3, 10, 40])))
    if R.random() < 0.08:
        n = R.choice([20, 100, 400])
        body += "<div>" * n + "<p>%s</p>" % paragraph() + "</div>" * n
    head = R.choice(['<?xml version="1.0" encoding="utf-8"?>\n', "", '<?xml version="1.0"?>\n<!DOCTYPE html>\n',
                     '<!DOCTYPE html PUBLIC "-//W3C//DTD XHTML 1.1//EN" "http://www.w3.org/TR/xhtml11/DTD/xhtml11.dtd">\n'])
    s = head + ('<html xmlns="http://www.w3.org/1999/xhtml"><head><title>T</title><link rel="stylesheet" type="text/css" href="s.css"/>%s</head><body%s>%s</body></html>'
                % ("<style>%s</style>" % stylesheet() if R.random() < 0.2 else "", cls(), body))
    if R.random() < 0.1:
        s = "\ufeff" + s
    return s.encode("utf-8", "surrogatepass")


def main():
    n = R.choice([1, 1, 2, 4])
    files = [("META-INF/container.xml", b'<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles>'
              b'<rootfile full-path="c.opf" media-type="application/oebps-package+xml"/></rootfiles></container>'), ("s.css", stylesheet().encode())]
    items, spine = "", ""
    for k in range(n):
        files.append(("c%d.xhtml" % k, chapter()))
        items += '<item id="c%d" href="c%d.xhtml" media-type="application/xhtml+xml"/>' % (k, k)
        spine += '<itemref idref="c%d"/>' % k
    for k, (w, h) in enumerate([(12, 14), (R.choice([1, 700, 3000]), R.choice([1, 5, 900])), (60, 60)]):
        files.append(("i%d.png" % k, png(w, h)))
        items += '<item id="i%d" href="i%d.png" media-type="image/png"/>' % (k, k)
    files.append(("i3.gif", b"GIF89a\x01\x00\x01\x00\x80\x00\x00\x00\x00\x00\xff\xff\xff,\x00\x00\x00\x00\x01\x00\x01\x00\x00\x02\x02D\x01\x00;"))
    files.append(("c.opf", ('<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="u"><metadata xmlns:dc="http://purl.org/dc/elements/1.1/">'
                            '<dc:identifier id="u">fuzz-%d</dc:identifier><dc:title>Fuzz %d</dc:title><dc:language>%s</dc:language></metadata><manifest>%s'
                            '<item id="css" href="s.css" media-type="text/css"/></manifest><spine>%s</spine></package>'
                            % (seed, seed, R.choice(["en", "vi", "ar", "", "zz-ZZ", "ja"]), items, spine)).encode()))
    if damage:
        for _ in range(R.randint(1, 3)):
            k = R.randrange(len(files))
            files[k] = (files[k][0], harm(files[k][1]))
    b = io.BytesIO()
    with zipfile.ZipFile(b, "w") as z:
        z.writestr("mimetype", "application/epub+zip")
        for name, data in files:
            info = zipfile.ZipInfo(name, (1980, 1, 1, 0, 0, 0))
            info.compress_type = R.choice([zipfile.ZIP_DEFLATED, zipfile.ZIP_DEFLATED, zipfile.ZIP_STORED])
            z.writestr(info, data)
    data = b.getvalue()
    if damage and R.random() < 0.4:
        data = harm(data)
    open(out, "wb").write(data)


def harm(data):
    data = bytearray(data)
    if not data:
        return bytes(data)
    k = R.random()
    a, n = R.randrange(len(data)), R.choice([1, 4, 50, 2000])
    if k < 0.35:
        for _ in range(R.choice([1, 5, 60])):
            data[R.randrange(len(data))] = R.randrange(256)
    elif k < 0.55:
        del data[a:a + n]
    elif k < 0.7:
        del data[a:]
    elif k < 0.85:
        data[a:a] = data[a:a + n] * R.choice([1, 3, 30])
    elif k < 0.93:
        data[a:a + n] = bytes(R.randrange(256) for _ in range(n))
    else:
        data[a:a + 4] = b"\xff\xff\xff\xff"
    return bytes(data)


main()

#!/usr/bin/env python3
"""Builds se-probe.epub: a small book in Standard Ebooks markup, for checks
of how an engine applies SE CSS.

The markup follows the SE "compatible" build: epub:type values are also
classes (epub-type-contains-word-...). core.css is Standard Ebooks' file
(Standard Ebooks releases its ebook files under CC0). local.css holds the
rules this book uses, as in an SE local.css. The text is written for this
probe. Each paragraph starts with a unique marker word that the checks find.

Usage: make_probe_epub.py OUTPUT.epub
"""
import sys
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent

LOCAL_CSS = """@charset "utf-8";

table.grid td{
	border: 1px solid;
}

@namespace epub "http://www.idpf.org/2007/ops";

.epub-type-contains-word-z3998-song p{
	text-align: left;
	text-indent: 0;
}

.epub-type-contains-word-z3998-song p > span{
	display: block;
	padding-left: 1em;
	text-indent: -1em;
}

.epub-type-contains-word-z3998-song p > span + br{
	display: none;
}

.epub-type-contains-word-z3998-salutation + p{
	text-indent: 0;
}

p.epub-type-contains-word-z3998-salutation{
	font-variant: small-caps;
}

.epub-type-contains-word-z3998-signature{
	font-variant: small-caps;
}

footer{
	margin-top: 1em;
	text-align: right;
}

section.epub-type-contains-word-titlepage h1,
section.epub-type-contains-word-titlepage p{
	left: -999em;
	position: absolute;
}
"""

def page(title, body):
    return f"""<?xml version="1.0" encoding="utf-8"?>
<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops" epub:prefix="z3998: http://www.daisy.org/z3998/2012/vocab/structure/, se: https://standardebooks.org/vocab/1.0" xml:lang="en-US">
	<head>
		<title>{title}</title>
		<link href="../css/core.css" rel="stylesheet" type="text/css"/>
		<link href="../css/local.css" rel="stylesheet" type="text/css"/>
	</head>
	<body epub:type="bodymatter z3998:fiction">
{body}
	</body>
</html>
"""

TITLEPAGE = page("Titlepage", """		<section class="epub-type-contains-word-titlepage" id="titlepage" epub:type="titlepage">
			<h1 epub:type="title">Probetitle Book</h1>
			<p>By <b epub:type="z3998:author z3998:personal-name">Probeauthor Name</b>.</p>
		</section>""")

CHAPTER = page("I", """		<section id="chapter-1" epub:type="chapter">
			<hgroup class="has-h2">
				<h2 epub:type="z3998:roman">I</h2>
				<p epub:type="title">Quietsubtitle Evening</p>
			</hgroup>
			<p>Alphaword begins the first paragraph after the chapter title. Standard Ebooks gives this paragraph no indent, because a heading already marks its start, and the text runs on long enough to wrap.</p>
			<p>Bravoword begins the second paragraph, which takes a first-line indent of one em. It holds <i>Italicword text</i> and <i>a <em>Nestedword</em> emphasis</i>, and the name <b>Charlieword Smith</b>, which Standard Ebooks sets in small caps at regular weight.</p>
			<hr/>
			<p>Deltaword begins after a scene break, so it has no indent either.</p>
			<blockquote class="epub-type-contains-word-z3998-song" epub:type="z3998:song">
				<p class="first-child">
					<span>Echoone line one of the song,</span>
					<br/>
					<span>Echotwo line two of the song,</span>
					<br/>
					<span>Echothree line three, which runs long enough to wrap onto a second line in this block,</span>
					<br/>
					<span>Echofour line four.</span>
				</p>
			</blockquote>
			<p>Foxtrotword continues the prose after the song, in 1814.</p>
			<ol>
				<li>
					<p>Limaword is the first item.</p>
				</li>
				<li>
					<p>Mikeword is the second item.</p>
				</li>
			</ol>
			<table class="grid">
				<tbody>
					<tr>
						<td>Novemberword</td>
						<td>Oscarword speaks.</td>
					</tr>
				</tbody>
			</table>
		</section>""")

LETTER = page("II", """		<section id="chapter-2" epub:type="chapter">
			<h2 epub:type="z3998:roman">II</h2>
			<blockquote class="epub-type-contains-word-z3998-letter" epub:type="z3998:letter">
				<p class="epub-type-contains-word-z3998-salutation" epub:type="z3998:salutation">Dear Golfword,</p>
				<p>Hotelword is the first paragraph after the salutation, which Standard Ebooks sets without an indent.</p>
				<footer>
					<p class="epub-type-contains-word-z3998-signature" epub:type="z3998:signature">Indiaword Juliet</p>
				</footer>
			</blockquote>
		</section>""")

OPF = """<?xml version="1.0" encoding="utf-8"?>
<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="uid" xml:lang="en-US">
	<metadata xmlns:dc="http://purl.org/dc/elements/1.1/">
		<dc:identifier id="uid">urn:xoreader:se-probe</dc:identifier>
		<dc:title>SE Probe</dc:title>
		<dc:creator>XOReader</dc:creator>
		<dc:language>en-US</dc:language>
		<meta property="dcterms:modified">2026-12-20T00:00:00Z</meta>
	</metadata>
	<manifest>
		<item href="css/core.css" id="core.css" media-type="text/css"/>
		<item href="css/local.css" id="local.css" media-type="text/css"/>
		<item href="text/titlepage.xhtml" id="titlepage.xhtml" media-type="application/xhtml+xml"/>
		<item href="text/chapter-1.xhtml" id="chapter-1.xhtml" media-type="application/xhtml+xml"/>
		<item href="text/chapter-2.xhtml" id="chapter-2.xhtml" media-type="application/xhtml+xml"/>
		<item href="toc.xhtml" id="toc.xhtml" media-type="application/xhtml+xml" properties="nav"/>
	</manifest>
	<spine>
		<itemref idref="titlepage.xhtml"/>
		<itemref idref="chapter-1.xhtml"/>
		<itemref idref="chapter-2.xhtml"/>
	</spine>
</package>
"""

NAV = """<?xml version="1.0" encoding="utf-8"?>
<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops" xml:lang="en-US">
	<head><title>Table of Contents</title></head>
	<body>
		<nav epub:type="toc" id="toc">
			<ol>
				<li><a href="text/titlepage.xhtml">Titlepage</a></li>
				<li><a href="text/chapter-1.xhtml">I</a></li>
				<li><a href="text/chapter-2.xhtml">II</a></li>
			</ol>
		</nav>
	</body>
</html>
"""

CONTAINER = """<?xml version="1.0" encoding="utf-8"?>
<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">
	<rootfiles>
		<rootfile full-path="epub/content.opf" media-type="application/oebps-package+xml"/>
	</rootfiles>
</container>
"""


def main():
    out = Path(sys.argv[1])
    out.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(out, "w") as z:
        z.writestr(zipfile.ZipInfo("mimetype"), "application/epub+zip", compress_type=zipfile.ZIP_STORED)
        files = {
            "META-INF/container.xml": CONTAINER,
            "epub/content.opf": OPF,
            "epub/toc.xhtml": NAV,
            "epub/css/core.css": (HERE / "epub" / "core.css").read_text(encoding="utf-8"),
            "epub/css/local.css": LOCAL_CSS,
            "epub/text/titlepage.xhtml": TITLEPAGE,
            "epub/text/chapter-1.xhtml": CHAPTER,
            "epub/text/chapter-2.xhtml": LETTER,
        }
        for name, text in files.items():
            z.writestr(name, text, compress_type=zipfile.ZIP_DEFLATED)
    print(f"wrote {out}")


if __name__ == "__main__":
    main()

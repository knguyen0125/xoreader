#!/usr/bin/env python3
"""Makes css21.epub: one chapter for each part of CSS 2.1 that the engine
supports beyond the Standard Ebooks feature book. test.sh renders it and
compares the pages with tests/golden.

    make.py OUT.epub

Each case starts with an "Expected" line, so that a person can check a page.
The same bytes each time.
"""
import sys
import zipfile

CHAPTERS = {}  # name: (css, body)

CHAPTERS["white-space"] = ("""
.wrap { white-space: pre-wrap } .line { white-space: pre-line } .no { white-space: nowrap }
""", """
<p class="x">Expected: four lines of code, with their indents.</p>
<pre>def add(a, b):
    total = a + b
    if total:
        return total
</pre>
<p class="x">Expected: an empty line in the middle; tabs are 4 spaces wide.</p>
<pre>
one
\ttwo\tthree

a\tb
</pre>
<p class="x">Expected: a long line of code wraps; no word is stretched.</p>
<pre><code>SELECT <b>name</b>, address FROM customers WHERE country = 'Portugal' ORDER BY name;
COMMIT;</code></pre>
<p class="x">Expected: “A   B” with three spaces, then a new line.</p>
<p class="wrap">A   B
new line</p>
<p class="x">Expected: “A B” with one space, then a new line.</p>
<p class="line">A   B
new line</p>
<p class="x">Expected: “not divided” is never divided.</p>
<p>A line of text that is long enough for <span class="no">not divided</span> to come to the end of it, and again: long <span class="no">not divided</span> text, and more <span class="no">not divided</span> text.</p>
<p class="x">Expected: no empty lines between these two paragraphs.</p>
<div class="wrap">
  <p>First paragraph.</p>

  <p>Second paragraph.</p>
</div>
""")

def fill(times):
    return "<p>" + "This is text that fills the page, so that the next part comes near its end. " * times + "</p>"


CHAPTERS["page-breaks"] = ("""
.new { page-break-before: always } .end { page-break-after: always } .whole { page-break-inside: avoid; margin: 1em 0 }
.top { page-break-before: always; margin-top: 4em } .near { page-break-before: avoid }
""", """
<p class="x">Expected: the heading is on the next page, above its text.</p>""" + fill(6) + """
<h3>A heading stays with its text</h3>
<p>The first paragraph below the heading. It is long enough for three lines, so it can be divided.</p>
<p class="x">Expected: the next block is whole, on one page.</p>""" + fill(3) + """
<div class="whole"><p>One.</p><p>Two.</p><p>Three.</p><p>Four.</p><p>Five.</p><p>Six, the last line of the block.</p></div>
<p class="new">Expected: this paragraph starts a page.</p>
<p class="end">Expected: the page ends here.</p>
<p>Expected: this paragraph starts a page.</p>
<h3 class="top">Expected: a new page, with a margin of 4 em at its top</h3>
<p>Text.</p>""" + fill(6) + """<p>Expected: this line is with the next one.</p><p class="near">Expected: this line is with the one before.</p>
<h2>Two headings</h2>
<h3>stay together</h3>
""" + fill(2))

BASE = """
body { text-align: justify } p { margin: 0; text-indent: 1em } p.x { margin: 1em 0 .3em 0; text-indent: 0; font-style: italic; text-align: left }
"""


def main():
    entries = [("META-INF/container.xml",
                '<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles>'
                '<rootfile full-path="c.opf" media-type="application/oebps-package+xml"/></rootfiles></container>')]
    items, spine = [], []
    for name, (css, body) in CHAPTERS.items():
        entries.append((name + ".xhtml",
                        '<?xml version="1.0" encoding="utf-8"?>\n<html xmlns="http://www.w3.org/1999/xhtml"><head><title>%s</title>'
                        '<style>%s%s</style></head><body>%s</body></html>' % (name, BASE, css, body)))
        items.append('<item id="%s" href="%s.xhtml" media-type="application/xhtml+xml"/>' % (name, name))
        spine.append('<itemref idref="%s"/>' % name)
    entries.append(("c.opf",
                    '<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="u"><metadata '
                    'xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:identifier id="u">css21</dc:identifier><dc:title>CSS 2.1</dc:title>'
                    '<dc:language>en</dc:language></metadata><manifest>%s</manifest><spine>%s</spine></package>'
                    % ("".join(items), "".join(spine))))
    with zipfile.ZipFile(sys.argv[1], "w") as z:
        z.writestr(zipfile.ZipInfo("mimetype", (1980, 1, 1, 0, 0, 0)), "application/epub+zip")
        for name, text in entries:
            z.writestr(zipfile.ZipInfo(name, (1980, 1, 1, 0, 0, 0)), text.encode())


main()

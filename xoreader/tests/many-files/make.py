#!/usr/bin/env python3
"""Makes an EPUB with many files, for test.sh: 130 chapters, 240 images, an
endnotes file and a table of contents with long titles. On the X4, the lists
of such a book once took 60 KB: notes did not open and layouts were slow.

    make.py OUT.epub [CHAPTERS IMAGES]     (default: 130 240)

The same bytes each time. The text is generated: short words with Vietnamese
letters, so that a page has many runs and much page data.
"""
import random, struct, sys, zipfile, zlib

CHAPTERS, IMAGES = (int(n) for n in sys.argv[2:4]) if len(sys.argv) > 3 else (130, 240)
WORDS = "một người đường trời những được Đông tướng quân nghĩa thành nước việc không rằng cũng với trước ngựa đến".split()
rnd = random.Random(7)


def png(n):
    w, h = 64, 48
    rows = b"".join(b"\0" + bytes((x * n + y * 5) & 255 for x in range(w)) for y in range(h))
    part = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    head = part(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 0, 0, 0, 0))
    return b"\x89PNG\r\n\x1a\n" + head + part(b"IDAT", zlib.compress(rows)) + part(b"IEND", b"")


def words(n):
    return " ".join(rnd.choice(WORDS) for _ in range(n))


def page(title, body):
    return ('<?xml version="1.0" encoding="utf-8"?>\n<html xmlns="http://www.w3.org/1999/xhtml" '
            'xmlns:epub="http://www.idpf.org/2007/ops"><head><title>%s</title>'
            '<link rel="stylesheet" href="../css/book.css"/></head><body>%s</body></html>' % (title, body))


files, items, spine, toc, notes = [], [], [], [], []
for i in range(IMAGES):
    files.append(("epub/images/illustration-number-%03d.png" % i, png(i + 1)))
    items.append('<item id="illustration-number-%03d.png" href="images/illustration-number-%03d.png" media-type="image/png"/>' % (i, i))
for c in range(1, CHAPTERS + 1):
    title = "Chapter %d: %s" % (c, words(16))
    ref = '<a href="endnotes.xhtml#note-%d" id="noteref-%d" epub:type="noteref">%d</a>' % (c, c, c)
    body = "<h2>%s</h2><p>%s.%s %s.</p>" % (title, words(60), ref, words(200))
    for k in range(IMAGES * (c - 1) // CHAPTERS, IMAGES * c // CHAPTERS):
        body += '<figure><img alt="" src="../images/illustration-number-%03d.png"/></figure><p><i>%s</i> <b>%s</b> %s.</p>' % (
            k, words(6), words(6), words(80))
    files.append(("epub/text/chapter-%d.xhtml" % c, page(title, body).encode()))
    items.append('<item id="chapter-%d.xhtml" href="text/chapter-%d.xhtml" media-type="application/xhtml+xml"/>' % (c, c))
    spine.append('<itemref idref="chapter-%d.xhtml"/>' % c)
    toc.append('<li><a href="text/chapter-%d.xhtml">%s</a></li>' % (c, title))
    notes.append('<li id="note-%d" epub:type="endnote"><p>%s. <a href="chapter-%d.xhtml#noteref-%d" epub:type="backlink">↩</a></p></li>'
                 % (c, words(25), c, c))
files.append(("epub/text/endnotes.xhtml", page("Notes", '<section epub:type="endnotes"><h2>Notes</h2><ol>%s</ol></section>' % "".join(notes)).encode()))
files.append(("epub/css/book.css", b"p { margin: 0; text-indent: 1em; text-align: justify }\nfigure { margin: 1em 0; text-align: center }\n"))
files.append(("epub/toc.xhtml", page("Contents", '<nav epub:type="toc"><ol>%s</ol></nav>' % "".join(toc)).encode()))
items += ['<item id="endnotes.xhtml" href="text/endnotes.xhtml" media-type="application/xhtml+xml"/>',
          '<item id="book.css" href="css/book.css" media-type="text/css"/>',
          '<item id="toc.xhtml" href="toc.xhtml" media-type="application/xhtml+xml" properties="nav"/>',
          # Not in the ZIP file: the book must still open.
          '<item id="missing.xhtml" href="text/missing.xhtml" media-type="application/xhtml+xml"/>']
spine.append('<itemref idref="endnotes.xhtml"/>')
files.append(("epub/content.opf", ('<?xml version="1.0" encoding="utf-8"?>\n<package xmlns="http://www.idpf.org/2007/opf" version="3.0" '
              'unique-identifier="uid"><metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:identifier id="uid">many-files</dc:identifier>'
              '<dc:title>Many Files</dc:title><dc:language>vi</dc:language></metadata><manifest>%s</manifest><spine>%s</spine></package>'
              % ("".join(items), "".join(spine))).encode()))
files.append(("META-INF/container.xml", b'<?xml version="1.0"?><container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">'
              b'<rootfiles><rootfile full-path="epub/content.opf" media-type="application/oebps-package+xml"/></rootfiles></container>'))
with zipfile.ZipFile(sys.argv[1], "w") as z:
    z.writestr(zipfile.ZipInfo("mimetype", (1980, 1, 1, 0, 0, 0)), "application/epub+zip")
    for name, data in files:
        info = zipfile.ZipInfo(name, (1980, 1, 1, 0, 0, 0))
        info.compress_type = zipfile.ZIP_DEFLATED
        z.writestr(info, data)

#!/usr/bin/env python3
"""Makes a small book with every kind of drop cap, to look at on the X4.

    make.py OUT.epub

Each page starts with an "Expected" line. All texts are written for this
book. The same bytes each time.
"""
import sys
import zipfile

CSS = """
body { text-align: justify }
p { margin: 0; text-indent: 1.5em }
h1 { font-size: 1.4em; text-align: center; margin: 1em 0 }
.x { text-indent: 0; font-style: italic; text-align: left; margin: 1em 0 .6em 0; font-size: .8em }
.d { text-indent: 0 }
.d::first-letter { float: left; font-size: 3em; line-height: .8; padding-right: .08em }
.s { float: left; font-size: 3.2em; line-height: .8 }
.c { font-variant: small-caps }
.q { margin: 0 2em }
"""

GOES_ON = ("The lamp on the table was still warm, and the rain moved slowly over the roof. Nobody in the house had slept, "
           "and nobody said so. A chair stood in the wrong place. ")
VIET = ("trên bàn vẫn còn ấm, và mưa đi chậm qua mái nhà. Không ai trong nhà ngủ được, và cũng không ai nói ra. "
        "Một chiếc ghế đứng sai chỗ, như thể có người vừa đứng dậy. ")


def d(text, more=GOES_ON):
    return '<p class="d">%s %s</p>' % (text, more)


def x(text):
    return '<p class="x">Expected: %s</p>' % text


CHAPTERS = [
    ("The Usual Drop Cap", x("a large T beside two lines. The third line starts at the left edge.")
     + d("The morning began without a sound.") + "<p>The next paragraph has a normal first letter and an indent. " + GOES_ON + "</p>"),
    ("With a Quotation Mark", x("the quotation mark and the W are large, together.")
     + d("“Where did you leave the key?” asked the older one.") + x("the same with a single mark.")
     + d("‘Not here,’ said the other, and looked at the door.")),
    ("Wide, Narrow and Deep", x("W, I, J and Q. The text has the same distance to each letter, and the tail of the Q touches nothing.")
     + d("Winter came early to the valley.", "The lamp was still warm, and nobody had slept.")
     + "<p>&#160;</p>" + d("In the end there were only two of them.", "The lamp was still warm, and nobody had slept.")
     + "<p>&#160;</p>" + d("Just before noon the bell rang.", "The lamp was still warm, and nobody had slept.")
     + "<p>&#160;</p>" + d("Quiet was the word they used for it.", "The lamp was still warm, and nobody had slept.")),
    ("Vietnamese Letters", x("the marks over and under the letters are complete, and touch no other line.")
     + d("“Đèn", VIET) + "<p>&#160;</p>" + d("Ở căn nhà ấy, đèn", VIET) + "<p>&#160;</p>" + d("Ế ẩm cả buổi, đèn", VIET)
     + "<p>&#160;</p>" + d("Ậm ừ một lúc, đèn", VIET)),
    ("Short Paragraphs", x("the next paragraph starts below the letter, not beside it.")
     + d("No.", "") + "<p>That was the whole answer, and it had to be enough. " + GOES_ON + "</p>"
     + x("two lines exactly.") + d("Later they agreed that it had been", "a good answer.")
     + "<p>Then the next one. " + GOES_ON + "</p>"),
    ("Other Ways to Make Them", x("a drop cap from a floating span, as many publishers make it.")
     + '<p><span class="s">M</span>any books do it in this way. ' + GOES_ON + "</p>"
     + x("the first words in small capitals after the letter.")
     + '<p><span class="s">A</span><span class="c">nd so they went</span>, one after the other. ' + GOES_ON + "</p>"
     + x("a quotation mark in the span.") + '<p><span class="s">“S</span>top there,” said a voice. ' + GOES_ON + "</p>"),
    ("Letters That Are Not Letters", x("a figure as a drop cap.") + d("7 of them came back.")
     + x("the text starts with a dash. It is large, alone, as CSS says.") + d("—and that was all.")
     + x("a word of one letter. The first line is as wide as the others.") + d("A lamp stood on the table.") + x("a drop cap in italic text.") + d("<i>Perhaps</i> it was the wind.")
     + x("a drop cap in a quotation with margins at both sides.") + '<div class="q">' + d("Dear friend, the house is empty now.") + "</div>"),
    ("At the End of a Page", x("the letter and its two lines stay together on one page. Turn the page to see where they are.")
     + ("<p>" + GOES_ON * 3 + "</p>") * 2 + d("Everything after that happened quickly.") + "<p>" + GOES_ON + "</p>"),
]


def main():
    page = ('<?xml version="1.0" encoding="utf-8"?>\n<html xmlns="http://www.w3.org/1999/xhtml"><head><title>%s</title>'
            '<link rel="stylesheet" type="text/css" href="s.css"/></head><body>\n<h1>%s</h1>\n%s\n</body></html>')
    entries = [("META-INF/container.xml",
                '<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles>'
                '<rootfile full-path="c.opf" media-type="application/oebps-package+xml"/></rootfiles></container>'), ("s.css", CSS)]
    names = ["c%d.xhtml" % (k + 1) for k in range(len(CHAPTERS))]
    for name, (title, body) in zip(names, CHAPTERS):
        entries.append((name, page % (title, title, body.replace("</p><", "</p>\n<"))))
    toc = "".join('<li><a href="%s">%s</a></li>' % (n, c[0]) for n, c in zip(names, CHAPTERS))
    entries.append(("nav.xhtml", '<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops"><head>'
                    '<title>Contents</title></head><body><nav epub:type="toc"><ol>%s</ol></nav></body></html>' % toc))
    items = "".join('<item id="i%d" href="%s" media-type="application/xhtml+xml"/>' % (k, n) for k, n in enumerate(names))
    entries.append(("c.opf", '<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="u"><metadata '
                    'xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:identifier id="u">xoreader-drop-caps</dc:identifier>'
                    '<dc:title>Drop Cap Test</dc:title><dc:creator>XOReader</dc:creator><dc:language>en</dc:language></metadata><manifest>'
                    '<item id="nav" href="nav.xhtml" properties="nav" media-type="application/xhtml+xml"/>'
                    '<item id="css" href="s.css" media-type="text/css"/>%s</manifest><spine>%s</spine></package>'
                    % (items, "".join('<itemref idref="i%d"/>' % k for k in range(len(names))))))
    with zipfile.ZipFile(sys.argv[1], "w") as z:
        z.writestr(zipfile.ZipInfo("mimetype", (1980, 1, 1, 0, 0, 0)), "application/epub+zip")
        for name, text in entries:
            info = zipfile.ZipInfo(name, (1980, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            z.writestr(info, text.encode())


main()

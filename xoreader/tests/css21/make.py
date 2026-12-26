#!/usr/bin/env python3
"""Makes css21.epub: one chapter for each part of CSS 2.1 that the engine
supports beyond the Standard Ebooks feature book. test.sh renders it and
compares the pages with tests/golden.

    make.py OUT.epub

Each case starts with an "Expected" line, so that a person can check a page.
The same bytes each time.
"""
import re
import struct
import sys
import zipfile
import zlib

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

CHAPTERS["text"] = ("""
.st { text-decoration: line-through } .cap { text-transform: capitalize } .f { font: italic bold 1.3em/1.5 serif }
.b::before { content: "[" } .b:after { content: "]" } .dash::before { content: "\\2014\\0020" } .none::before { content: "" } .label::before { content: "Practical Example"; display: block; font-size: 75% } .tip::after { content: "this programming tip" }
.ib { display: inline-block } .in { list-style-position: inside } a { text-decoration: underline }
a:link { font-weight: bold } a:hover { font-size: 3em }
@media screen { .m1 { font-weight: bold } } @media print { .m2 { font-weight: bold } }
@media (max-width: 300px) { .m3 { font-weight: bold } } @media not print { .m4 { font-weight: bold } }
""", """
<p class="x">Expected: “deleted” and “old” have a line through them.</p>
<p>This was <del>deleted</del>, and this is <span class="st">old</span> text.</p>
<p class="x">Expected: the line under the bold link starts at its first letter.</p>
<p>A text with <a href="long.xhtml#n1">a link</a> in it.</p>
<p class="x">Expected: Each Word Has A Capital, Don’t It?</p>
<p class="cap">each word has a capital, don’t it?</p>
<p class="x">Expected: larger, bold and italic, with wide lines.</p>
<p class="f">The font shorthand sets the size, the line height, the weight and the style.</p>
<p class="x">Expected: [in brackets], a line with a dash before it, and quotes.</p>
<p>This is <span class="b">in brackets</span> and more text.</p>
<p class="dash">After a dash.</p>
<p class="none">He said <q>quotes from the element</q>.</p>
<p class="x">Expected: the label "Practical Example" in small letters on its own line, and "this programming tip" in the sentence.</p>
<p class="label">The text under the label.</p>
<p>See <a class="tip" href="#"></a> for more.</p>
<p class="x">Expected: all on one line.</p>
<p>One <span class="ib">inline block</span> here.</p>
<p class="x">Expected: the numbers are inside the text block.</p>
<ol class="in"><li>The first item is long enough for a second line of text.</li><li>Second.</li></ol>
<p class="x">Expected: 1 and 4 are bold, 2 and 3 are not.</p>
<p><span class="m1">One</span>, <span class="m2">two</span>, <span class="m3">three</span>, <span class="m4">four</span>.</p>
""")

CHAPTERS["boxes"] = ("""
.box { border: 1px solid; padding: .5em 1em; margin: 1em 0 } .left { border-left: 4px solid; padding-left: 1em; margin: 1em 0 }
.under { border-bottom: thin solid; padding-bottom: .3em } .sides { border-style: solid; border-width: 0 2px }
.pad { padding-top: 2em; padding-bottom: 2em } .tight { border: 1px solid }
""", """
<p class="x">Expected: a heading with a line below it.</p>
<h3 class="under">A heading</h3>
<p class="x">Expected: a box with a line on all sides, around two paragraphs.</p>
<div class="box"><p>The first paragraph in the box is long enough for two lines.</p><p>The second one.</p></div>
<p class="x">Expected: a thick line at the left.</p>
<blockquote class="left"><p>A quotation that has a line at its left side, over all its lines.</p></blockquote>
<p class="x">Expected: lines at the left and right only.</p>
<p class="sides">Two lines of text, with a line at each side of the paragraph.</p>
<p class="x">Expected: 2 em of space above and below “Space”.</p>
<div class="pad"><p>Space</p></div>
<p class="x">Expected: a box with little space inside.</p>
<p class="tight">Text in a box without padding.</p>
<p class="x">Expected: this box goes on, on the next page, with its side lines.</p>
<div class="box">""" + fill(11) + """</div>
<p>The end.</p>""")

CHAPTERS["tables"] = ("""
td, th { border: 1px solid; padding: .2em .4em; text-align: left } table { margin: 1em 0 }
""", """
<p class="x">Expected: the heading is over two columns, with no line through it.</p>
<table><tr><th colspan="2">Two columns</th><th>One</th></tr><tr><td>a</td><td>b</td><td>c</td></tr><tr><td>d</td><td>e</td><td>f</td></tr></table>
<p class="x">Expected: “Tall” is beside two rows, with no line through it.</p>
<table><tr><td rowspan="2">Tall</td><td>b</td><td>c</td></tr><tr><td>e</td><td>f</td></tr><tr><td>g</td><td>h</td><td>i</td></tr></table>
<p class="x">Expected: no column is only one letter wide.</p>
<table><tr><th>Intermediate result</th><th>Final result</th></tr><tr><td>WHERE true OR (true AND false)</td><td>true</td></tr><tr><td>WHERE false AND (false OR incomprehensibility)</td><td>false</td></tr></table>
""")

CHAPTERS["images"] = ("""
.mid { vertical-align: middle } .low { vertical-align: -.5em } .em { height: 1em } .big { width: 6em }
""", """
<p class="x">Expected: small images in the line, on its base line, as high as capitals.</p>
<p>Let <img src="small.png" alt=""/> be a number, and let <img src="small.png" alt=""/> be another number, so that the text needs two lines.</p>
<p class="x">Expected: the image is in the middle of the line; the second one is lower.</p>
<p>One <img class="mid" src="tall.png" alt=""/> in the middle, two <img class="low" src="small.png" alt=""/> lower. The line with the tall image has more space, and the other lines have not.</p>
<p class="x">Expected: 1 em high; then 6 em wide, as a block.</p>
<p>An image <img class="em" src="wide.png" alt=""/> of one em.</p>
<p><img class="big" src="wide.png" alt=""/></p>
<p class="x">Expected: an image alone is in the middle.</p>
<p><img src="small.png" alt=""/></p>
""")

CHAPTERS["gif"] = ("", """
<p class="x">Expected: a GIF picture with diagonal gray bars.</p>
<p><img src="bars.gif" alt=""/></p>
<p>The text after it.</p>
""")

CHAPTERS["floats"] = ("""
.l { float: left; width: 8em; margin-right: 1em } .r { float: right; width: 40% } .c { clear: both }
.side { float: right; width: 40%; border: 1px solid; padding: .3em } .side p { text-indent: 0; text-align: left }
.dc { float: left; font-size: 3em } .fl::first-letter { float: left; font-size: 3em } .auto { float: left }
""", """
<p class="x">Expected: the image is at the left, with text beside it and then below it.</p>
<p><img class="l" src="wide.png" alt=""/>""" + fill(3)[3:] + """
<p class="x c">Expected: the image is at the right.</p>
<p><img class="r" src="wide.png" alt=""/>""" + fill(2)[3:] + """
<p class="x c">Expected: a box at the right with text beside it, over two paragraphs.</p>
<div class="side"><p>A remark in a box, with some lines.</p></div>
<p>The first paragraph beside the box.</p>""" + fill(3) + """
<p class="x c">Expected: this starts below the box, and a drop cap follows.</p>
<p><span class="dc">T</span>his paragraph has a drop cap that is a floating span, as many books make it.</p>
<p class="x">Expected: a drop cap with its quote.</p>
<p class="fl">“Where are you going?” asked the first one, and the text goes on beside the letter and below it.</p>
<p class="x">Expected: a floating block without a width is an ordinary block.</p>
<div class="auto"><p>Ordinary block.</p></div>
<p>The next paragraph.</p>
""")

CHAPTERS["long"] = ("h1 { font-size: 2.6em; text-align: center; margin: .5em 0 }", """
<h1>The Acknowledgements</h1>
<p class="x">Expected: no word of the heading is cut. Then: 120 notes and 120 words in italic in one paragraph, no short line in it.</p>
<p>""" + " ".join('Word %d of <i>the text</i><a href="long.xhtml#n%d">%d</a>' % (i, i, i) for i in range(1, 121)) + """ is the end.</p>
<p>The next paragraph, and a dagger without a box after it: †︎.</p>
""" + "\n".join('<p id="n%d">Note %d.</p>' % (i, i) for i in range(1, 121)))

# Letters, not figures: an old-style figure takes 3 bytes, and the text of a
# paragraph is split at 2 KB, before it has too many lines. Wide capitals
# give the most lines.
def counted(first, count, letters="DGHMNOQUWX"):
    return " ".join("".join(letters[int(c)] for c in str(first + i)) for i in range(count)) + " The end."


CHAPTERS["narrow"] = (".n { margin: 0 14em 0 0; text-align: justify } .l { margin: 0 14em 0 0; text-align: left } td { width: 25% }", """
<p class="x">Expected: 500 words of 4 capitals in a narrow column, in the sequence of the alphabet, from GDDD to GNXX, then "The end." No line leaves the column.</p>
<p class="n">""" + counted(1000, 500) + """</p>
<p class="x">Expected: the same, not justified, from HDDD to HNXX.</p>
<p class="l">""" + counted(2000, 500) + """</p>
<p class="x">Expected: the same in a table, from daaa to ddcj.</p>
<table><tr><td>One</td><td>""" + counted(3000, 330, "abcdefghij") + """</td><td>Two</td><td>Three</td></tr></table>
<p>The text after it.</p>
""")

CHAPTERS["joins"] = (".j { text-align: justify; hyphens: none } .play td { padding: .5em; vertical-align: top } td.who { width: 20%; text-align: right }", """
<p class="x">Expected: every line ends at the right edge, also lines with initials, quotes and italic words.</p>
""" + "".join('<p class="j">%s</p>' % " ".join(("<abbr>%s.</abbr>’s %s" % ("PTVAWF"[(i + k) % 6], "a at on the last word".split()[(i * k) % 6]) if k % 3 == 0 else
                                                  "“<i>%s</i>”" % ("Away", "Table", "Yes", "Volta", "Austria", "John")[(i + k) % 6] if k % 3 == 1 else
                                                  "T<b>o</b> V<i>a</i>") for k in range(24 + i)) for i in range(12)) + """
<p class="x">Expected: a play. The words in the right column are not cut into letters, although dashes join some of them.</p>
<table class="play"><tr><td class="who">Margaret—Elizabeth—Catherine</td><td>Yesterday—tomorrow—whenever—however—wherever we meet again, there is a word for it.</td></tr>
<tr><td class="who">John</td><td>A short answer.</td></tr></table>
<p class="x">Expected: the numbers have a narrow column, although the book gives both columns one half.</p>
<table><colgroup><col width="50%"/><col width="50%"/></colgroup><tr><td>XVII</td><td>The Secret Letter of the Old Captain</td></tr><tr><td>XVIII</td><td>In the House of the Two Sisters</td></tr></table>
<p>The text after it.</p>
""")

CHAPTERS["olddocs"] = ("""h1, /* a comment, with { and } in it */ .cen { /* CUSTOM; */ text-align: center; /* two */ /* comments */ font-size: 1.2em /* behind a value */; text-indent: 0 }
.big { font-size: 3em; margin: 32px 0 1rem 0; text-indent: 0 } .big2 { font-size: 3em; margin-top: 1em; text-indent: 0 }
.s14 { font-size: 14px } .rule { text-align: left } .line { border-bottom: 1px solid; line-height: 1; text-indent: 0; font-size: 1.4em }
.cap1::first-letter { float: left; font-size: 3em } .cap { TEXT-TRANSFORM: UPPERCASE; Font-Weight: Bold !IMPORTANT; font-weight: normal } td p { text-indent: 1.5em }""", """
<p class="cen">Expected: centered and a little larger, although the rule starts with a comment.</p>
<p align="center">Expected: centered by the attribute.</p>
<p align="RIGHT">Expected: at the right by the attribute.</p>
<div align="center"><p>Expected: centered by the attribute of the block around it.</p></div>
<center>Expected: centered by the old element.</center>
<p align="center" class="rule">Expected: at the left, because a rule of the book is stronger than the attribute.</p>
<p class="cap">Expected: bold capitals.</p>
<p STYLE="x" style="LINE-HEIGHT: 200%">Expected: two lines with double line height, from a property in capitals, and with enough text for them.</p>
<p>Expected: two lines of space above the next word, not six.</p><p class="big">Space</p>
<p>Expected: one large line of space above the next word.</p><p class="big2">Space</p>
<div class="s14"><div class="s14"><p class="s14">Expected: only a little smaller than the other text, not three times smaller.</p></div></div>
<h2 class="line">Expected: jumping gypsy, page: the line below does not touch the letters gjpqy</h2>
<p class="x">Expected: three month names, not cut: no indent takes their space.</p>
<table><tr><td><p>January</p></td><td><p>February</p></td><td><p>October</p></td></tr></table>
<p>The text after it.</p>
<p class="x">Expected: the letter Q alone on a line, then a line of text.</p>
<p class="cap1">Q <br/>
The next line of this paragraph.</p>
<p class="x">Expected: the word Quote is on the next page. No page is empty.</p>
<div style="page-break-before: always; margin-top: 10em">&#160;</div><p style="margin-top: 30em">Quote after much space.</p>
""")

CHAPTERS["numbers"] = (".h { margin-left: 1em; text-indent: -5em } ol { padding-left: 1.5em }", """
<p class="x">Expected: every number is complete, also its first digit. The other lines of each note start below each other.</p>
<ol start="8"><li>A note with a short number, and enough text for two lines.</li><li>The next one.</li></ol>
<ol start="998">""" + "".join("<li>Note %d has a wide number, and enough text for two lines on the page.</li>" % i for i in range(998, 1003)) + """</ol>
<ol start="10000"><li><p>This paragraph in the note is long, with a very wide number and text for two lines.</p><p>Its second paragraph.</p></li></ol>
<p class="x">Expected: a number on a line, the text of the item below it.</p>
<ol><li><br/>Below the number.</li></ol>
<p class="x">Expected: the word "Hanging" is complete.</p>
<p class="h">Hanging text that the book moves out of the page: 5 em to the left, with a margin of 1 em.</p>
""")

CHAPTERS["extreme"] = (""".high { line-height: 9999px; font-size: 2.2em; text-indent: 0 } .far { margin-left: 900em } .deep { text-indent: 900em }
.cap::first-letter { float: left; font-size: 3em }""", """
<p class="x">Expected: a sentence in large letters, two lines on each page.</p>
<p class="high">Highline is a line that would be higher than the page, and more text follows it up to the last word Lowline</p>
<p class="x">Expected: a table with its header on each page. Its last cell has very high lines.</p>
<table><thead><tr><th>Header</th><th>Of the table</th></tr></thead><tbody>""" + "".join("<tr><td>Row %d</td><td>of the table</td></tr>" % i for i in range(1, 20))
 + """<tr><td>Last row</td><td><p class="high">Tabone is the start of a paragraph with very high lines, and it ends with the word Tabend</p></td></tr></tbody></table>
<p style="text-align: left"><span class="far">Farword</span></p>
<p class="deep">Deepword is on the page.</p>
<p>The heading below is the last text of this chapter.</p>
<h2>Endheading</h2>
""")

CHAPTERS["damaged"] = ("", """
<p class="x">Expected: a chapter that is not good XML shows, with all its text.</p>
<p>A line<br>and the next line, with <b>bold text</b></b> and a tag too many.</p>
<div><p>An image without an end: <img src="parts.png" alt=""></p></div></div>
<p class="x">Expected: normal text, not bold: <i>an italic word</p>
<p>The last paragraph.</p>
""")

CHAPTERS["margins"] = ("""
.deep { margin: 0 35% } .pad { padding: 0 1em } .right { margin-right: 2em } .gap { padding-left: 1.1em }
""", """
<h1>A heading of a book with justified text</h1>
<p class="x">Expected: the heading has normal gaps. The next text is in the middle, and no word is cut.</p>
<div class="deep"><p>To everybody, and especially to extraordinary grandmothers.</p></div>
<p class="x">Expected: spaces around "padded", after "wide" and before "End".</p>
<p>A<span class="pad">padded</span>word, and a <span class="right">wide</span>gap. <b>Chapter 12</b><span class="gap"></span><b>End</b></p>
""" + "<ul><li><p>One</p>" * 6 + "<p>Expected: six levels, and the text keeps enough width for its words.</p>" + "</li></ul>" * 6)

BASE = """
body { text-align: justify } p { margin: 0; text-indent: 1em } p.x { margin: 1em 0 .3em 0; text-indent: 0; font-style: italic; text-align: left }
"""


def png(w, h, part_size=1 << 20):
    """A gray box with a black border."""
    rows = b"".join(b"\0" + bytes(0 if x < 2 or y < 2 or x >= w - 2 or y >= h - 2 else 170 for x in range(w)) for y in range(h))
    part = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    packed = zlib.compress(rows, 0 if part_size < 1 << 20 else -1)
    data = b"".join(part(b"IDAT", packed[k:k + part_size]) for k in range(0, len(packed), part_size))
    head = part(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 0, 0, 0, 0))
    return b"\x89PNG\r\n\x1a\n" + head + data + part(b"IEND", b"")


def gif(w, h):
    """Diagonal bars in 16 grays, with LZW codes of 5 to 12 bits."""
    pixels = [(x + 2 * y) // 7 % 16 for y in range(h) for x in range(w)]
    size, out, bits, count = 5, bytearray(), 0, 0

    def put(code):
        nonlocal bits, count
        bits |= code << count
        count += size
        while count >= 8:
            out.append(bits & 255)
            bits >>= 8
            count -= 8

    put(16)
    table = {(k,): k for k in range(16)}
    following, text = 18, ()
    for p in pixels:
        if text + (p,) in table:
            text += (p,)
            continue
        put(table[text])
        if following < 4096:
            table[text + (p,)] = following
            if following == 1 << size and size < 12:
                size += 1
            following += 1
        text = (p,)
    put(table[text])
    put(17)
    out.append(bits & 255)
    data = b"".join(bytes([len(out[k:k + 255])]) + bytes(out[k:k + 255]) for k in range(0, len(out), 255))
    palette = b"".join(bytes([k * 17] * 3) for k in range(16))
    return (b"GIF89a" + struct.pack("<HHBBB", w, h, 0x83, 0, 0) + palette + b"," + struct.pack("<HHHHB", 0, 0, w, h, 0) + b"\x04" +
            data + b"\0;")


LONG = "A sentence with a number of longer words, for example extraordinary circumstances and unconventional characters, over several lines."
CHAPTERS["details"] = (""".pct { vertical-align: 35% } .em { vertical-align: 0.4em } .low { vertical-align: -0.2em; font-size: .75em }
.none { quotes: none } .nohyph { hyphens: none; -webkit-hyphens: none } .box { max-width: 12em; margin: 0 auto } .right { width: 11em; margin-left: auto }""", """
<p class="x">Expected: the three small numbers 12 at the same height, above the text. Both 2 below it.</p>
<p>One<sup>12</sup>, two<sup class="pct">12</sup> and three<sup class="em">12</sup>. H<sub>2</sub>O and H<span class="low">2</span>O.</p>
<p class="x">Expected: quotation marks around "he", none around "she".</p>
<p>Said <q>he</q> and <q class="none">she</q>.</p>
<p class="x">Expected, when hyphens are on: none in the heading and in the second paragraph.</p>
<h2 class="nohyph">Extraordinary Circumstances Unconventionally Represented</h2>
<p>""" + LONG + """</p>
<p class="nohyph">""" + LONG + """</p>
<p class="x">Expected: a narrow block in the middle, then one at the right side.</p>
<div class="box"><p>""" + LONG + """</p></div>
<div class="right"><p>At the right side.</p></div>
<p class="x">Expected: a double, a dotted and a dashed border.</p>
<p style="border: 5px double">Double</p><p style="border: 3px dotted">Dotted</p><p style="border: 2px dashed">Dashed</p>
<p class="x">Expected: the lines 1 and 2, and the lines 3 and 4, are close together. No letters touch.</p>
<p>Line 1</p><p style="margin-top: -0.5em">Line 2</p><p style="margin-bottom: -9em">Line 3</p><p>Line 4</p>
<p>Here the dash has no gaps: <span style="letter-spacing: -.15em">———</span>, the second one has: ———.</p>
""")

CENTER = """@supports(display: flex) and (min-height: calc(98vh - 3em)) { section { display: flex; flex-direction: column;
justify-content: center; align-items: center; min-height: calc(98vh - 3em); padding-top: 3em } section > * { margin: 0 } }"""
CHAPTERS["dedication"] = (CENTER, "<section><p>Expected: this line in the middle.</p></section>")
CHAPTERS["epigraph"] = (CENTER, "<section><blockquote><p>Expected: three lines<br/>that start below each other,<br/>in the middle.</p>"
                        "<cite>And the source below them</cite></blockquote></section>")


RUBY = ("<ruby>吾輩<rp>(</rp><rt>わがはい</rt><rp>)</rp></ruby>は<ruby>猫<rt>ねこ</rt></ruby>である。<ruby>名前<rt>なまえ</rt></ruby>はまだ<ruby>無<rt>な</rt></ruby>い。"
        "どこで<ruby>生<rt>うま</rt></ruby>れたかとんと<ruby>見当<rt>けんとう</rt></ruby>がつかぬ。")
CHAPTERS["ruby"] = ("", """
<p class="x">Expected: small readings above the words, no brackets. (The letters need a font with Japanese.)</p>
<h2>""" + RUBY[:RUBY.index("である")] + """</h2>
<p>""" + RUBY * 2 + """</p>
<p>Two readings in one word: <ruby>漢<rt>かん</rt>字<rt>じ</rt></ruby>. A wide one has space: <ruby>承<rt>うけたまわ</rt></ruby>る.</p>
<p>Latin letters: <ruby>Tokyo<rt>capital</rt></ruby>. In brackets: <ruby>a<rt>a very long note, much wider than its base</rt></ruby>, and <ruby><rt>one without a base</rt></ruby>.</p>
""")


CHAPTERS["code"] = (""".serif { font-family: Georgia, serif } .letter { font-family: "Courier New" } .sc { font-variant: small-caps }
.corsiva { font-family: "Monotype Corsiva" } .old { font-variant-numeric: oldstyle-nums } .again { font: 1em Georgia } .back { font-family: inherit }""", """
<p class="x">Expected: a function and two keys in monospace letters, also in bold and italic text.</p>
<p>The function <code>find_first(a, b)</code> gives the first item. <kbd>Ctrl-C</kbd> stops it, <b>and <tt>Ctrl-D</tt> too</b>, <i>says the <samp>office</samp></i>.</p>
<p class="x">Expected: the lines and the indents of a small program. The digits have one width.</p>
<pre>def fib(n):
    if n &lt; 2:
		return n
    # 0123456789 ilI1| ffi
    return fib(n-1)</pre>
<p class="x">Expected: a letter in monospace, then a sentence in the font of the book.</p>
<p class="letter">Dear Sir, this is a letter from a typewriter, é and — too.</p>
<p class="corsiva">Dear Sir, this is a letter from a pen.</p>
<p class="x">Expected: "code" in the font of the book three times. Monospace has no small capitals.</p>
<p><code class="serif">code</code>, <code class="again">code</code>, <code class="back">code</code>. <span class="sc">Small <code>Capitals</code> Here</span>. <span class="old">1234 <code>1234</code></span>, <code>1⁄2</code> and 1⁄2.</p>
<p class="x">Expected: no option is cut.</p>
<table><tr><td><code>--very-long-option</code></td><td>What it does</td></tr></table>
<pre class="serif">    A poem in the font of the book
        keeps its spaces.</pre>
""")

CHAPTERS["lines"] = (""".st { text-decoration: line-through } .w { letter-spacing: .1em } .left { text-align: left }""", """
<p class="x">Expected: the lines have no gaps between the words. They end at the last letter.</p>
<p><u>A long underlined text with <i>italic</i> and <b>bold words</b>, that goes over more than one line of the page.</u> Then <s>removed words are here</s>, and more.</p>
<p>Two links side by side have a gap: <a href="long.xhtml#n1"><u>first link</u></a> <a href="long.xhtml#n2"><u>second link</u></a>. <u>A line with <s>removed words</s> in it</u>.</p>
<p class="left"><u>The same with an uneven right edge, long enough for a second line.</u></p>
<p class="w"><u>Wide letters have a line too, here and on the next line.</u></p>
<p><u>Before a break<br/>
and behind it</u>, <u><code>some code</code> in it</u>.</p>
""")

CHAPTERS["defaults"] = ("""div.c { text-align: center; font-style: italic; text-indent: 0 } .i { text-align: initial; font-style: initial } .u { text-align: unset }
h3.plain { font-size: initial; font-weight: initial; margin: initial } .h { text-align: inherit } p.nopad { margin: 0 } .own p { text-indent: inherit }""", """
<p class="x">Expected: the first line in the middle, the second one at the left edge and upright, the third and the fourth in the middle.</p>
<div class="c"><p>In the middle, italic.</p><p class="i">At the left edge, upright.</p><p class="u">In the middle.</p><p class="h">In the middle.</p></div>
<p class="x">Expected: a heading as small as the text, not bold.</p>
<h3 class="plain">A plain heading</h3>
<p class="x">Expected: the lines of a heading with a small line-height do not touch.</p>
<h2 style="line-height: 0.6">A Heading with Letters gjpqy that Goes Over Two Lines ÂÉ</h2>
<p class="x">Expected: a quote with a space at both sides, and a list of words.</p>
<blockquote><p>""" + LONG + """</p></blockquote>
<dl><dt>Word</dt>
<dd>What it means.</dd>
<dt>Term</dt>
<dd>What this one means, over more than one line of the page.</dd></dl>
""")


# A heading that moves to the next page must not take the lines of the box before it.
# The empty heading in the box (a caption without text) marks a place before the lines.
CHAPTERS["boxends"] = (".b { border: 1px solid; padding: .3em } .d { border-bottom: 2px dashed; border-left: 2px solid; padding: .3em } h3 { margin: .5em 0 }", """
<p class="x">Expected: each box has all its lines, also when it ends a page. No line stands alone at the top of a page.</p>""" + "".join(
    '<div class="%s"><p>%s</p><h6></h6></div>\n<h3>Heading %d</h3>\n<p>%s</p>\n' % ("bd"[k % 2], "A box with some text in it. " * (1 + k * 5 % 13), k, "The text below the heading. " * (3 + k * 3 % 7)) for k in range(26)))

# Spaces that do not fit on a page, before a page break and at the end of the chapter.
CHAPTERS["blank"] = (".all { height: 100%; margin-bottom: 200em } .new { page-break-before: always } .s { font-size: 2em } .o { page-break-before: always; margin-top: 10em } .g { border-top: 20px solid; padding: 10px 0 } .g h1 { font-size: 2.75em; margin: .5em 0 1em 0 }", """
<p class="x">Expected: no page is empty.</p><p class="all">Page 1.</p><p class="s">&#160;</p><div class="new s">&#160;</div><p class="new all">Page 2.</p>
<p class="s">&#160;</p><p class="new all">Page 3, the last one.</p><p class="s">&#160;</p><p class="s">&#160;</p>
<div class="o">&#160;</div><div class="g"><h1>A Long Title that Goes to the Next Page</h1>
<p>""" + LONG + """</p></div><div class="o">&#160;</div><div class="g"><h1>Title</h1>
<p>Text.</p></div>""")


def main():
    entries = [("META-INF/container.xml",
                '<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles>'
                '<rootfile full-path="c.opf" media-type="application/oebps-package+xml"/></rootfiles></container>')]
    items, spine = [], []
    for name, (css, body) in CHAPTERS.items():
        entries.append((name + ".xhtml",
                        '<?xml version="1.0" encoding="utf-8"?>\n<html xmlns="http://www.w3.org/1999/xhtml"><head><title>%s</title>'
                        # White space between blocks, as in real books: tests/places.py compares the texts.
                        '<style>%s%s</style></head><body>%s</body></html>' %
                        (name, BASE, css, re.sub(r"(</(?:p|div|table|thead|td|th|tr|li|ol)>)(?=<(?:p|div|table|tbody|td|th|tr|li|ol)\b)", r"\1\n", body))))
        items.append('<item id="%s" href="%s.xhtml" media-type="application/xhtml+xml"/>' % (name, name))
        spine.append('<itemref idref="%s"/>' % name)
    for name, w, h in (("small", 12, 16), ("tall", 20, 40), ("wide", 120, 60)):
        entries.append((name + ".png", png(w, h)))
        items.append('<item id="%s.png" href="%s.png" media-type="image/png"/>' % (name, name))
    entries.append(("bars.gif", gif(240, 180)))
    items.append('<item id="bars.gif" href="bars.gif" media-type="image/gif"/>')
    entries.append(("parts.png", png(150, 100, 61)))  # many small parts, which reads of 1 KB cut
    items.append('<item id="parts.png" href="parts.png" media-type="image/png"/>')
    entries.append(("c.opf",
                    '<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="u"><metadata '
                    'xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:identifier id="u">css21</dc:identifier><dc:title>CSS 2.1</dc:title>'
                    '<dc:language>en</dc:language></metadata><manifest>%s</manifest><spine>%s</spine></package>'
                    % ("".join(items), "".join(spine))))
    with zipfile.ZipFile(sys.argv[1], "w") as z:
        z.writestr(zipfile.ZipInfo("mimetype", (1980, 1, 1, 0, 0, 0)), "application/epub+zip")
        for name, text in entries:
            z.writestr(zipfile.ZipInfo(name, (1980, 1, 1, 0, 0, 0)), text if isinstance(text, bytes) else text.encode())


main()

#!/usr/bin/env python3
"""A small book with many letters with marks, for tests/marks/run.sh: make.py OUT.epub"""
import sys, zipfile

KIEU = ("Trăm năm trong cõi người ta, chữ tài chữ mệnh khéo là ghét nhau. Trải qua một cuộc bể dâu, những điều trông thấy mà đau đớn lòng. "
        "Lạ gì bỉ sắc tư phong, trời xanh quen thói má hồng đánh ghen. Cảo thơm lần giở trước đèn, phong tình có lục còn truyền sử xanh. ")
MORE = "Où est l’élève français? Žluťoučký kůň úpěl ďábelské ódy. Ἐν ἀρχῇ ἦν ὁ λόγος. Ёлка й їжак. 한국어 책을 읽습니다. がぎぐげご ぱぴぷぺぽ. "
BODIES = [
    '<h2>Đoạn Trường Tân Thanh</h2><p class="d">Ế' + KIEU[1:] * 2 + "</p><p>" + KIEU * 6 + "</p><p>" + MORE * 2 + "</p>",
    '<p class="d">“Ấy là ' + KIEU + '</p><p class="d">Á đù</p><p class="r">' + KIEU * 2 + '</p><p><span class="s">Nguyễn Trãi, École</span> '
    '<span class="u">éàộ</span> <span class="c">ống ếch</span> <b>Bể <i>dâu</i></b></p><pre>  mã số\tđã có\n</pre>',
    "<table><tr><th>Chữ</th><th>Nghĩa của từ</th></tr><tr><td>tiếng Việt</td><td>" + KIEU + "</td></tr></table><ul><li>Một</li><li>Hải đảo</li></ul>"
    "<p><ruby>学<rt>がく</rt>生<rt>せい</rt></ruby> <ruby>a<rt>một lời giải thích rất dài, dài hơn chữ ở dưới nó nhiều</rt></ruby>.</p>",
]
CSS = (".d::first-letter{float:left;font-size:3em} .r{text-align:left} .s{font-variant:small-caps} .u{text-transform:uppercase} "
       ".c{text-transform:capitalize} p{text-indent:1em}")
with zipfile.ZipFile(sys.argv[1], "w") as z:
    z.writestr("mimetype", "application/epub+zip")
    z.writestr("META-INF/container.xml", '<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles><rootfile '
               'full-path="p.opf" media-type="application/oebps-package+xml"/></rootfiles></container>')
    n = range(len(BODIES))
    z.writestr("p.opf", '<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="i"><metadata xmlns:dc="http://purl.org/dc/elements/1.1/">'
               '<dc:identifier id="i">marks</dc:identifier><dc:title>Marks</dc:title><dc:language>fr</dc:language></metadata><manifest>'
               + "".join('<item id="c%d" href="c%d.xhtml" media-type="application/xhtml+xml"/>' % (k, k) for k in n)
               + '</manifest><spine>' + "".join('<itemref idref="c%d"/>' % k for k in n) + "</spine></package>")
    for k in n:
        z.writestr("c%d.xhtml" % k, '<html xmlns="http://www.w3.org/1999/xhtml"><head><title>t</title><style>%s</style></head><body>%s</body></html>' % (CSS, BODIES[k].replace("<p", "\n<p").replace("<t", "\n<t").replace("<li", "\n<li")))

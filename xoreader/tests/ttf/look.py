#!/usr/bin/env python3
# A book to look at, on two X4 side by side: difficult letters, one subject on each page.
#
#   look.py OUT.epub
import html, sys, zipfile

CSS = """h1{font-size:1.2em;text-align:left;margin:0 0 .4em 0}p{margin:0 0 .45em 0;text-indent:0}
.l{font-size:.8em;font-style:italic;text-align:left}.s{font-variant:small-caps}.c{text-align:center}.left{text-align:left}
.w{letter-spacing:.12em}.n{margin-left:35%;margin-right:20%}td,th{border:1px solid #000;padding:.2em .4em;text-align:left}"""


def page(title, look, *parts, left=False):
    return title, f'<h1>{title}</h1><p class="l">Look at: {look}</p>' + ('<div class="left">' if left else "<div>") + "".join(p if p.startswith(("<p", "<table", "<div")) else f"<p>{p}</p>" for p in parts) + "</div>"


VI = ("Buổi sáng, sương mù phủ kín dòng sông và những mái nhà ngói đỏ. Người lái đò chậm rãi chống sào, tiếng nước vỗ nhẹ vào mạn thuyền. "
      "Ở bên kia bờ, lũ trẻ đã thức dậy, chúng gọi nhau ríu rít dưới rặng tre già. Bà cụ nhóm bếp, khói bay lên quyện vào mùi lúa chín.")
VI2 = ("Những quyển vở cũ được xếp ngay ngắn trên giá gỗ, mỗi quyển giữ một mùa hè đã xa. Cô mở từng trang, nét chữ nghiêng nghiêng, mực đã ngả màu; "
       "có chỗ nhoè đi vì mưa, có chỗ bị mối gặm thủng. Thế mà từng câu, từng chữ vẫn còn nguyên giọng nói của ông.")
EN = ("In the summer of the long drought, the river ran so low that the old mill stones showed above the water. "
      "Every evening her brother walked there with a lantern, a tin of worms and no hope at all of catching anything.")
PAGES = [
    page("1. Stems", "the stems of i, l, m, n, u: equal distances, equal darkness?",
         "minimum illumination, a nunnery in autumn, unlimited aluminium, millennium, immunity, annul, lulling, humming, running, skimming",
         "<i>minimum illumination, a nunnery in autumn, unlimited aluminium, millennium, immunity, annul, lulling, humming</i>",
         "<b>minimum illumination, a nunnery in autumn, unlimited aluminium, millennium, immunity, annul, lulling</b>",
         '<p class="s">minimum illumination, a nunnery in autumn, unlimited aluminium, millennium</p>', "ill till ilili nnnnnn mmmmmm uuuuuu iiiiii llllll nununu mimimi hnhnhn", left=True),
    page("2. Round and flat", "all small letters equally high: her, over, runner, corner?",
         "her over runner corner mirror horror error answer river never remember summer nurse course source reason season person conversation",
         "<i>her over runner corner mirror horror error answer river never remember summer nurse course source reason season</i>",
         "<b>her over runner corner mirror horror error answer river never remember summer nurse course source reason</b>",
         "nonono rorocorner econoce vxwzvxwz ooeecc rnrnrn cocoon sauce xerox voodoo zoom", "HOHOHE OCOGOQ SESHSE BOBDUD CHOICE HODGE OCHRE ECHOES", left=True),
    page("3. Pairs", "gaps in AV, To, We, Yo, P., f’: none too wide, no letters that touch?",
         "AVATAR Tower Today Young Yvonne Wave Vault Yard Path, LT Loyalty, P. F. V. W. Y. Avery Towns Type Tyrol Ty Va Ve Vo Wa We Wo Ya Ye Yo",
         "<i>AVATAR Tower Today Young Yvonne Wave Vault Yard Path, Loyalty, P. F. V. W. Y. Avery Towns Type Tyrol</i>",
         "“If only,” he said, ‘I’d’ve known.’ “What?” — ‘Oh!’ (f) [f] (j) f” f’ f! f? r. v, w. y, 7. 1,111.11 1/2 10–11", "Affable offices offer efficient, baffling waffles: fjord, half, fifty-five, off, fluffy, afflict.", left=True),
    page("4. Small capitals and figures", "one height, one line at the bottom, even distances?",
         '<p class="s">Chapter the Twenty-First, in Which the Queen Meets the Duke of Hamburg</p>', '<p class="s c">a quiet morning at the queen’s academy</p>',
         'The <span class="s">bbc</span> and the <span class="s">nato</span> met at 9 <span class="s">am</span> on 23 April 1887, 45 <span class="s">bc</span> or 1066 <span class="s">ad</span>; see <span class="s">xviii</span>, <span class="s">xxxiv</span> and <span class="s">mdccclxxxviii</span>.',
         "0123456789 1111 2020 3838 4747 6969 1905–1987, pp. 118–131, £1,234,567.89, 24 × 60 = 1440, 98.6 %", "<b>0123456789 1905–1987 £1,234,567.89</b> <i>0123456789 1905–1987 £1,234,567.89</i>",
         '<p class="s">vũ trọng phụng, nguyễn thị hương, đặng thuỳ trâm, lê quý đôn</p>', left=True),
    page("5. Styles in one line", "no jump in height or darkness where the style changes?",
         "The <i>Minerva</i> sailed at <b>noon</b>; her <i>crew</i>, <b>nineteen</b> men and <b><i>one</i></b> woman, sang <i>hum-drum</i> songs in <span class=\"s\">Latin</span>. Then un<i>common</i>ly, in<b>human</b>ly, re<i>mem</i>ber<b>ing</b>.",
         EN, f"<i>{EN}</i>", f"<b>{EN}</b>"),
    page("6. Vietnamese", "tones clear of their letters, ư and ơ, even distances?", VI, f"<i>{VI2}</i>", f"<b>{VI}</b>"),
    page("7. All tones", "each letter with its mark: complete, not grown together?",
         "à á ả ã ạ ă ằ ắ ẳ ẵ ặ â ầ ấ ẩ ẫ ậ è é ẻ ẽ ẹ ê ề ế ể ễ ệ ì í ỉ ĩ ị ò ó ỏ õ ọ ô ồ ố ổ ỗ ộ ơ ờ ớ ở ỡ ợ ù ú ủ ũ ụ ư ừ ứ ử ữ ự ỳ ý ỷ ỹ ỵ đ",
         "<i>à á ả ã ạ ă ằ ắ ẳ ẵ ặ â ầ ấ ẩ ẫ ậ è é ẻ ẽ ẹ ê ề ế ể ễ ệ ò ó ỏ õ ọ ô ồ ố ổ ỗ ộ ơ ờ ớ ở ỡ ợ ư ừ ứ ử ữ ự đ</i>",
         "À Á Ả Ã Ạ Ằ Ắ Ẳ Ẵ Ặ Ầ Ấ Ẩ Ẫ Ậ È É Ẻ Ẽ Ẹ Ề Ế Ể Ễ Ệ Ò Ó Ỏ Õ Ọ Ồ Ố Ổ Ỗ Ộ Ờ Ớ Ở Ỡ Ợ Ừ Ứ Ử Ữ Ự Đ", "nghiêng ngả, khuỷu tay, quyển truyện, ngoằn ngoèo, thuở trước, khúc khuỷu, loạng choạng, chuếnh choáng",
         '<p class="s">à á ả ã ạ ằ ắ ẳ ẵ ặ ầ ấ ẩ ẫ ậ ề ế ể ễ ệ ồ ố ổ ỗ ộ ờ ớ ở ỡ ợ ừ ứ ử ữ ự đ</p>', left=True),
    page("8. Sizes", "small text still open, large text without steps?",
         *[f'<p class="left" style="font-size:{s}em">{t}</p>' for s, t in ((.65, "her other summer, minimum, 0123456789, người đường thường tiếng Việt, <i>her other summer</i>"),
           (.8, "her other summer, minimum, 0123456789, người đường thường, <i>her other summer</i>"), (1, "her other summer, minimum, 0123456789, người đường, <i>her other</i>"),
           (1.25, "her other summer, minimum, <i>her other summer</i>, người"), (1.6, "her other summer, <i>minimum</i>, người"), (2.1, "her summer, <i>river</i>"), (2.8, "minimum"))]),
    page("9. Narrow and wide lines", "even letters also where the spaces are very wide or very narrow?", f'<div class="n"><p>{EN}</p><p>{VI}</p></div>', f'<p class="w">{EN}</p>'),
    page("10. Table, code and links", "thin lines, code in columns, underlined words?",
         "<table><tr><th>Name</th><th>Number</th><th>Note</th></tr><tr><td>Minimum</td><td>1,111.10</td><td>her other summer</td></tr><tr><td><i>Illumination</i></td><td>18,808.88</td><td>người đường</td></tr></table>",
         '<p>See <a href="p1.xhtml">minimum illumination</a> and <a href="p6.xhtml"><i>người đường</i></a>, H<sub>2</sub>O, x<sup>2</sup> + y<sup>2</sup>, 1<sup>st</sup>, n<sup>th</sup>, note.<sup>12</sup></p>',
         "<pre>for (int i = 0; i &lt; min; ++i) {\n  sum += values[i] * 0.5;  // illumination\n  if (sum &gt; 1111) return -1;\n}</pre>", "Inline <code>minimum(ill, null)</code> and <code>i11l1I</code>, then text again: <u>underlined minimum</u>, <s>removed summer</s>."),
    page("11. Other alphabets", "the same height and darkness as the Latin letters?",
         "Утром туман лежал над рекой, и старый паромщик медленно толкал лодку к другому берегу. Дети уже проснулись. <i>Дождь шёл всю ночь, листья шумели.</i>",
         "Το πρωί η ομίχλη σκέπαζε το ποτάμι και ο γέρος βαρκάρης έσπρωχνε αργά τη βάρκα προς την άλλη όχθη. Minimum, минимум, μίνιμουμ.",
         "Łódź, žluťoučký kůň, naïve façade, Ærøskøbing, smørrebrød, Straße, İstanbul, Reykjavík, açúcar, corazón, señor", "清晨，河上有霧。朝、川に霧がかかっていた。 아침 강에 안개가 끼었다. Summer 夏天 minimum 最小。"),
    page("12. Everything at once", "a full page for memory and speed: turn to it and back, fast",
         *[f"{VI} <i>{EN}</i> <b>{VI2}</b> <span class=\"s\">{EN[:90]}</span> 0123456789" for _ in range(3)]),
]
with zipfile.ZipFile(sys.argv[1], "w", zipfile.ZIP_DEFLATED) as z:
    z.writestr("META-INF/container.xml", '<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles><rootfile full-path="p.opf" media-type="application/oebps-package+xml"/></rootfiles></container>')
    n = range(1, len(PAGES) + 1)
    z.writestr("p.opf", '<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="u"><metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:identifier id="u">xo-look</dc:identifier><dc:title>Hard Letters</dc:title><dc:creator>XOReader Test</dc:creator><dc:language>en</dc:language></metadata><manifest><item id="nav" href="nav.xhtml" properties="nav" media-type="application/xhtml+xml"/>'
               + "".join(f'<item id="p{k}" href="p{k}.xhtml" media-type="application/xhtml+xml"/>' for k in n) + "</manifest><spine>" + "".join(f'<itemref idref="p{k}"/>' for k in n) + "</spine></package>")
    z.writestr("nav.xhtml", '<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops"><head><title>Contents</title></head><body><nav epub:type="toc"><ol>' + "".join(f'<li><a href="p{k}.xhtml">{html.escape(PAGES[k - 1][0])}</a></li>' for k in n) + "</ol></nav></body></html>")
    for k in n:
        z.writestr(f"p{k}.xhtml", f'<html xmlns="http://www.w3.org/1999/xhtml"><head><title>{html.escape(PAGES[k - 1][0])}</title><style>{CSS}</style></head><body>{PAGES[k - 1][1]}</body></html>')

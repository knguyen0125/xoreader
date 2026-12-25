#!/usr/bin/env python3
"""Makes a test book with text from right to left: tests/bidi/make.py OUT.epub

The Hebrew sentences are simple ones, written for this test. "Expected" says
what a page must show.
"""
import sys, zipfile

A = "הספן הזקן ישב ליד החלון והביט אל הים השקט. "
B = "בבוקר יצאה הספינה מן הנמל, ואיש לא ידע לאן היא הולכת. "
C = "הילדה שאלה את אביה אם גם הוא היה פעם קפטן. "
D = "״לא,״ ענה האב, ״אבל הכרתי אחד (הוא גר ברחוב 12) שהפליג עד London וחזר.״ "
E = "The old sailor sat by the window. "
CH = {}
CH["lines"] = ("p { text-align: justify }", "", """
<p dir="ltr">Expected: Hebrew paragraphs start at the right. Their last line ends at the left. Every full line has two even edges.</p>
<p>%s</p><p>%s</p>
<p dir="ltr">Expected: the number 12 and the word London read from left to right. The brackets are open to the word inside them.</p>
<p>%s</p>
<p dir="ltr">Expected: 25.12.2026, 10:30, 50%% and 1,234.50 are not turned around.</p>
<p>ביום 25.12.2026 בשעה 10:30 ירד המחיר ב־50%% אל 1,234.50 שקלים, וזה היה הרבה.</p>
""" % (A + B + C, (B + C + A) * 2, D * 2))
CH["mixed"] = ("", "", """
<p dir="ltr">Expected: an English sentence that starts with a Hebrew word: שלום means peace, and it starts at the left.</p>
<p>שלום means peace in English, and this line starts at the left too.</p>
<p>Kindle הוא שם של מכשיר, ולכן השורה הזאת מתחילה מימין.</p>
<p dir="ltr">Expected: three titles in a row, in this sequence from the left: 1, 2, 3.</p>
<p dir="ltr"><bdi>ספר 1</bdi>, <bdi>ספר 2</bdi>, <bdi>ספר 3</bdi></p>
<p dir="ltr">Expected: "C++ (2026)" as one piece in the Hebrew line.</p>
<p dir="rtl">קראתי את <span dir="ltr">C++ (2026)</span>, ואז הלכתי לישון.</p>
<p dir="ltr">Expected: the letters abc turned around: <bdo dir="rtl">abc</bdo></p>
<p><b>מודגש</b> ו<i>נטוי</i>, <u>קו מתחת למילים</u> ו<s>קו באמצע</s>, H<sub>2</sub>O ו־x<sup>2</sup>.</p>
""")
CH["blocks"] = ("""blockquote { font-style: italic } .r { text-align: right } .l { text-align: left } .c { text-align: center } .e { text-align: end }
.in p { text-indent: 2em; text-align: justify }""", "rtl", """
<p dir="ltr">Expected: the numbers and points of the lists stand at the right.</p>
<ol><li>%s</li><li>%s</li><li>English text in the list</li></ol><ul><li>%s<ul><li>%s</li></ul></li></ul>
<p dir="ltr">Expected: a quotation with the larger margin at the right.</p>
<blockquote><p>%s</p></blockquote>
<p class="r">מימין</p><p class="l">משמאל</p><p class="c">באמצע</p><p class="e">בסוף השורה, משמאל</p>
<p dir="ltr">Expected: two paragraphs, the first line of each has an indent at the right.</p>
<div class="in"><p>%s</p><p>%s</p></div>
""" % (A, B, C, A, A + B, A + C, B + C))
CH["tables"] = (".b td, .b th { border: 1px solid; padding: .3em }", "rtl", """
<p dir="ltr">Expected: the first column (אחת) is at the right.</p>
<table class="b"><tr><th>אחת</th><th>שתיים</th><th>שלוש</th></tr><tr><td>ספן</td><td>ים כחול</td><td>12</td></tr><tr><td colspan="2">תא רחב מאוד</td><td>סוף</td></tr></table>
<p dir="ltr">Expected: in this table the first column (one) is at the left.</p>
<table class="b" dir="ltr"><tr><th>One</th><th>Two</th></tr><tr><td>sea</td><td>ים</td></tr></table>
""")
CH["caps"] = (".cap::first-letter { float: left; font-size: 3em } .first { font-size: 3em; float: right }", "rtl", """
<p dir="ltr">Expected: a large first letter at the right, with two lines beside it.</p>
<p class="cap">%s</p>
<h2>כותרת הפרק (חלק א׳)</h2>
<p>%s</p>
""" % ((A + B) * 2, C))
CH["points"] = ("p { text-indent: 0 }", "rtl", """
<p dir="ltr">Expected: vowel points below, in and above their letters.</p>
<p>בְּרֵאשִׁית בָּרָא אֱלֹהִים אֵת הַשָּׁמַיִם וְאֵת הָאָרֶץ׃</p>
<p>וְהָאָרֶץ הָיְתָה תֹהוּ וָבֹהוּ וְחֹשֶׁךְ עַל־פְּנֵי תְהוֹם וְרוּחַ אֱלֹהִים מְרַחֶפֶת עַל־פְּנֵי הַמָּיִם׃</p>
<h2>שִׁיר הַשִּׁירִים</h2><p>שִׂמְחָה, חָכְמָה, מִצְוָה, צׇהֳרַיִם, יְרוּשָׁלִַם</p>
""")
CH["boxes"] = ("", "", """
<p dir="ltr">Expected: boxes in a row for five letters that no font has, and between two Hebrew words.</p>
<p>ספר \U00010800\U00010801\U00010802\U00010803\U00010805 טוב</p>
""")
CH["yiddish"] = ("", "rtl", "<p>דער אַלטער מאַטראָס איז געזעסן בײַם פֿענצטער און האָט געקוקט אויפֿן ים.</p>")
# At 8 pt a page cannot hold all these words: it ends early, but the next one is full.
CH["many"] = ("p { text-align: justify }", "", "<p>%s</p>" % " ".join(("ילדה", "סירה", "חלון", "בוקר")[k % 4] for k in range(4000)))
if __name__ == "__main__":
    z = zipfile.ZipFile(sys.argv[1], "w", zipfile.ZIP_DEFLATED)
    z.writestr("mimetype", "application/epub+zip", zipfile.ZIP_STORED)
    z.writestr("META-INF/container.xml", '<container xmlns="urn:oasis:names:tc:opendocument:xmlns:container" version="1.0"><rootfiles><rootfile full-path="c.opf" media-type="application/oebps-package+xml"/></rootfiles></container>')
    items = "".join('<item id="%s" href="%s.xhtml" media-type="application/xhtml+xml"/>' % (k, k) for k in CH)
    z.writestr("c.opf", '<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="i"><metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:identifier id="i">bidi</dc:identifier><dc:title>bidi</dc:title><dc:language>he</dc:language></metadata><manifest>%s</manifest><spine page-progression-direction="rtl">%s</spine></package>'
               % (items, "".join('<itemref idref="%s"/>' % k for k in CH)))
    for k, (css, d, body) in CH.items():
        z.writestr(k + ".xhtml", '<?xml version="1.0" encoding="utf-8"?><html xmlns="http://www.w3.org/1999/xhtml"%s><head><title>%s</title><style>%s</style></head><body>%s</body></html>'
                   % (' dir="%s"' % d if d else "", k, css, body))
    z.close()

#!/usr/bin/env python3
"""Makes a test book with Arabic, Persian and Urdu: tests/bidi/arabic.py OUT.epub

The sentences are simple ones, written for this test. "Expected" says what a page
must show. Fonts: scripts/build-indic-fonts.sh arabic urdu.
"""
import sys, zipfile

A = "جلس البحار العجوز قرب النافذة ونظر إلى البحر الهادئ. "
B = "خرجت السفينة من الميناء، ولم يعرف أحد إلى أين تمضي. "
V = "جَلَسَ البَحَّارُ العَجُوزُ قُرْبَ النَّافِذَةِ يَنْظُرُ إِلَى البَحْرِ. "
FA = "ناخدای پیر کنار پنجره نشسته بود و به دریای آرام نگاه می‌کرد. هیچ‌کس نمی‌دانست کشتی به کجا می‌رود. "
UR = "بوڑھا ملاح کھڑکی کے پاس بیٹھا خاموش سمندر کو دیکھ رہا تھا۔ جہاز کہاں جا رہا ہے؟ "
CH = {}
CH["joined"] = ("", """<h1>الفصل الأول</h1>
<p dir="ltr">Expected: the letters of each word join. The last line of a paragraph ends at the left.</p>
<p>%s</p><p>%s</p><p lang="fa">%s</p><p lang="ur">%s</p>
<p dir="ltr">Expected: letters join over the border of an element, but not over a &lt;bdi&gt;. The first word is one word: %s.</p>
<p>كتا<b>ب جمي</b>ل، و<i>ال</i>كتاب<sup>1</sup>، م<b>ُ</b>حمد، لـ<u>لأسف</u>، كت<bdi>اب</bdi>.</p>
<p dir="ltr">Expected: one line of words, no box: the sentence is one character in the book.</p><p>﷽</p>
""" % (A + B, V * 2, FA, UR, "جم<b>يل</b>"))
CH["numbers"] = ("", """<p dir="ltr">Expected: numbers read from left to right.</p>
<p>في عام 2026 باع 1,234.50 طن (أي 50%%) إلى London وعاد. في عام ٢٠٢٦ و ۱۴۰۵ أيضا: ١٢٫٥٪.</p>
<p dir="ltr">Expected: 12 and 286 stand inside the sign of the verse.</p>
<p>نص \u06dd١٢ نص \u06dd٢٨٦ نص \u06dd</p>
<p dir="ltr">Expected: a list with its numbers at the right.</p><ol><li>%s</li><li>ثانيا</li><li>English</li></ol>
<table border="1"><tr><th>الاسم</th><th>العدد</th></tr><tr><td>سفينة</td><td>١٢</td></tr></table>""" % A)
CH["letters"] = (".d::first-letter { font-size: 3em; float: left }", """<p dir="ltr">Expected: no drop cap, the first word is complete.</p><p class="d">%s</p>
<p dir="ltr">Expected: one long joined word on more than one line.</p><p>%s</p>
<p dir="ltr">Expected: five separate letters, the first one (س) at the left.</p><p dir="ltr"><bdo dir="ltr">سفينة</bdo></p>
<p style="letter-spacing: .1em">%s</p>""" % (A + B, "ب" * 120, A))
CH["one"] = ("", '<p dir="ltr">Expected: a letter alone, three times.</p><p>ب</p><ul><li>ب</li></ul><p><b>ب</b></p>')
z = zipfile.ZipFile(sys.argv[1], "w")
z.writestr("mimetype", "application/epub+zip")
z.writestr("META-INF/container.xml", '<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles><rootfile full-path="c.opf" media-type="application/oebps-package+xml"/></rootfiles></container>')
z.writestr("c.opf", '<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="i"><metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:identifier id="i">arabic</dc:identifier><dc:title>Arabic</dc:title><dc:language>ar</dc:language></metadata><manifest>%s</manifest><spine>%s</spine></package>' % (
    "".join('<item id="%s" href="%s.xhtml" media-type="application/xhtml+xml"/>' % (n, n) for n in CH), "".join('<itemref idref="%s"/>' % n for n in CH)))
for n, (css, body) in CH.items():
    z.writestr(n + ".xhtml", '<html xmlns="http://www.w3.org/1999/xhtml" dir="rtl" lang="ar"><head><title>%s</title><style>%s</style></head><body>%s</body></html>' % (n, css, body))
z.close()

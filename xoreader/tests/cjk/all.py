"""A book with every script that has a font of its own: a chapter for each, and a last chapter with all of them.

    all.py OUT.epub
"""
import sys
import zipfile

# "A red door" or words like it, written by the author of this test.
WORDS = [("hi", "लाल दरवाज़ा"), ("bn", "লাল দরজা"), ("pa", "ਲਾਲ ਦਰਵਾਜ਼ਾ"), ("gu", "લાલ દરવાજો"), ("or", "ନାଲି କବାଟ"), ("ta", "சிவப்பு கதவு"),
         ("te", "ఎరుపు తలుపు"), ("kn", "ಕೆಂಪು ಬಾಗಿಲು"), ("ml", "ചുവന്ന വാതിൽ"), ("si", "රතු දොර"), ("th", "ประตูสีแดง"), ("lo", "ປະຕູສີແດງ"),
         ("km", "ទ្វារក្រហម"), ("my", "တံခါးနီ"), ("he", "דלת אדומה"), ("ar", "باب أحمر"), ("zh-Hant", "紅色的門"), ("ja", "赤い扉のそば"), ("ko", "빨간 문")]
HEAD = '<?xml version="1.0" encoding="utf-8"?>\n<html xmlns="http://www.w3.org/1999/xhtml" xml:lang="en"><head><title>t</title></head><body>'
line = lambda k, w: f'<p>The lamp stood near the <span xml:lang="{k}" lang="{k}">{w}</span> of the house.</p>'
chapters = [HEAD + f"<h2>{k}</h2>" + line(k, w) * 6 + "</body></html>" for k, w in WORDS]
chapters.append(HEAD + "<h2>All</h2>" + "".join(line(k, w) for k, w in WORDS) + "</body></html>")
ids = range(len(chapters))
with zipfile.ZipFile(sys.argv[1], "w") as z:
    z.writestr("mimetype", "application/epub+zip")
    z.writestr("META-INF/container.xml", '<?xml version="1.0"?><container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles><rootfile full-path="c.opf" media-type="application/oebps-package+xml"/></rootfiles></container>')
    z.writestr("c.opf", '<?xml version="1.0"?><package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="i"><metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:identifier id="i">all-scripts</dc:identifier><dc:title>All Scripts</dc:title><dc:language>en</dc:language></metadata><manifest>'
               + "".join(f'<item id="c{i}" href="c{i}.xhtml" media-type="application/xhtml+xml"/>' for i in ids) + "</manifest><spine>" + "".join(f'<itemref idref="c{i}"/>' for i in ids) + "</spine></package>")
    for i in ids:
        z.writestr(f"c{i}.xhtml", chapters[i])

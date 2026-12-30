"""Books for the tests of Chinese and Japanese: the same text for each region,
horizontal and vertical.

    make.py OUT_DIR      writes <language>.epub and <language>-v.epub, and the pages as HTML for a browser
"""
import os
import sys
import zipfile

# Sentences of the author of this test, not of a book.
CHINESE = {
    "zh-Hans": ["他说：「好。」然后（慢慢地）走了。", "「真的吗？」「是的，」她答道：「明天，后天；都可以！」", "他读了《红色的门》、《海边》（第二版）。", "骨头直接放进门里，角落里有一本今年的书。", "一共１２个人，2026年10月到了ABC车站——很远……真的“很远”。"],
    "zh-Hant": ["他說：「好。」然後（慢慢地）走了。", "「真的嗎？」「是的，」她答道：「明天，後天；都可以！」", "他讀了《紅色的門》、《海邊》（第二版）。", "骨頭直接放進門裡，角落裡有一本今年的書。", "一共１２個人，2026年10月到了ABC車站——很遠……真的“很遠”。"],
    "ja": ["彼は「はい。」と言って、（ゆっくり）歩いた。", "「本当？」「ええ、」と彼女：「明日、明後日！」", "『赤い扉』、《海辺》（第二版）を読んだ。", "骨と直と角、今年の本。ちょっとニャーと鳴いた。", "全部で１２人、2026年10月にABC駅へ——遠い……“とても遠い”。"],
}
CHINESE["zh-Hant-HK"] = CHINESE["zh-Hant"]
EXTRA = {
    "ruby": '<p>{0}<ruby>{1}<rt>{2}</rt></ruby>{0}</p>',
    "dots": '<p>{0}<em style="font-style: normal; -webkit-text-emphasis-style: {3}; text-emphasis-style: {3}">{1}{1}</em>{0}</p>',
}


def page(language, vertical):
    lines = CHINESE[language]
    body = "".join(f"<p>{t}</p>" for t in lines)
    body += "<p>" + "".join(lines) + "</p>"
    a, b, c = ("本", "漢字", "かんじ") if language == "ja" else ("书", "汉字", "hànzì") if language == "zh-Hans" else ("書", "漢字", "hànzì")
    body += EXTRA["ruby"].format(a, b, c)
    for mark in ("filled sesame", "open sesame", "filled dot", "open circle", "filled double-circle", "open triangle", "'※'"):
        body += EXTRA["dots"].format(a, b, c, mark)
    style = "body { text-align: justify; margin: 0 } p { margin: 0; text-indent: 1em }" + (" html { writing-mode: vertical-rl; -webkit-writing-mode: vertical-rl; -epub-writing-mode: vertical-rl }" if vertical else "")
    return (f'<?xml version="1.0" encoding="utf-8"?>\n<html xmlns="http://www.w3.org/1999/xhtml" xml:lang="{language}" lang="{language}"><head><title>t</title>'
            f"<style>{style}</style></head><body>{body}</body></html>")


def book(path, language, vertical):
    with zipfile.ZipFile(path, "w") as z:
        z.writestr("mimetype", "application/epub+zip")
        z.writestr("META-INF/container.xml", '<?xml version="1.0"?><container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles><rootfile full-path="c.opf" media-type="application/oebps-package+xml"/></rootfiles></container>')
        ppd = ' page-progression-direction="rtl"' if vertical else ""
        z.writestr("c.opf", f'<?xml version="1.0"?><package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="i"><metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:identifier id="i">cjk-{language}-{vertical}</dc:identifier><dc:title>cjk {language}</dc:title><dc:language>{language}</dc:language></metadata><manifest><item id="a" href="a.xhtml" media-type="application/xhtml+xml"/></manifest><spine{ppd}><itemref idref="a"/></spine></package>')
        z.writestr("a.xhtml", page(language, vertical))


if __name__ == "__main__":
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    for language in CHINESE:
        for vertical in (False, True):
            name = language + ("-v" if vertical else "")
            book(f"{out}/{name}.epub", language, vertical)
            with open(f"{out}/{name}.html", "w") as f:
                f.write(page(language, vertical).split("\n", 1)[1])

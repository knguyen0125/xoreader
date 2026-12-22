// The sample book of the preview, and the characters that a book uses. With
// only these characters, all sizes of a family are built in a moment.
import { FIGURES, F_LIGATURES, LETTERS, SMALL_CAPS } from './blocks.ts'
import { unzipText, zip } from './zip.ts'

const page = (title: string, body: string) => `<?xml version="1.0" encoding="utf-8"?>
<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops" xml:lang="en"><head><title>${title}</title>
<link rel="stylesheet" href="book.css"/></head><body>${body}</body></html>`

const CSS = `
h1 { font-size: 1.6em; text-align: center; margin: 2em 0 0.4em; font-weight: normal }
h2 { font-size: 1.15em; margin: 1.2em 0 0.5em }
h1 + p { text-align: center; margin-bottom: 1.6em }
p { margin: 0; text-indent: 1.2em; text-align: justify }
h1 + p, h2 + p, .first, .left { text-indent: 0 }
.left { text-align: left }
.first::first-letter { float: left; font-size: 1.93em; line-height: 1; padding-right: 0.06em }
.sc { font-variant: small-caps; font-variant-numeric: oldstyle-nums }
.old { font-variant-numeric: oldstyle-nums }
.note { font-size: 0.8em; margin-top: 0.8em }
`

const TEXT = page('Text', `
<h1>The Lamp Room</h1><p class="sc">Chapter xii · 1897</p>
<p class="first"><span class="sc">The keeper</span> climbed the stairs at five, as on every evening, with the oil can in one hand and
the brass key in the other. Of the forty-two lamps along that coast, his was the first to be lit.</p>
<p>“Is it difficult?” the girl asked. “<i>Difficult</i> is a word for offices,” he said. “This is only <b>work</b>, and the
wind is <b><i>off</i></b> the land tonight.” AVAST, Toby; WAVE to Yvonne.</p>
<p>He wrote the hour in the book: <span class="old">6:47, 3 February 1897, wind 25 knots</span>. Then he wound the clockwork,
wiped the glass, and waited for the dark.<sup>1</sup></p>
<h2>Of Oil and Glass</h2>
<p>Each lens has 1,234 pieces, ½ of them flat. Clean them twice a day; a finger mark dims the light by as much as fog.</p>
<p class="note">1. The dark comes at 5:12 in December.</p>`)

const LANGUAGES = page('Languages', `
<h2>Languages</h2>
<p class="left"><b>Tiếng Việt.</b> Người giữ đèn bước lên cầu thang lúc năm giờ, như mọi buổi chiều. <i>Gió thổi từ đất liền.</i></p>
<p class="left"><b>Français.</b> Où est la clé ? À côté de l’œuvre, naïve et déjà reçue.</p>
<p class="left"><b>Deutsch.</b> Die Größe der Öllampe überraschte ihn; „schön“, sagte er.</p>
<p class="left"><b>Polski, Čeština.</b> Zażółć gęślą jaźń. Příliš žluťoučký kůň.</p>
<p class="left"><b>Ελληνικά.</b> Ὁ φύλαξ ἀνέβη τὴν κλίμακα. Ο φύλακας ανέβηκε.</p>
<p class="left"><b>Русский.</b> Смотритель поднялся по лестнице в пять часов. <i>Ветер стих.</i></p>
<p class="left"><b>中文.</b> 守灯人每天五点上楼。守燈人每天五點上樓。</p>
<p class="left"><b>日本語.</b> 灯台守は五時に階段を上った。</p>
<p class="left"><b>한국어.</b> 등대지기는 다섯 시에 계단을 올랐다.</p>
<p class="left"><b>עברית.</b> שומר המגדלור</p>
<h2>Signs</h2>
<p class="left">“ ” ‘ ’ « » – — … † ‡ § ¶ © ® ™ ° № ℞ → ← ↑ ↓ ± × ÷ ≠ ≤ ≥ ∞ ★ ☆ ♪ ✓ €&#160;£&#160;¥&#160;₫</p>`)

/** A small EPUB. `text`: paragraphs of plain text in place of the sample pages. */
export function sampleBook(text = ''): Uint8Array<ArrayBuffer> {
  const plain = text.replace(/[&<>]/g, (c) => `&#${c.charCodeAt(0)};`).replace(/[\0-\x08\x0b\x0c\x0e-\x1f]/g, '')
  const pages = text.trim()
    ? [page('Text', plain.split(/\n+/).filter((p) => p.trim()).map((p, i) => `<p${i ? '' : ' class="left"'}>${p}</p>`).join('\n'))]
    : [TEXT, LANGUAGES]
  const items = pages.map((_, i) => `<item id="p${i}" href="p${i}.xhtml" media-type="application/xhtml+xml"/>`).join('')
  const file = (name: string, content: string) => ({ name, data: new TextEncoder().encode(content) })
  return zip([
    file('mimetype', 'application/epub+zip'),
    file('META-INF/container.xml', '<?xml version="1.0"?><container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">' +
      '<rootfiles><rootfile full-path="book.opf" media-type="application/oebps-package+xml"/></rootfiles></container>'),
    file('book.opf', '<?xml version="1.0"?><package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="id">' +
      '<metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:identifier id="id">sample</dc:identifier><dc:title>Sample</dc:title>' +
      `<dc:language>en</dc:language></metadata><manifest>${items}<item id="css" href="book.css" media-type="text/css"/></manifest>` +
      `<spine>${pages.map((_, i) => `<itemref idref="p${i}"/>`).join('')}</spine></package>`),
    file('book.css', CSS),
    ...pages.map((content, i) => file(`p${i}.xhtml`, content)),
  ])
}

/** Every character that a font can need for this text, the private ones of small caps and figures included. */
export function charactersOf(texts: string[]): Set<number> {
  const out = new Set<number>()
  // What the engine writes itself: list markers, hyphens, quotes, the sign for a missing letter.
  for (const c of ' -‐‑–—•◦▪“”‘’…⁄0123456789.\u00a0\u00ad\ufffd') out.add(c.codePointAt(0)!)
  for (const text of texts) {
    const plain = text.replace(/&#(x[0-9a-f]+|\d+);/gi, (_, n: string) => {
      const cp = n[0].toLowerCase() === 'x' ? parseInt(n.slice(1), 16) : Number(n)
      return cp <= 0x10ffff ? String.fromCodePoint(cp) : ''
    })
    for (const c of plain) out.add(c.codePointAt(0)!)
  }
  for (const cp of [...out]) {
    const c = String.fromCodePoint(cp)
    for (const other of c.toUpperCase() + c.toLowerCase()) out.add(other.codePointAt(0)!)
  }
  LETTERS.forEach((letter, i) => out.has(letter) && out.add(SMALL_CAPS + i))
  for (const [base] of FIGURES) for (let d = 0; d < 10; d++) out.add(base + d)
  for (const [cp] of F_LIGATURES) out.add(cp)
  for (let cp = 0xfb01; cp <= 0xfb06; cp++) out.add(cp)
  return out
}

export const bookCharacters = async (epub: Uint8Array) =>
  charactersOf(await unzipText(epub, /\.(x?html?|xml)$/i))

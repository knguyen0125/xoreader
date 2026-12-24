// Run: node --test fonts/tests/   (test.sh does it)
import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { before, test } from 'node:test'
import { LETTERS, MONO, SMALL_CAPS, SMALL_CAPS_FLAG, SUPPORT_SIZE_FLAG, FIGURES, FIGURES_FLAG } from '../src/core/blocks.ts'
import { type StyleData, writeCpfont } from '../src/core/cpfont.ts'
import { FAMILIES, SOURCES } from '../src/core/families.ts'
import { loadFontCore } from '../src/core/ft.ts'
import { kernClasses } from '../src/core/kerning.ts'
import { fontRanges, parseRanges, without } from '../src/core/ranges.ts'
import { readCpfont } from '../src/core/read.ts'
import { bookCharacters, charactersOf, sampleBook } from '../src/core/sample.ts'
import { FontTables } from '../src/core/opentype.ts'
import { dropCapFactor, filesFor } from '../src/core/sizes.ts'
import { unzipText } from '../src/core/zip.ts'
import { OpenRecipe, type Recipe, checkName, filesOf, fontsOf } from '../src/core/recipe.ts'
import { ROOT, sourceFile } from '../src/node/files.ts'

const bytes: Record<string, Uint8Array> = {}
const build = (change: Partial<Recipe>, options: Partial<Recipe['options']>, size = 14) => {
  const recipe = { ...FAMILIES[0].recipe, characters: '0x20-0x7E, 0xE0-0x17F', ...change }
  const fonts = new OpenRecipe({ ...recipe, options: { ...recipe.options, ...options } }, (font) => bytes[font])
  try {
    return readCpfont(fonts.build(size))
  } finally {
    fonts.free()
  }
}
const cp = (c: string) => c.codePointAt(0)!
const smallCap = (c: string) => SMALL_CAPS + LETTERS.indexOf(cp(c))

before(async () => {
  await loadFontCore(readFileSync(new URL('../src/core/wasm/font_core.wasm', import.meta.url)))
  for (const font of fontsOf(FAMILIES[0].recipe)) bytes[font] = readFileSync(await sourceFile(font))
})

test('the private characters agree with the engine', () => {
  const header = (name: string) => readFileSync(`${ROOT}/engine/FreeInkBook/include/text/${name}`, 'utf8')
  const small = header('SmallCapsBlock.h')
  const list = /kLetters\[\]\s*=\s*\{(.*?)\};/s.exec(small)![1]
  assert.deepEqual(LETTERS, [...list.matchAll(/0x[0-9A-F]+/gi)].map((m) => Number(m[0])))
  assert.equal(SMALL_CAPS, Number(/PUA_BASE\s*=\s*(\w+)/.exec(small)![1]))
  assert.equal(SMALL_CAPS_FLAG, Number(/HEADER_FLAG\s*=\s*(\w+)/.exec(small)![1]))
  const figures = header('FigureBlock.h')
  const value = (name: string) => Number(new RegExp(`${name}\\s*=\\s*(\\w+)`).exec(figures)![1])
  assert.deepEqual(FIGURES.map(([base]) => base), ['OLDSTYLE', 'NUMERATOR', 'DENOMINATOR'].map(value))
  assert.equal(FIGURES_FLAG, value('HEADER_FLAG'))
  assert.equal(MONO, Number(/BASE\s*=\s*(\w+)/.exec(header('MonoBlock.h'))![1]))
})

test('characters: names, ranges, and wrong text', () => {
  assert.deepEqual(parseRanges('vietnamese, 0x2122 U+2100-214F'),
    [[0x1a0, 0x1b0], [0x1ea0, 0x1ef9], [0x2122, 0x2122], [0x2100, 0x214f]])
  assert.deepEqual(fontRanges('0x80-0x90,0x91'), [[0, 0x91], [0x2000, 0x206f], [0xfffd, 0xfffd]])
  assert.deepEqual(without([[1, 9]], 3, 4), [[1, 2], [5, 9]])
  for (const wrong of ['klingon', '0x50-0x40', '0x110000']) assert.throws(() => parseRanges(wrong), /Unknown characters/)
})

test('kerning classes keep every pair', () => {
  const pairs = new Map([[65 * 65536 + 86, -20], [66 * 65536 + 86, -20], [65 * 65536 + 87, 5]])
  const k = kernClasses(pairs, () => {})
  assert.deepEqual([k.leftCount, k.rightCount, [...k.matrix]], [2, 2, [-20, 5, -20, 0]])
})

test('too many kerning classes: small caps lose theirs first', () => {
  const pairs = new Map<number, number>([[65 * 65536 + 86, -20]])
  // 300 small caps with 300 different rows
  for (let i = 0; i < 300; i++) pairs.set((SMALL_CAPS + i) * 65536 + SMALL_CAPS + i, 100)
  const notes: string[] = []
  const k = kernClasses(pairs, (line) => notes.push(line))
  assert.equal(k.left.some(([c]) => c === 65), true)
  assert.ok(k.leftCount <= 255)
})

test('too many kerning classes: fallback and rare letters go before the common ones', () => {
  const pairs = new Map<number, number>([[65 * 65536 + 86, -20]])
  for (let i = 0; i < 300; i++) pairs.set((0x400 + i) * 65536 + 0x400 + i, 100)
  const notes: string[] = []
  const log = (line: string) => notes.push(line)
  assert.deepEqual(kernClasses(pairs, log, new Set([65, 86])).left, [[65, 1]])
  assert.match(notes[0], /letters of the font itself/)
  assert.deepEqual(kernClasses(pairs, log).left, [[65, 1]]) // all of them are the font's own
  assert.match(notes[1], /only for Latin/)
})

test('equal images are stored once and read back the same', () => {
  const image = (n: number, value: number) =>
    ({ width: n, height: 4, left: 0, top: 4, advance: 16 * n, data: new Uint8Array(n).fill(value) })
  const kerning = kernClasses(new Map(), () => {})
  const style = (id: number, images: number[]): StyleData => ({
    id, ranges: [[65, 65 + images.length - 1]], glyphs: images.map((v) => image(8, v)), lineHeight: 30, ascender: 24,
    descender: -6, kerning, ligatures: [],
  })
  const styles = [style(0, [1, 2, 3, 1]), style(1, [4, 2, 5]), style(2, [1, 6, 7])]
  const [plain, shared] = [writeCpfont(styles, 0, false), writeCpfont(styles, 0, true)]
  assert.equal(plain.length - shared.length, 3 * 8) // two times 1, one time 2
  const [a, b] = [readCpfont(plain), readCpfont(shared)]
  styles.forEach((s, i) => s.glyphs.forEach((g, k) => {
    assert.deepEqual(a.styles[i].glyph(65 + k), g)
    assert.deepEqual(b.styles[i].glyph(65 + k), g)
  }))
})

test('small caps: of the font, from capitals, or none', () => {
  const [font, resized, none] = (['font', 'resized', 'none'] as const).map((smallCaps) => build({}, { smallCaps }))
  assert.equal(font.flags & SMALL_CAPS_FLAG, SMALL_CAPS_FLAG)
  assert.equal(none.flags & SMALL_CAPS_FLAG, 0)
  assert.equal(none.styles[0].glyph(smallCap('a')), null)
  const capital = font.styles[0].glyph(cp('H'))!
  for (const made of [font, resized]) {
    const small = made.styles[0].glyph(smallCap('h'))!
    assert.ok(small.height < capital.height && small.height > 0.7 * capital.height)
  }
  assert.notDeepEqual(font.styles[0].glyph(smallCap('h')), resized.styles[0].glyph(smallCap('h')))
})

test('figures and ligatures have the size of the text, also after small caps from capitals', () => {
  // The first converter drew these in italic at the size of the last small cap.
  const { styles } = build({}, {})
  for (const style of styles) {
    const x = style.glyph(cp('x'))!.height
    assert.ok(Math.abs(style.glyph(0xeb01)!.height - x) <= 1, `old-style 1 in style ${style.id}`)
    assert.ok(style.glyph(0xfb00)!.top >= style.glyph(cp('h'))!.top, `ff in style ${style.id}`)
    assert.equal(style.ligatures.get(cp('f') * 65536 + cp('f')), 0xfb00)
  }
})

test('kerning: AV is closer, and the same with and without shared images', () => {
  const [a, b] = [true, false].map((share) => build({}, { share }).styles[0])
  assert.ok(a.kerning(cp('A'), cp('V')) < 0)
  for (const l of 'ATVWvoy') for (const r of 'AVoya.') assert.equal(a.kerning(cp(l), cp(r)), b.kerning(cp(l), cp(r)))
})

test('weight and hinting change the letters', () => {
  const light = build({ styles: { regular: { font: 'bitter.ttf', axes: { wght: 300 } } } }, {})
  const bold = build({ styles: { regular: { font: 'bitter.ttf', axes: { wght: 900 } } } }, {})
  const ink = (f: typeof light) => f.styles[0].glyph(cp('H'))!.data.reduce((n, v) => n + v, 0)
  assert.ok(ink(bold) > 1.3 * ink(light))
  assert.notDeepEqual(build({}, { hinting: 'none' }).styles[0].glyph(cp('H')), build({}, {}).styles[0].glyph(cp('H')))
})

test('a font that supplies only some characters', () => {
  const { styles } = build({
    styles: { regular: { font: 'bitter.ttf', only: '0x41-0x43' } }, fallback: {}, common: [], characters: '0x41-0x5A',
  }, { smallCaps: 'none', figures: false })
  assert.deepEqual(styles[0].ranges, [[0x41, 0x43]])
})

test('letters for code: one width, upright, bold with bold text, and no kerning', () => {
  const { styles } = build({ characters: 'monospace' }, {})
  const mono = (c: string) => MONO + cp(c) - 0x20
  for (const style of styles) {
    const width = style.glyph(mono('i'))!.advance
    for (let c = 0x20; c < 0x7f; c++) assert.equal(style.glyph(MONO + c - 0x20)!.advance, width, String.fromCharCode(c))
    assert.equal(style.kerning(mono('A'), mono('V')), 0)
    assert.equal(style.glyph(MONO + 0x5f), null)
  }
  assert.deepEqual(styles[2].glyph(mono('a')), styles[0].glyph(mono('a')))
  assert.deepEqual(styles[3].glyph(mono('a')), styles[1].glyph(mono('a')))
  assert.notDeepEqual(styles[0].glyph(mono('a')), styles[1].glyph(mono('a')))
})

test('figures never come from a fallback font', () => {
  // Noto Sans Symbols2 has digits, but no old-style ones. Noto Serif has both.
  const fallback = { regular: [{ font: 'noto-serif.ttf', axes: { wght: 500 } }] }
  const figure = (font: string, only?: string) =>
    build({ styles: { regular: { font, only } }, fallback, common: [], characters: '0x20-0x7E' }, {}).styles[0].glyph(0xeb03)
  assert.equal(figure('NotoSansSymbols2-Regular.ttf'), null)
  assert.ok(figure('bitter.ttf'))
  assert.ok(figure('bitter.ttf', '0x41-0x5A'), 'the font of the digits supplies them')
})

test('a build for a preview has the same letters', () => {
  const recipe = FAMILIES[0].recipe
  const fonts = new OpenRecipe(recipe, (font) => bytes[font])
  const only = charactersOf(['Office <i>12</i> &#8212; Việt'])
  const small = readCpfont(fonts.build(12, { only }))
  const full = readCpfont(fonts.build(12))
  fonts.free()
  for (const c of [...'OfficeVệt12—', smallCap('f'), 0xeb01, 0xfb00]) {
    const cp = typeof c === 'number' ? c : c.codePointAt(0)!
    small.styles.forEach((style, i) => assert.deepEqual(style.glyph(cp), full.styles[i].glyph(cp), `U+${cp.toString(16)}`))
  }
  assert.equal(small.styles[0].glyph('Q'.charCodeAt(0)), null)
})

test('ZIP: the sample book can be read back, also a compressed one', async () => {
  const [text, languages] = await unzipText(sampleBook(), /p\d\.xhtml$/)
  assert.match(text, /The Lamp Room/)
  assert.match(languages, /Tiếng Việt/)
  assert.match((await unzipText(sampleBook('a < b & c\n\nnew'), /xhtml/))[0], /a &#60; b &#38; c<\/p>\n<p>new/)
  const book = readFileSync(`${ROOT}/build/se-probe.epub`)
  assert.ok((await bookCharacters(book)).size > 60)
  await assert.rejects(unzipText(new Uint8Array(50), /x/), /Not an EPUB/)
})

test('a reading size brings the files that it needs', () => {
  const bitter = new FontTables(bytes['bitter.ttf'], 'bitter')
  const sizes = (reading: number[]) => filesFor(reading, dropCapFactor(bitter)).map((f) => f.size)
  assert.deepEqual(sizes([14]), [10, 12, 14, 16, 20, 38])
  assert.deepEqual(sizes([12, 14, 16, 18]), [8, 10, 12, 14, 16, 18, 20, 22, 24, 33, 38, 44, 49])
  const files = filesFor([14, 16], dropCapFactor(bitter))
  assert.deepEqual(files.filter((f) => f.reading).map((f) => f.size), [14, 16])
  assert.deepEqual(files.find((f) => f.size === 16)!.reasons, ['small headings for 14', 'text'])
  assert.deepEqual(filesOf({ ...FAMILIES[0].recipe, sizes: [14, 30] }, bytes['bitter.ttf']).map((f) => [f.size, f.reading]),
    [[14, true], [30, false]])
})

test('a drop cap is one line higher than the capitals of the text', () => {
  const [text, cap] = [14, 38].map((size) => build({}, {}, size).styles[0])
  const wanted = text.lineHeight + text.glyph(cp('H'))!.height
  assert.ok(Math.abs(cap.glyph(cp('H'))!.height - wanted) <= 1)
})

test('line height: of the font, or another one with the space above and below', () => {
  const [own, wide] = [undefined, 1.5].map((lineHeight) => build({}, { lineHeight }).styles[0])
  assert.equal(own.lineHeight, 35) // 1.2 x 14 pt
  assert.equal(wide.lineHeight, 44)
  assert.deepEqual([wide.ascender - own.ascender, own.descender - wide.descender], [5, 4])
  const recipe = FAMILIES[0].recipe
  const files = filesOf({ ...recipe, options: { ...recipe.options, lineHeight: 1.5 } }, bytes['bitter.ttf'])
  assert.equal(files.at(-1)!.size, 44) // the drop cap follows
})

test('only reading sizes have no mark', () => {
  assert.equal(build({}, {}, 14).flags & SUPPORT_SIZE_FLAG, 0)
  assert.equal(build({}, {}, 16).flags & SUPPORT_SIZE_FLAG, SUPPORT_SIZE_FLAG)
})

test('wrong files and names', () => {
  const styles = { regular: { font: 'text' } }
  bytes.text = new TextEncoder().encode('This is no font, but it has more than twelve bytes.')
  assert.throws(() => build({ styles }, {}), /not a TTF or OTF font/)
  assert.equal(checkName('XO-Bitter'), null)
  for (const name of ['', '-a', 'a b', 'a/b', 'x'.repeat(32)]) assert.ok(checkName(name))
})

test('each family has known sources and a valid name', () => {
  for (const { recipe } of FAMILIES) {
    assert.equal(checkName(recipe.name), null)
    for (const font of fontsOf(recipe)) assert.ok(SOURCES[font], font)
  }
})

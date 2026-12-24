// The fonts of XOReader: where the files come from, and how each family is
// built. A new family needs no other code.
//
// The addresses are fixed versions, and each download is checked with its
// SHA-256. All fonts have the SIL Open Font License 1.1.
import { DEFAULT_OPTIONS, type FontRef, type Recipe } from './recipe.ts'

export interface Source {
  url: string
  sha256: string
  /** For people. */
  title: string
}

const google = 'https://raw.githubusercontent.com/google/fonts/1179807583d5/ofl/'
const wenkai = 'https://github.com/lxgw/LxgwWenKai/releases/download/v1.530/'
// The files of crosspoint-tools (its SOURCES.md says where they come from).
const cjkSans = 'https://raw.githubusercontent.com/notofonts/noto-cjk/523d033d6cb47f4a80c58a35753646f5c3608a78/Sans/OTF/TraditionalChinese/'
const cjkSerif = 'https://raw.githubusercontent.com/notofonts/noto-cjk/9b0f1436e455d902de067a2501422e5dc71ad16b/Serif/OTF/TraditionalChinese/'
const crosspoint = 'https://raw.githubusercontent.com/crosspoint-reader/crosspoint-tools/' +
  'a7ae0fa67e506ed53938c5879947206e8f9b0ed1/scripts/font-builder/default-fallback-fonts/'

const FALLBACKS: Record<string, string> = {
  'NotoSans-Regular.ttf': 'b85c38ecea8a7cfb39c24e395a4007474fa5a4fc864f6ee33309eb4948d232d5',
  'NotoSansHebrew-Regular.ttf': 'a7fa16fffb27bedb060a0866267c29e9859aeb9c21cc33f5b3aaf6eb062eca85',
  'NotoSansArmenian-Regular.ttf': 'c3332abfe298018517d7f5b687a9c0f5c92f163ea9258f23934eaa7a9378f40e',
  'NotoSansGeorgian-Regular.ttf': 'b36ab61cbdd820ffd32f957f704f5bf0c53655e820b7a64001091058919a11a6',
  'NotoSansEthiopic-Regular.ttf': 'e3a81ca66eb6d6b1a50a287c1dba18195541f69e0986f8b49a42658aa592ff0d',
  'NotoSansCherokee-Regular.ttf': 'b1fc4e947c0647dc79e88a6583c3b50d81d533732cd9be821d4d4999def842cd',
  'NotoSansTifinagh-Regular.ttf': '72066fbbf300dc08644b1f1a30fa25b205c9c15c82e1566d1f4aae2ebf00659c',
  'NotoSansCoptic-Regular.ttf': '7f3e5f77493cdcd27ac58a5a647572e59fd1b62496d7b998b0101846a20b727a',
  'NotoSansMath-Regular.ttf': '80b61fd613d3519197e64fff6f7e71fdc7f3e6526440ea4115b554ef7fd59af7',
  'NotoSansSymbols-Regular.ttf': '8f02f31959bbdf6061547a188248e13f84dc5fdd940326ec494675f453f072bb',
  'NotoSansSymbols2-Regular.ttf': '630846d528dbe4c4981370a4d0a9475a1fd1491a129bb411f8e157cdb5de13c6',
  'NotoEmoji-Regular.ttf': '575bc0aa43e620a0c440a07010c30f3b3b70148bd89679162040bfda08fe3856',
  'NotoSansCJKtc-Regular.otf': 'dce08bd4fd91aa8aa76ed8fea4b694c2dfb8550f67871e326843212ddbeb88b4',
  'NotoSansCJKsc-Regular.otf': '2c76254f6fc379fddfce0a7e84fb5385bb135d3e399294f6eeb6680d0365b74b',
}

export const SOURCES: Record<string, Source> = {
  'bitter.ttf': {
    title: 'Bitter', url: google + 'bitter/Bitter%5Bwght%5D.ttf',
    sha256: 'ef2b9a711fb02f1e5823b34da1b7450e0fc76793b7d733a8b41006e24916d4a7',
  },
  'bitter-italic.ttf': {
    title: 'Bitter Italic', url: google + 'bitter/Bitter-Italic%5Bwght%5D.ttf',
    sha256: '5e6e0af503171c9d7b4be7a22c16f474d7a638cf83a80051d825bcc58d664bc3',
  },
  'noto-sans.ttf': {
    title: 'Noto Sans', url: google + 'notosans/NotoSans%5Bwdth,wght%5D.ttf', sha256: 'bfb7bb691513f12e734dc346c03a03f784912432d7e3fa8e56efcf906fe86b3d',
  },
  'noto-sans-italic.ttf': {
    title: 'Noto Sans Italic', url: google + 'notosans/NotoSans-Italic%5Bwdth,wght%5D.ttf', sha256: '58e6e0ebd1931b29a365aa2d3e2ee9a9e831a3af7cf3ad1462d4e72154f0b291',
  },
  'noto-sans-mono.ttf': {
    title: 'Noto Sans Mono', url: google + 'notosansmono/NotoSansMono%5Bwdth,wght%5D.ttf',
    sha256: '2cb2adb378a8f574213e23df697050b83c54c27df465a2015552740b2769a081',
  },
  'noto-serif.ttf': {
    title: 'Noto Serif', url: google + 'notoserif/NotoSerif%5Bwdth,wght%5D.ttf',
    sha256: '4d8e6761424656867019081a1a01336f3cb086982682698714054fc33f782713',
  },
  'noto-serif-italic.ttf': {
    title: 'Noto Serif Italic', url: google + 'notoserif/NotoSerif-Italic%5Bwdth,wght%5D.ttf',
    sha256: 'e87acbc6c0efd0d9a20d6a8cbbda2b266c14be3a3a6f5af8ec9d7b2460570ad1',
  },
  'wenkai-regular.ttf': {
    title: 'LXGW WenKai', url: wenkai + 'LXGWWenKai-Regular.ttf',
    sha256: '2d73eea94ad808999d90c0000c239a84a33b09d4bc6ab6c5b8bbf1eda8a7fc8b',
  },
  'wenkai-medium.ttf': {
    title: 'LXGW WenKai Medium', url: wenkai + 'LXGWWenKai-Medium.ttf',
    sha256: 'f4b8a34d1f838fe411540cb7c97b1c384ac9738a876c4104500bc42508b2312a',
  },
  'NotoSansCJKtc-Bold.otf': {
    title: 'Noto Sans CJK Bold', url: cjkSans + 'NotoSansCJKtc-Bold.otf',
    sha256: '3ee160e5015106e3ec1a394301df54fa9bbbf8a251519984aec5c0abc50840c0',
  },
  'NotoSerifCJKtc-Medium.otf': {
    title: 'Noto Serif CJK Medium', url: cjkSerif + 'NotoSerifCJKtc-Medium.otf',
    sha256: 'da0a79ee44322329dd9ff87d2cc878dc897c5180195e3f9b6cd4c8569781e887',
  },
  'NotoSerifCJKtc-Bold.otf': {
    title: 'Noto Serif CJK Bold', url: cjkSerif + 'NotoSerifCJKtc-Bold.otf',
    sha256: 'a4441a76dbf56719600c5dcbd5b5e5a068a20944cc41c959487a657133576ee6',
  },
  ...Object.fromEntries(Object.entries(FALLBACKS).map(([file, sha256]) => [file, {
    title: file.replace(/^Noto(Sans)?(.*)-Regular.*$/, (_, sans, script) => `Noto ${sans ?? ''} ${script}`)
      .replace(/ +/g, ' ').trim(),
    url: crosspoint + file, sha256,
  }])),
}

/** `letterlike` is U+2100-U+214F. `greek` has the polytonic letters. */
export const LATIN = 'reading, vietnamese, greek, letterlike, phonetic, signs, monospace'
/** Also scripts whose letters need no rules: one character, one image. */
export const CJK = 'cjk-sc, cjk-tc, cjk-jp, cjk-signs, hangul, hebrew, emoji, armenian, georgian, ethiopic, cherokee'

/**
 * The letters for code. A narrow width, because a page has few letters in a
 * line. Italic code is upright: Noto Sans Mono has no italic.
 */
const mono = (wght: number): FontRef => ({ font: 'noto-sans-mono.ttf', axes: { wdth: 70, wght }, only: 'monospace' })
const MONO: Recipe['fallback'] = { regular: [mono(450)], bold: [mono(700)], bolditalic: [mono(700)] }
const withMono = (fallback: Recipe['fallback']): Recipe['fallback'] =>
  ({ ...fallback, ...Object.fromEntries((['regular', 'bold', 'bolditalic'] as const).map((s) => [s, [...(fallback[s] ?? []), ...MONO[s]!]])) })

/** Noto Serif in the same style: Greek, combining marks and rare Latin letters. */
export const SERIF_FALLBACK: Recipe['fallback'] = withMono({
  regular: [{ font: 'noto-serif.ttf', axes: { wght: 500 } }],
  bold: [{ font: 'noto-serif.ttf', axes: { wght: 700 } }],
  italic: [{ font: 'noto-serif-italic.ttf', axes: { wght: 500 } }],
  bolditalic: [{ font: 'noto-serif-italic.ttf', axes: { wght: 700 } }],
})

/**
 * The fonts for Chinese, Japanese and Korean, in the style of the family. They
 * supply only these characters, or they would also supply signs.
 * LXGW WenKai looks like writing with a brush, and has no Korean.
 */
const cjkFont = (font: string, only = 'cjk-sc, cjk-tc, cjk-jp, hangul'): FontRef => ({ font, only })
const WENKAI = [cjkFont('wenkai-regular.ttf', 'cjk-sc, cjk-tc'), cjkFont('wenkai-medium.ttf', 'cjk-sc, cjk-tc')]
const SANS_CJK = [cjkFont('NotoSansCJKtc-Regular.otf'), cjkFont('NotoSansCJKtc-Bold.otf')]
const SERIF_CJK = [cjkFont('NotoSerifCJKtc-Medium.otf'), cjkFont('NotoSerifCJKtc-Bold.otf')]
const isCjkFont = (ref: FontRef) => Boolean(ref.only) && [...WENKAI, ...SANS_CJK, ...SERIF_CJK].some((r) => r.font === ref.font)

/** The fallback fonts of the styles with CJK fonts, or without them. */
export function cjkFallback(recipe: Pick<Recipe, 'styles' | 'fallback'>, on = true): Recipe['fallback'] {
  const own = recipe.styles.regular.font
  const [regular, bold] = own.startsWith('noto-serif') ? SERIF_CJK : own.startsWith('noto-sans') ? SANS_CJK : WENKAI
  const list = (style: keyof Recipe['fallback'], font: FontRef) =>
    [...(recipe.fallback[style] ?? []).filter((r) => !isCjkFont(r)), ...(on ? [font] : [])]
  return {
    regular: list('regular', regular), bold: list('bold', bold), italic: list('italic', regular),
    bolditalic: list('bolditalic', bold),
  }
}

const refs = (...fonts: string[]): FontRef[] => fonts.map((font) => ({ font }))
export const COMMON = refs(
  'NotoSans-Regular.ttf', 'NotoSansSymbols-Regular.ttf', 'NotoSansSymbols2-Regular.ttf', 'NotoSansMath-Regular.ttf')
/** Also mathematical signs, which Noto Sans does not have. Noto Serif has them. */
export const COMMON_MATH = refs(
  'NotoSans-Regular.ttf', 'NotoSansMath-Regular.ttf', 'NotoSansSymbols-Regular.ttf', 'NotoSansSymbols2-Regular.ttf')
export const COMMON_CJK = refs(...Object.keys(FALLBACKS))

const bitter: Recipe = {
  name: 'XO-Bitter',
  reading: [14],
  characters: LATIN,
  styles: {
    regular: { font: 'bitter.ttf', axes: { wght: 500 } },
    bold: { font: 'bitter.ttf', axes: { wght: 700 } },
    italic: { font: 'bitter-italic.ttf', axes: { wght: 500 } },
    bolditalic: { font: 'bitter-italic.ttf', axes: { wght: 700 } },
  },
  fallback: SERIF_FALLBACK,
  common: COMMON,
  options: DEFAULT_OPTIONS,
}

/** A Noto family: it has almost all letters itself. */
const noto = (name: string, font: string, regular: number): Recipe => ({
  ...bitter,
  name,
  styles: {
    regular: { font: `${font}.ttf`, axes: { wght: regular } },
    bold: { font: `${font}.ttf`, axes: { wght: 700 } },
    italic: { font: `${font}-italic.ttf`, axes: { wght: regular } },
    bolditalic: { font: `${font}-italic.ttf`, axes: { wght: 700 } },
  },
  fallback: MONO,
  common: COMMON_MATH,
})

const cjk = (recipe: Recipe): Recipe => ({
  ...recipe, name: `${recipe.name}-CJK`, characters: `${LATIN}, ${CJK}`, fallback: cjkFallback(recipe),
  common: COMMON_CJK,
})

export const FAMILIES: { recipe: Recipe; about: string }[] = [
  { recipe: bitter, about: 'Bitter Medium: a slab serif for screens' },
  { recipe: cjk(bitter), about: 'Bitter Medium with Chinese, Japanese and Korean' },
  {
    recipe: noto('XO-NotoSans', 'noto-sans', 400),
    about: 'Noto Sans: the default font, with small caps and old-style figures',
  },
  {
    recipe: noto('XO-NotoSerif', 'noto-serif', 500),
    about: 'Noto Serif Medium: a book font with thin and thick strokes',
  },
  { recipe: cjk(noto('XO-NotoSans', 'noto-sans', 400)), about: 'Noto Sans with Noto Sans CJK' },
  { recipe: cjk(noto('XO-NotoSerif', 'noto-serif', 500)), about: 'Noto Serif Medium with Noto Serif CJK' },
]

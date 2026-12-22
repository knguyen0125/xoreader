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
  ...Object.fromEntries(Object.entries(FALLBACKS).map(([file, sha256]) => [file, {
    title: file.replace(/^Noto(Sans)?(.*)-Regular.*$/, (_, sans, script) => `Noto ${sans ?? ''} ${script}`)
      .replace(/ +/g, ' ').trim(),
    url: crosspoint + file, sha256,
  }])),
}

/**
 * Point sizes at 150 DPI. A page uses the text size, and other sizes for
 * headings (up to 2 em), notes, small caps and drop caps.
 */
export const SIZES = [6, 7, 8, 10, 12, 14, 16, 18, 20, 22, 24, 27]

/** 0x2100-0x214F: letterlike symbols. `greek` has the polytonic letters. */
export const LATIN = 'reading, vietnamese, greek, 0x2100-0x214F'
export const CJK = 'cjk-sc, cjk-tc, cjk-jp, hangul, hebrew, emoji'

/** Noto Serif in the same style: Greek, combining marks and rare Latin letters. */
export const SERIF_FALLBACK: Recipe['fallback'] = {
  regular: [{ font: 'noto-serif.ttf', axes: { wght: 500 } }],
  bold: [{ font: 'noto-serif.ttf', axes: { wght: 700 } }],
  italic: [{ font: 'noto-serif-italic.ttf', axes: { wght: 500 } }],
  bolditalic: [{ font: 'noto-serif-italic.ttf', axes: { wght: 700 } }],
}

/** LXGW WenKai for Chinese: only these characters, or it would also supply Latin letters. */
export const WENKAI: Record<'regular' | 'medium', FontRef> = {
  regular: { font: 'wenkai-regular.ttf', only: 'cjk-sc, cjk-tc' },
  medium: { font: 'wenkai-medium.ttf', only: 'cjk-sc, cjk-tc' },
}

export function withCjk(fallback: Recipe['fallback']): Recipe['fallback'] {
  const add = (style: keyof Recipe['fallback'], font: FontRef) => [...(fallback[style] ?? []), font]
  return {
    regular: add('regular', WENKAI.regular), bold: add('bold', WENKAI.medium),
    italic: add('italic', WENKAI.regular), bolditalic: add('bolditalic', WENKAI.medium),
  }
}

const refs = (...fonts: string[]): FontRef[] => fonts.map((font) => ({ font }))
export const COMMON = refs('NotoSans-Regular.ttf', 'NotoSansSymbols-Regular.ttf', 'NotoSansSymbols2-Regular.ttf')
/** Also mathematical signs, which Noto Sans does not have. Noto Serif has them. */
export const COMMON_MATH = refs(
  'NotoSans-Regular.ttf', 'NotoSansMath-Regular.ttf', 'NotoSansSymbols-Regular.ttf', 'NotoSansSymbols2-Regular.ttf')
export const COMMON_CJK = refs(...Object.keys(FALLBACKS))

const bitter: Recipe = {
  name: 'XO-Bitter',
  sizes: SIZES,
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

const cjk = (recipe: Recipe): Recipe => ({
  ...recipe, name: `${recipe.name}-CJK`, characters: `${LATIN}, ${CJK}`, fallback: withCjk(recipe.fallback),
  common: COMMON_CJK,
})

export const FAMILIES: { recipe: Recipe; about: string }[] = [
  { recipe: bitter, about: 'Bitter Medium: a slab serif for screens' },
  { recipe: cjk(bitter), about: 'Bitter Medium with Chinese, Japanese and Korean' },
  {
    recipe: {
      ...bitter,
      name: 'XO-NotoSans',
      styles: {
        regular: { font: 'noto-sans.ttf', axes: { wght: 400 } },
        bold: { font: 'noto-sans.ttf', axes: { wght: 700 } },
        italic: { font: 'noto-sans-italic.ttf', axes: { wght: 400 } },
        bolditalic: { font: 'noto-sans-italic.ttf', axes: { wght: 700 } },
      },
      fallback: {},
      common: COMMON_MATH,
    },
    about: 'Noto Sans: the default font, with small caps, old-style figures and all sizes',
  },
]

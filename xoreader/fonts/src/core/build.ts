// Builds one size of a font family: finds the source of each character, draws
// it, and collects kerning and ligatures.
import {
  F_LIGATURES, FIGURES_END, FIGURES_FLAG, FIGURES_START, SMALL_CAPS, SMALL_CAPS_END, SMALL_CAPS_FLAG,
  SUPPORT_SIZE_FLAG,
  digitOf,
} from './blocks.ts'
import { type StyleData, writeCpfont } from './cpfont.ts'
import { AUTOHINT, DARKEN, type GlyphImage, NO_HINTING, RECENTRE } from './ft.ts'
import { kernClasses } from './kerning.ts'
import type { PairMap } from './opentype.ts'
import { type Range, without } from './ranges.ts'
import { type FontSource, type SmallCaps, hasKerning } from './source.ts'

export interface DrawOptions {
  /** auto: FreeType fits the letters to the pixels. font: the instructions of the font. none: no change. */
  hinting: 'auto' | 'font' | 'none'
  darken: boolean
  recentre: boolean
  smallCaps: SmallCaps
  figures: boolean
  share: boolean
  /** Line height / size. Without it: the value of the font. */
  lineHeight?: number
}

export interface StyleSources {
  /** 0 regular, 1 bold, 2 italic, 3 bold italic */
  id: number
  /** The font of the style first, then its fallback fonts in order. */
  sources: FontSource[]
}

/** The characters of a file: the requested ones and the private ones. */
function withBlocks(ranges: Range[], options: DrawOptions): Range[] {
  let out = without(without(ranges, SMALL_CAPS, SMALL_CAPS_END), FIGURES_START, FIGURES_END)
  if (options.smallCaps !== 'none') out.push([SMALL_CAPS, SMALL_CAPS_END])
  if (options.figures) out.push([FIGURES_START, FIGURES_END])
  for (const [cp] of F_LIGATURES) if (!out.some(([s, e]) => cp >= s && cp <= e)) out.push([cp, cp])
  return out.sort((a, b) => a[0] - b[0])
}

export interface BuildCalls {
  log?: (line: string) => void
  /** 0 to 1 */
  progress?: (done: number) => void
  /** Not a reading size, see sizes.ts. */
  support?: boolean
  /** For a preview: no other characters, private ones included. */
  only?: Set<number>
}

export function buildSize(
  styles: StyleSources[], points: number, ranges: Range[], options: DrawOptions,
  { log = () => {}, progress = () => {}, support = false, only }: BuildCalls = {},
): Uint8Array<ArrayBuffer> {
  const flags = (options.hinting === 'auto' ? AUTOHINT : options.hinting === 'none' ? NO_HINTING : 0) |
    (options.recentre ? RECENTRE : 0) | (options.darken ? DARKEN : 0)
  const wanted = withBlocks(ranges, options)
  const total = styles.length * wanted.reduce((n, [s, e]) => n + e - s + 1, 0)
  let done = 0
  // Styles that share a fallback font also share its images.
  const drawn = new Map<FontSource, Map<number, GlyphImage>>()

  const data = styles.map(({ id, sources }): StyleData => {
    const found: Range[] = []
    const glyphs: GlyphImage[] = []
    const characters = sources.map(() => new Set<number>())
    for (const [start, end] of wanted) {
      let open = false
      for (let cp = start; cp <= end; cp++) {
        if (++done % 2048 === 0) progress(done / total)
        if (only && !only.has(cp)) {
          open = false
          continue
        }
        // Old-style figures come from the font that has the digits, or not at all.
        const digit = digitOf(cp)
        const own = digit === undefined ? undefined : sources.find((source) => source.glyphs.has(digit))
        const s = sources.findIndex((source) => source.glyphs.has(cp) && (!own || source === own))
        if (s < 0) {
          open = false
          continue
        }
        characters[s].add(cp)
        glyphs.push(draw(sources[s], cp))
        if (open) found.at(-1)![1] = cp
        else found.push([cp, cp])
        open = true
      }
    }

    const { face } = sources[0]
    face.setSize(points * 64)
    const pairs: PairMap = new Map()
    let ligatures: [number, number][] = []
    sources.forEach((source, s) => {
      if (!characters[s].size) return
      for (const [key, value] of source.kerning([...characters[s]].filter(hasKerning), points)) pairs.set(key, value)
      ligatures.push(...source.ligaturePairs(characters[s], log))
    })
    ligatures = ligatures.sort((a, b) => a[0] - b[0]).slice(0, 255)
    return { id, ranges: found, glyphs, ...lines(face.metrics()), kerning: kernClasses(pairs, log, characters[0]), ligatures }
  })

  // More or less space is shared by the top and the bottom of the line.
  function lines(own: { lineHeight: number; ascender: number; descender: number }) {
    if (!options.lineHeight) return own
    const lineHeight = Math.ceil((options.lineHeight * points * 150) / 72)
    const extra = lineHeight - own.lineHeight
    return { lineHeight, ascender: own.ascender + Math.ceil(extra / 2), descender: own.descender - Math.floor(extra / 2) }
  }

  function draw(source: FontSource, cp: number): GlyphImage {
    const glyph = source.glyphs.get(cp)!
    const size = source.size64(cp, points)
    const cache = drawn.get(source) ?? drawn.set(source, new Map()).get(source)!
    const key = glyph * 65536 + size
    let image = cache.get(key)
    if (!image) {
      source.face.setSize(size)
      image = source.face.render(glyph, flags)
      if (image.width > 255 || image.height > 255 || image.data.length > 0xffff) {
        log(`${source.label}: U+${cp.toString(16).toUpperCase()} is too large for the format, so it stays empty`)
        image = { ...image, width: 0, height: 0, left: 0, top: 0, data: new Uint8Array() }
      }
      image.advance = Math.max(0, Math.min(0xffff, image.advance))
      cache.set(key, image)
    }
    return image
  }

  progress(1)
  return writeCpfont(data,
    (options.smallCaps !== 'none' ? SMALL_CAPS_FLAG : 0) | (options.figures ? FIGURES_FLAG : 0) |
    (support ? SUPPORT_SIZE_FLAG : 0), options.share)
}

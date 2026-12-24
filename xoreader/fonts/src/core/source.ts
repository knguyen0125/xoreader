// One font file as a source of glyphs: which glyph, and which size of it, it
// has for a character, the private characters of small caps and figures included.
import {
  F_LIGATURES, FIGURES, FIGURES_END, FIGURES_START, LETTERS, MONO, MONO_END, SMALL_CAPS, isFigure, isMono, isSmallCap,
} from './blocks.ts'
import { Face } from './ft.ts'
import { int8, roundEven } from './numbers.ts'
import { FontTables, type PairMap } from './opentype.ts'
import type { Range } from './ranges.ts'

/** Small-cap height / capital height, for a font without small caps. */
const DEFAULT_SCALE = 0.8

export type SmallCaps = 'font' | 'resized' | 'none'

const STANDARD_LIGATURES = new Map([
  ['102,102', 0xfb00], ['102,105', 0xfb01], ['102,108', 0xfb02], ['102,102,105', 0xfb03], ['102,102,108', 0xfb04],
  ['383,116', 0xfb05], ['115,116', 0xfb06],
])

export interface SourceOptions {
  smallCaps: SmallCaps
  figures: boolean
  /** The source supplies only these characters. */
  only?: Range[]
}

export class FontSource {
  readonly label: string
  readonly face: Face
  readonly tables: FontTables
  /** Character -> glyph, private characters included. */
  readonly glyphs: Map<number, number>
  /** Small caps that are capitals, drawn at `scale` of the size. */
  readonly resized = new Set<number>()
  readonly scale: number
  readonly realSmallCaps: number
  private units: { wanted: string; pairs: PairMap } = { wanted: '', pairs: new Map() }

  constructor(bytes: Uint8Array, label: string, options: SourceOptions) {
    this.label = label
    this.tables = new FontTables(bytes, label)
    this.face = new Face(bytes, label)
    const all = this.tables.charmap()
    const { only } = options
    const own = new Map([...all].filter(([cp]) => !isSmallCap(cp) && !isFigure(cp) && !isMono(cp) &&
      (!only || only.some(([s, e]) => cp >= s && cp <= e))))
    this.glyphs = new Map(own)
    // A font for code supplies only the private characters.
    if (only?.some(([s]) => s === MONO)) {
      for (let cp = MONO; cp <= MONO_END; cp++) this.glyphs.set(cp, all.get(cp - MONO + 0x20) ?? 0)
    }

    const real = new Map<number, number>()
    const capitals = new Map<number, number>()
    if (options.smallCaps !== 'none') {
      const smcp = options.smallCaps === 'font' ? this.tables.singles('smcp') : new Map<number, number>()
      const tops: number[] = []
      LETTERS.forEach((letter, i) => {
        const lower = own.get(letter)
        if (!lower) return // the source that has the letter also supplies its small cap
        const upper = String.fromCodePoint(letter).toUpperCase()
        const capital = [...upper].length === 1 ? own.get(upper.codePointAt(0)!) : undefined
        const small = smcp.get(lower)
        if (small !== undefined) {
          real.set(SMALL_CAPS + i, small)
          if (letter < 0x80 && capital) {
            const [a, b] = [this.face.top(small), this.face.top(capital)]
            if (a && b) tops.push(a / b)
          }
        } else if (capital) {
          capitals.set(SMALL_CAPS + i, capital)
        }
      })
      tops.sort((a, b) => a - b)
      const half = tops.length >> 1
      this.scale = !tops.length ? DEFAULT_SCALE : tops.length % 2 ? tops[half] : (tops[half - 1] + tops[half]) / 2
    } else {
      this.scale = DEFAULT_SCALE
    }
    this.realSmallCaps = real.size
    for (const [cp, glyph] of real) this.glyphs.set(cp, glyph)
    for (const [cp, glyph] of capitals) {
      this.glyphs.set(cp, glyph)
      this.resized.add(cp)
    }

    if (options.figures) {
      for (const [base, feature] of FIGURES) {
        const subs = this.tables.singles(feature)
        for (let digit = 0; digit < 10; digit++) {
          const to = subs.get(own.get(0x30 + digit) ?? -1)
          if (to !== undefined) this.glyphs.set(base + digit, to)
        }
      }
    }
    const ligatures = this.tables.ligatures(['liga'])
    for (const [cp, letters] of F_LIGATURES) {
      if (own.has(cp) || only) continue
      const parts = [...letters].map((c) => own.get(c.codePointAt(0)!))
      const found = ligatures.find((l) => l.parts.length === parts.length && l.parts.every((g, i) => g === parts[i]))
      if (found) this.glyphs.set(cp, found.glyph)
    }
  }

  /** The size for a character, in 1/64 pt. */
  size64(cp: number, points: number): number {
    return this.resized.has(cp) ? roundEven(points * 64 * this.scale) : points * 64
  }

  /** Kerning between these characters in 1/16 px at `points`: left * 65536 + right -> value. */
  kerning(characters: Iterable<number>, points: number): PairMap {
    const byGlyph = new Map<number, number[]>()
    for (const cp of characters) {
      const glyph = this.glyphs.get(cp)
      if (glyph) byGlyph.get(glyph)?.push(cp) ?? byGlyph.set(glyph, [cp])
    }
    const scale = (points * 150) / 72 / this.tables.unitsPerEm
    const out: PairMap = new Map()
    // Every size has the same characters, so the tables are read once.
    const wanted = [...byGlyph.keys()].join()
    if (this.units.wanted !== wanted) this.units = { wanted, pairs: this.tables.kerning(new Set(byGlyph.keys())) }
    for (const [key, units] of this.units.pairs) {
      const value = int8(roundEven(units * scale * 16))
      if (!value) continue
      for (const left of byGlyph.get(Math.floor(key / 65536))!) {
        for (const right of byGlyph.get(key % 65536)!) {
          const small = this.resized.has(left) || this.resized.has(right)
          const v = small ? int8(roundEven(value * this.scale)) : value
          if (v) out.set(left * 65536 + right, v)
        }
      }
    }
    return out
  }

  /** Ligatures as chained pairs of characters: [first * 65536 + second, ligature]. */
  ligaturePairs(characters: Set<number>, log: (line: string) => void): [number, number][] {
    const characterOf = new Map<number, number>()
    for (const [cp, glyph] of this.glyphs) characterOf.set(glyph, cp)
    const rules = new Map<string, { parts: number[]; to: number }>()
    for (const { parts, glyph } of this.tables.ligatures(['liga', 'rlig'])) {
      const from = parts.map((g) => characterOf.get(g))
      if (from.some((cp) => cp === undefined)) continue
      const key = from.join()
      const to = characterOf.get(glyph) ?? STANDARD_LIGATURES.get(key)
      if (to === undefined) continue
      rules.set(key, { parts: from as number[], to })
    }
    for (const [key, { parts, to }] of rules) {
      if ([...parts, to].some((cp) => cp > 0xffff || !characters.has(cp))) rules.delete(key)
    }
    const pairs: [number, number][] = []
    for (const { parts, to } of rules.values()) if (parts.length === 2) pairs.push([parts[0] * 65536 + parts[1], to])
    for (const { parts, to } of rules.values()) {
      if (parts.length < 3) continue
      const start = rules.get(parts.slice(0, -1).join())
      if (start) pairs.push([start.to * 65536 + parts.at(-1)!, to])
      else log(`${this.label}: a ligature of ${parts.length} letters has no shorter one, so it is left out`)
    }
    return pairs
  }

  free(): void {
    this.face.free()
  }
}

/** Characters that get kerning. Others would need more than the 255 classes of the format. */
export function hasKerning(cp: number): boolean {
  if ((cp >= FIGURES_START && cp <= FIGURES_END) || isMono(cp)) return false
  if (F_LIGATURES.some(([l]) => l === cp)) return false
  return cp < 0x0530 || (cp >= 0x1e00 && cp <= 0x1fff) || (cp >= 0x2000 && cp <= 0x206f) ||
    (cp >= 0xfb00 && cp <= 0xfb06) || (cp >= 0xe000 && cp <= 0xf8ff)
}

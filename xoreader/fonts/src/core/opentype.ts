// The few OpenType tables that the font builder reads itself: cmap, names, axes,
// the substitutions for small caps, figures and ligatures, and pair kerning.
// Glyphs are numbers (glyph IDs) here.

/** left * 65536 + right -> value */
export type PairMap = Map<number, number>

export interface Axis {
  tag: string
  min: number
  value: number
  max: number
}

export interface Ligature {
  /** the glyphs that it replaces */
  parts: number[]
  glyph: number
}

export class FontTables {
  private readonly d: DataView
  readonly bytes: Uint8Array
  private readonly tables = new Map<string, number>()

  constructor(bytes: Uint8Array, label: string) {
    this.bytes = bytes
    this.d = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength)
    const magic = bytes.byteLength > 12 ? this.d.getUint32(0) : 0
    if (magic !== 0x00010000 && magic !== 0x4f54544f && magic !== 0x74727565) {
      throw new Error(`${label}: not a TTF or OTF font`)
    }
    for (let i = 0, n = this.d.getUint16(4); i < n; i++) {
      this.tables.set(this.tag(12 + 16 * i), this.d.getUint32(12 + 16 * i + 8))
    }
  }

  has(table: string): boolean {
    return this.tables.has(table)
  }

  private tag(at: number): string {
    return String.fromCharCode(...this.bytes.subarray(at, at + 4))
  }

  private at(table: string): number {
    return this.tables.get(table) ?? 0
  }

  get unitsPerEm(): number {
    return this.d.getUint16(this.at('head') + 18)
  }

  /** Line height as FreeType calculates it, and the height of the capitals, both in em. */
  proportions(): { lineHeight: number; capHeight: number } {
    const d = this.d
    const [os2, hhea] = [this.at('OS/2'), this.at('hhea')]
    const sum = (at: number) => d.getInt16(at) - d.getInt16(at + 2) + d.getInt16(at + 4)
    const typo = os2 && d.getUint16(os2 + 62) & 0x80 // the font asks for these values
    const line = (hhea && !typo ? sum(hhea + 4) : 0) || (os2 ? sum(os2 + 68) : 0)
    const capital = os2 && d.getUint16(os2) >= 2 ? d.getInt16(os2 + 88) : 0
    return { lineHeight: line > 0 ? line / this.unitsPerEm : 1.2, capHeight: capital > 0 ? capital / this.unitsPerEm : 0.7 }
  }

  get axes(): Axis[] {
    const t = this.at('fvar')
    if (!t) return []
    const first = t + this.d.getUint16(t + 4)
    const size = this.d.getUint16(t + 10)
    return Array.from({ length: this.d.getUint16(t + 8) }, (_, i) => {
      const a = first + i * size
      const fixed = (o: number) => this.d.getInt32(a + o) / 65536
      return { tag: this.tag(a), min: fixed(4), value: fixed(8), max: fixed(12) }
    })
  }

  /** Name 1 is the family, 2 the style, 16 and 17 the same for large families, 13 the license. */
  name(id: number): string {
    const t = this.at('name')
    if (!t) return ''
    const strings = t + this.d.getUint16(t + 4)
    for (let i = 0, n = this.d.getUint16(t + 2); i < n; i++) {
      const r = t + 6 + 12 * i
      if (this.d.getUint16(r) !== 3 || this.d.getUint16(r + 6) !== id || this.d.getUint16(r + 4) !== 0x409) continue
      const from = strings + this.d.getUint16(r + 10)
      let text = ''
      for (let k = 0; k < this.d.getUint16(r + 8); k += 2) text += String.fromCharCode(this.d.getUint16(from + k))
      return text
    }
    return ''
  }

  /** Character -> glyph, in ascending order of the characters. */
  charmap(): Map<number, number> {
    const d = this.d
    const map = new Map<number, number>()
    const t = this.at('cmap')
    if (!t) return map
    const order = ['3,10', '0,6', '0,4', '3,1', '0,3', '0,2', '0,1', '0,0', '3,0']
    let best = order.length
    let at = 0
    for (let i = 0, n = d.getUint16(t + 2); i < n; i++) {
      const r = t + 4 + 8 * i
      const rank = order.indexOf(`${d.getUint16(r)},${d.getUint16(r + 2)}`)
      const format = d.getUint16(t + d.getUint32(r + 4))
      if (rank >= 0 && rank < best && (format === 4 || format === 12)) {
        best = rank
        at = t + d.getUint32(r + 4)
      }
    }
    if (!at) return map
    if (d.getUint16(at) === 12) {
      for (let i = 0, n = d.getUint32(at + 12); i < n; i++) {
        const g = at + 16 + 12 * i
        const start = d.getUint32(g)
        const glyph = d.getUint32(g + 8)
        for (let cp = start; cp <= d.getUint32(g + 4); cp++) if (glyph + cp - start) map.set(cp, glyph + cp - start)
      }
      return map
    }
    const segments = d.getUint16(at + 6) / 2
    // A symbol font has its characters at U+F000: also give them their plain number.
    const shift = order[best] === '3,0' ? 0xf000 : 0
    for (let i = 0; i < segments; i++) {
      const end = d.getUint16(at + 14 + 2 * i)
      const start = d.getUint16(at + 16 + 2 * segments + 2 * i)
      const delta = d.getUint16(at + 16 + 4 * segments + 2 * i)
      const rangeAt = at + 16 + 6 * segments + 2 * i
      const range = d.getUint16(rangeAt)
      for (let cp = start; cp <= end && cp < 0xffff; cp++) {
        let glyph = cp
        if (range) {
          const where = rangeAt + range + 2 * (cp - start)
          glyph = where + 1 < this.bytes.byteLength ? d.getUint16(where) : 0
          if (!glyph) continue
        }
        glyph = (glyph + delta) & 0xffff
        if (glyph) map.set(shift && cp >= shift ? cp - shift : cp, glyph)
      }
    }
    return map
  }

  // --- GSUB and GPOS ---------------------------------------------------------

  /** The lookups of a feature, in the order of the feature records (with repeats). */
  private lookups(table: string, features: string[]): number[] {
    const t = this.at(table)
    if (!t) return []
    const list = t + this.d.getUint16(t + 6)
    const out: number[] = []
    for (let i = 0, n = this.d.getUint16(list); i < n; i++) {
      if (!features.includes(this.tag(list + 2 + 6 * i))) continue
      const f = list + this.d.getUint16(list + 6 + 6 * i)
      for (let k = 0; k < this.d.getUint16(f + 2); k++) out.push(this.d.getUint16(f + 4 + 2 * k))
    }
    return out
  }

  /** The subtables of a lookup with their type; extension subtables are resolved. */
  private *subtables(table: string, lookup: number): Generator<{ type: number; at: number }> {
    const d = this.d
    const t = this.at(table)
    const list = t + d.getUint16(t + 8)
    const l = list + d.getUint16(list + 2 + 2 * lookup)
    const extension = table === 'GSUB' ? 7 : 9
    for (let i = 0, n = d.getUint16(l + 4); i < n; i++) {
      const at = l + d.getUint16(l + 6 + 2 * i)
      const type = d.getUint16(l)
      yield type === extension ? { type: d.getUint16(at + 2), at: at + d.getUint32(at + 4) } : { type, at }
    }
  }

  private coverage(at: number): number[] {
    const d = this.d
    const n = d.getUint16(at + 2)
    if (d.getUint16(at) === 1) return Array.from({ length: n }, (_, i) => d.getUint16(at + 4 + 2 * i))
    const out: number[] = []
    for (let i = 0; i < n; i++) {
      const r = at + 4 + 6 * i
      for (let g = d.getUint16(r); g <= d.getUint16(r + 2); g++) out.push(g)
    }
    return out
  }

  private classes(at: number): Map<number, number> {
    const d = this.d
    const out = new Map<number, number>()
    if (d.getUint16(at) === 1) {
      const start = d.getUint16(at + 2)
      for (let i = 0; i < d.getUint16(at + 4); i++) out.set(start + i, d.getUint16(at + 6 + 2 * i))
      return out
    }
    for (let i = 0, n = d.getUint16(at + 2); i < n; i++) {
      const r = at + 4 + 6 * i
      for (let g = d.getUint16(r); g <= d.getUint16(r + 2); g++) out.set(g, d.getUint16(r + 4))
    }
    return out
  }

  /** One-to-one substitutions of a feature such as smcp or onum: the first rule for a glyph wins. */
  singles(feature: string): Map<number, number> {
    const d = this.d
    const out = new Map<number, number>()
    for (const lookup of this.lookups('GSUB', [feature])) {
      for (const { type, at } of this.subtables('GSUB', lookup)) {
        if (type !== 1) continue
        this.coverage(at + d.getUint16(at + 2)).forEach((glyph, i) => {
          const to = d.getUint16(at) === 1 ? (glyph + d.getInt16(at + 4)) & 0xffff : d.getUint16(at + 6 + 2 * i)
          if (!out.has(glyph)) out.set(glyph, to)
        })
      }
    }
    return out
  }

  ligatures(features: string[]): Ligature[] {
    const d = this.d
    const out: Ligature[] = []
    for (const lookup of [...new Set(this.lookups('GSUB', features))].sort((a, b) => a - b)) {
      for (const { type, at } of this.subtables('GSUB', lookup)) {
        if (type !== 4) continue
        this.coverage(at + d.getUint16(at + 2)).forEach((first, i) => {
          const set = at + d.getUint16(at + 6 + 2 * i)
          for (let k = 0; k < d.getUint16(set); k++) {
            const lig = set + d.getUint16(set + 2 + 2 * k)
            const parts = [first]
            for (let c = 1; c < d.getUint16(lig + 2); c++) parts.push(d.getUint16(lig + 2 + 2 * c))
            out.push({ parts, glyph: d.getUint16(lig) })
          }
        })
      }
    }
    return out
  }

  /**
   * Pair kerning in font units between the given glyphs: GPOS, else the old kern
   * table. In a lookup, the first subtable that knows the pair decides, also with
   * the value 0: exceptions stand before the classes. The lookups add up.
   */
  kerning(glyphs: Set<number>): PairMap {
    const d = this.d
    const out: PairMap = new Map()
    const add = (left: number, right: number, value: number) => {
      const key = left * 65536 + right
      out.set(key, (out.get(key) ?? 0) + value)
    }
    const bits = (n: number) => { let c = 0; for (; n; n >>= 1) c += n & 1; return c }
    let gpos = false
    for (const lookup of [...new Set(this.lookups('GPOS', ['kern']))].sort((a, b) => a - b)) {
      const known = new Set<number>()
      const decide = (left: number, right: number, value: number) => {
        const key = left * 65536 + right
        if (known.has(key)) return
        known.add(key)
        if (value) add(left, right, value)
      }
      for (const { type, at } of this.subtables('GPOS', lookup)) {
        if (type !== 2) continue
        gpos = true
        const format1 = d.getUint16(at + 4)
        const size1 = 2 * bits(format1)
        const size2 = 2 * bits(d.getUint16(at + 6))
        const advance = format1 & 4 ? 2 * bits(format1 & 3) : -1 // where the advance is in a value record
        const coverage = this.coverage(at + d.getUint16(at + 2))
        if (d.getUint16(at) === 1) {
          coverage.forEach((left, i) => {
            if (!glyphs.has(left)) return
            const set = at + d.getUint16(at + 10 + 2 * i)
            for (let k = 0, n = d.getUint16(set); k < n; k++) {
              const r = set + 2 + k * (2 + size1 + size2)
              const right = d.getUint16(r)
              if (glyphs.has(right)) decide(left, right, advance < 0 ? 0 : d.getInt16(r + 2 + advance))
            }
          })
          continue
        }
        const group = (members: Iterable<number>, classes: Map<number, number>) => {
          const by = new Map<number, number[]>()
          for (const g of members) {
            const c = classes.get(g) ?? 0
            by.get(c)?.push(g) ?? by.set(c, [g])
          }
          return by
        }
        const lefts = group(coverage.filter((g) => glyphs.has(g)), this.classes(at + d.getUint16(at + 8)))
        const rights = group(glyphs, this.classes(at + d.getUint16(at + 10)))
        const count2 = d.getUint16(at + 14)
        for (const [c1, left] of lefts) {
          for (const [c2, right] of rights) {
            if (c1 >= d.getUint16(at + 12) || c2 >= count2) continue
            const value = advance < 0 ? 0 : d.getInt16(at + 16 + (c1 * count2 + c2) * (size1 + size2) + advance)
            for (const l of left) for (const r of right) decide(l, r, value)
          }
        }
      }
    }
    if (!gpos) this.oldKerning(glyphs, add)
    return out
  }

  private oldKerning(glyphs: Set<number>, add: (l: number, r: number, v: number) => void): void {
    const d = this.d
    const t = this.at('kern')
    if (!t) return
    const apple = d.getUint16(t) === 1
    let at = t + (apple ? 8 : 4)
    for (let i = 0, n = apple ? d.getUint32(t + 4) : d.getUint16(t + 2); i < n; i++) {
      const format = d.getUint8(at + (apple ? 5 : 4))
      const pairs = at + (apple ? 8 : 6)
      if (format === 0) {
        for (let k = 0; k < d.getUint16(pairs); k++) {
          const p = pairs + 8 + 6 * k
          const value = d.getInt16(p + 4)
          if (value && glyphs.has(d.getUint16(p)) && glyphs.has(d.getUint16(p + 2))) {
            add(d.getUint16(p), d.getUint16(p + 2), value)
          }
        }
      }
      at += apple ? d.getUint32(at) : d.getUint16(at + 2)
    }
  }
}

// Reads a .cpfont file: for the tests, and for the glyph count on the page.
import type { GlyphImage } from './ft.ts'
import type { Range } from './ranges.ts'

export interface ReadStyle {
  id: number
  lineHeight: number
  ascender: number
  descender: number
  ranges: Range[]
  glyph(cp: number): GlyphImage | null
  /** Kerning in 1/16 px. */
  kerning(left: number, right: number): number
  ligatures: Map<number, number>
}

export function readCpfont(file: Uint8Array): { flags: number; styles: ReadStyle[] } {
  const d = new DataView(file.buffer, file.byteOffset, file.byteLength)
  if (new TextDecoder().decode(file.subarray(0, 6)) !== 'CPFONT' || d.getUint16(8, true) !== 4) {
    throw new Error('Not a .cpfont file, version 4')
  }
  const styles = Array.from({ length: d.getUint8(12) }, (_, s): ReadStyle => {
    const e = 32 + 32 * s
    const count = d.getUint32(e + 4, true)
    const [nl, nr] = [d.getUint16(e + 17, true), d.getUint16(e + 19, true)]
    const [leftCount, rightCount] = [d.getUint8(e + 21), d.getUint8(e + 22)]
    const start = d.getUint32(e + 24, true)
    const ranges: Range[] = []
    const firsts: number[] = []
    for (let i = 0; i < count; i++) {
      ranges.push([d.getUint32(start + 12 * i, true), d.getUint32(start + 12 * i + 4, true)])
      firsts.push(d.getUint32(start + 12 * i + 8, true))
    }
    const records = start + 12 * count
    let at = records + 16 * d.getUint32(e + 8, true)
    const classes = (n: number) => {
      const map = new Map<number, number>()
      for (let i = 0; i < n; i++, at += 3) map.set(d.getUint16(at, true), d.getUint8(at + 2))
      return map
    }
    const left = classes(nl)
    const right = classes(nr)
    const matrix = at
    at += leftCount * rightCount
    const ligatures = new Map<number, number>()
    for (let i = 0; i < d.getUint8(e + 23); i++, at += 8) ligatures.set(d.getUint32(at, true), d.getUint32(at + 4, true))
    const images = at
    return {
      id: d.getUint8(e), lineHeight: d.getUint8(e + 12), ascender: d.getInt16(e + 13, true),
      descender: d.getInt16(e + 15, true), ranges, ligatures,
      glyph(cp) {
        const r = ranges.findIndex(([a, b]) => cp >= a && cp <= b)
        if (r < 0) return null
        const g = records + 16 * (firsts[r] + cp - ranges[r][0])
        const from = images + d.getUint32(g + 12, true)
        return {
          width: d.getUint8(g), height: d.getUint8(g + 1), advance: d.getUint16(g + 2, true), left: d.getInt16(g + 4, true),
          top: d.getInt16(g + 6, true), data: file.subarray(from, from + d.getUint16(g + 8, true)),
        }
      },
      kerning(l, r) {
        const [a, b] = [left.get(l), right.get(r)]
        return a && b ? d.getInt8(matrix + (a - 1) * rightCount + b - 1) : 0
      },
    }
  })
  return { flags: d.getUint16(10, true), styles }
}

// The .cpfont file, version 4: a header, a list of styles, and for each style
// its character ranges, glyph records, kerning, ligatures and images (2 bits per
// pixel). See docs/file-formats.md of CrossPoint.
import type { GlyphImage } from './ft.ts'
import type { KernClasses } from './kerning.ts'
import type { Range } from './ranges.ts'

const HEADER = 32
const STYLE_ENTRY = 32
const RECORD = 16
const GRAY_FLAG = 0x0001

export interface StyleData {
  id: number
  ranges: Range[]
  /** One for each character of the ranges, in order. The same image can occur more than once. */
  glyphs: GlyphImage[]
  lineHeight: number
  ascender: number
  descender: number
  kerning: KernClasses
  ligatures: [number, number][]
}

/** FNV-1a over the image: equal images get equal keys, and `same` checks them. */
function hash(data: Uint8Array): number {
  let h = 0x811c9dc5
  for (const byte of data) h = Math.imul(h ^ byte, 0x01000193)
  return h >>> 0
}
const same = (a: Uint8Array, b: Uint8Array) => a.length === b.length && a.every((v, i) => v === b[i])

/**
 * share: equal images are stored once. A record's offset counts from the images
 * of its own style and cannot be negative, so an image is stored with the last
 * style that uses it. Readers that check only the end of the file accept this.
 */
export function writeCpfont(styles: StyleData[], flags: number, share: boolean): Uint8Array<ArrayBuffer> {
  // The image that stands for each glyph's image, and the last style that uses it.
  const owner = new Map<Uint8Array, number>()
  const images = styles.map((style) => style.glyphs.map((g) => g.data))
  if (share) {
    const byHash = new Map<number, Uint8Array[]>()
    const seen = new Map<Uint8Array, Uint8Array>()
    images.forEach((list, s) => list.forEach((data, i) => {
      if (!data.length) return
      let kept = seen.get(data)
      if (!kept) {
        const key = hash(data)
        const others = byHash.get(key) ?? []
        kept = others.find((o) => same(o, data))
        if (!kept) byHash.set(key, [...others, (kept = data)])
        seen.set(data, kept)
      }
      list[i] = kept
      owner.set(kept, s)
    }))
  }

  const tableBytes = (s: StyleData) =>
    12 * s.ranges.length + RECORD * s.glyphs.length + 3 * (s.kerning.left.length + s.kerning.right.length) +
    s.kerning.matrix.length + 8 * s.ligatures.length

  // Where each style and each image starts.
  let end = HEADER + STYLE_ENTRY * styles.length
  const starts: number[] = []
  const imageStarts: number[] = []
  const offsets: number[][] = styles.map(() => [])
  const place = new Map<Uint8Array, number>()
  styles.forEach((style, s) => {
    starts.push(end)
    end += tableBytes(style)
    imageStarts.push(end)
    images[s].forEach((data, i) => {
      if (!share) {
        offsets[s][i] = end - imageStarts[s]
        end += data.length
      } else if (data.length && owner.get(data) === s && !place.has(data)) {
        place.set(data, end)
        end += data.length
      }
    })
  })
  if (share) images.forEach((list, s) => list.forEach((data, i) => {
    offsets[s][i] = data.length ? place.get(data)! - imageStarts[s] : 0
  }))

  const out = new Uint8Array(end)
  const d = new DataView(out.buffer)
  out.set(new TextEncoder().encode('CPFONT'))
  d.setUint16(8, 4, true)
  d.setUint16(10, flags | GRAY_FLAG, true)
  d.setUint8(12, styles.length)
  styles.forEach((style, s) => {
    const { kerning } = style
    if (style.lineHeight > 255) throw new Error('This size is too large for the format: the line is higher than 255 px')
    const e = HEADER + STYLE_ENTRY * s
    d.setUint8(e, style.id)
    d.setUint32(e + 4, style.ranges.length, true)
    d.setUint32(e + 8, style.glyphs.length, true)
    d.setUint8(e + 12, style.lineHeight)
    d.setInt16(e + 13, style.ascender, true)
    d.setInt16(e + 15, style.descender, true)
    d.setUint16(e + 17, kerning.left.length, true)
    d.setUint16(e + 19, kerning.right.length, true)
    d.setUint8(e + 21, kerning.leftCount)
    d.setUint8(e + 22, kerning.rightCount)
    d.setUint8(e + 23, style.ligatures.length)
    d.setUint32(e + 24, starts[s], true)

    let at = starts[s]
    let index = 0
    for (const [start, last] of style.ranges) {
      d.setUint32(at, start, true)
      d.setUint32(at + 4, last, true)
      d.setUint32(at + 8, index, true)
      index += last - start + 1
      at += 12
    }
    style.glyphs.forEach((g, i) => {
      d.setUint8(at, g.width)
      d.setUint8(at + 1, g.height)
      d.setUint16(at + 2, g.advance, true)
      d.setInt16(at + 4, g.left, true)
      d.setInt16(at + 6, g.top, true)
      d.setUint16(at + 8, g.data.length, true)
      d.setUint32(at + 12, offsets[s][i], true)
      at += RECORD
    })
    for (const [cp, id] of [...kerning.left, ...kerning.right]) {
      d.setUint16(at, cp, true)
      d.setUint8(at + 2, id)
      at += 3
    }
    out.set(new Uint8Array(kerning.matrix.buffer, kerning.matrix.byteOffset, kerning.matrix.length), at)
    at += kerning.matrix.length
    for (const [pair, to] of style.ligatures) {
      d.setUint32(at, pair, true)
      d.setUint32(at + 4, to, true)
      at += 8
    }
    if (!share) images[s].forEach((data, i) => out.set(data, at + offsets[s][i]))
  })
  for (const [data, at] of place) out.set(data, at)
  return out
}

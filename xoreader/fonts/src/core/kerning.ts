// Pair kerning as classes: characters with equal rows (or columns) share a
// class, and a table holds one value for each pair of classes. The format has
// room for 255 classes on each side.
import { LETTERS, SMALL_CAPS, isSmallCap } from './blocks.ts'
import { int8, roundEven } from './numbers.ts'
import type { PairMap } from './opentype.ts'

export interface KernClasses {
  /** [character, class from 1], sorted */
  left: [number, number][]
  right: [number, number][]
  leftCount: number
  rightCount: number
  /** leftCount rows of rightCount values in 1/16 px */
  matrix: Int8Array
}

const NONE: KernClasses = { left: [], right: [], leftCount: 0, rightCount: 0, matrix: new Int8Array() }
const MAX_CLASSES = 255
const bytesToText = new TextDecoder('latin1')

/** null: too many classes. */
function classify(pairs: PairMap): KernClasses | null {
  if (!pairs.size) return NONE
  const sorted = (values: Iterable<number>) => [...new Set(values)].sort((a, b) => a - b)
  const lefts = sorted([...pairs.keys()].map((k) => Math.floor(k / 65536)))
  const rights = sorted([...pairs.keys()].map((k) => k % 65536))
  const row = new Map(lefts.map((cp, i) => [cp, i]))
  const column = new Map(rights.map((cp, i) => [cp, i]))
  const byRow = new Int8Array(lefts.length * rights.length)
  const byColumn = new Int8Array(byRow.length)
  for (const [key, value] of pairs) {
    const [l, r] = [row.get(Math.floor(key / 65536))!, column.get(key % 65536)!]
    byRow[l * rights.length + r] = value
    byColumn[r * lefts.length + l] = value
  }
  const group = (characters: number[], values: Int8Array, width: number) => {
    const ids = new Map<string, number>()
    const firsts: number[] = []
    const entries = characters.map((cp, i): [number, number] => {
      const key = bytesToText.decode(values.subarray(i * width, (i + 1) * width))
      let id = ids.get(key)
      if (!id) {
        ids.set(key, (id = ids.size + 1))
        firsts.push(i)
      }
      return [cp, id]
    })
    return { entries, firsts }
  }
  const left = group(lefts, byRow, rights.length)
  const right = group(rights, byColumn, lefts.length)
  if (left.firsts.length > MAX_CLASSES || right.firsts.length > MAX_CLASSES) return null
  const matrix = new Int8Array(left.firsts.length * right.firsts.length)
  left.firsts.forEach((l, i) => right.firsts.forEach((r, k) => {
    matrix[i * right.firsts.length + k] = byRow[l * rights.length + r]
  }))
  return {
    left: left.entries, right: right.entries, leftCount: left.firsts.length, rightCount: right.firsts.length, matrix,
  }
}

/** The small cap of a Latin letter, Vietnamese included. */
function latin(cp: number): boolean {
  if (!isSmallCap(cp)) return false
  const letter = LETTERS[cp - SMALL_CAPS]
  return letter < 0x250 || letter >= 0x1e00
}

/** The letters of most books: Latin with Vietnamese, and punctuation. */
const common = (cp: number) => cp < 0x180 || (cp >= 0x1a0 && cp <= 0x1b0) || (cp >= 0x1ea0 && cp <= 0x1ef9) ||
  (cp >= 0x2000 && cp <= 0x206f) || (cp >= 0xfb00 && cp <= 0xfb06)

/**
 * All pairs, when they fit. Small caps add many classes. So only pairs of two
 * small caps are kept, then only Latin ones, then these in steps of 1/2 px,
 * then none. When this is still too much, the letters of the fallback fonts
 * go, and at last the rare ones. `own`: the characters of the font itself.
 */
export function kernClasses(pairs: PairMap, log: (line: string) => void, own?: Set<number>): KernClasses {
  const plain: [number, number][] = []
  const small: [number, number][] = []
  for (const pair of pairs) (isSmallCap(Math.floor(pair[0] / 65536)) || isSmallCap(pair[0] % 65536) ? small : plain).push(pair)
  const both = (key: number, keep: (cp: number) => boolean) => keep(Math.floor(key / 65536)) && keep(key % 65536)
  const isOwn = (cp: number) => !own || own.has(cp)
  const levels: [(cp: number) => boolean, string][] = [
    [() => true, ''],
    [isOwn, 'kerning only for the letters of the font itself: too many classes'],
    [(cp) => isOwn(cp) && common(cp), 'kerning only for Latin letters and punctuation: too many classes'],
  ]
  const attempts: [(cp: number) => boolean, number][] = [[isSmallCap, 1], [latin, 1], [latin, 8], [() => false, 1]]
  for (const [level, note] of levels) {
    const base = plain.filter(([key]) => both(key, level))
    for (const [keep, step] of small.length ? attempts : attempts.slice(-1)) {
      const some: PairMap = new Map(base)
      for (const [key, value] of small) {
        if (!both(key, keep)) continue
        const v = roundEven(value / step) * step
        if (v) some.set(key, int8(v))
      }
      const made = classify(some)
      if (!made) continue
      if (note) log(note)
      if (small.length && some.size === base.length) log('no kerning for small caps: too many classes')
      return made
    }
  }
  log('no kerning for this style: too many classes')
  return NONE
}

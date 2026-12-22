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

/**
 * Small caps add many classes. So only pairs of two small caps are kept, then
 * only Latin ones, then these in steps of 1/2 px, until everything fits.
 */
export function kernClasses(pairs: PairMap, log: (line: string) => void): KernClasses {
  const plain: PairMap = new Map()
  const small: [number, number][] = []
  for (const [key, value] of pairs) {
    if (isSmallCap(Math.floor(key / 65536)) || isSmallCap(key % 65536)) small.push([key, value])
    else plain.set(key, value)
  }
  const attempts: [(cp: number) => boolean, number][] = [[isSmallCap, 1], [latin, 1], [latin, 8]]
  for (const [keep, step] of small.length ? attempts : []) {
    const some: PairMap = new Map(plain)
    for (const [key, value] of small) {
      if (!keep(Math.floor(key / 65536)) || !keep(key % 65536)) continue
      const v = roundEven(value / step) * step
      if (v) some.set(key, int8(v))
    }
    const made = classify(some)
    if (made) return made
  }
  if (small.length) log('no kerning for small caps: too many classes')
  const made = classify(plain)
  if (!made) log('no kerning for this style: too many classes')
  return made ?? NONE
}

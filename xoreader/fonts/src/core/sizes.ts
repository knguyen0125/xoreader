// The files of a family. A `.cpfont` file holds one size, and the X4 cannot
// resize letters. So each reading size brings the files for its notes, its
// headings and its drop caps. The engine takes the file that is nearest to the
// size in the book.
import type { FontTables } from './opentype.ts'

export const READING_SIZES = [12, 14, 16, 18]
/** The format has room for lines up to 255 px. */
export const MIN_SIZE = 6
export const MAX_SIZE = 60

export interface SizeFile {
  size: number
  /** A size for the text of a book. The X4 offers only these. */
  reading: boolean
  /** Why the family has this file, for people. */
  reasons: string[]
}

/**
 * A drop cap fills two lines: it is one line higher than the capitals of the
 * text. The factor is thus different for each font: 2.7 for Bitter, 2.9 for Noto Sans.
 */
export function dropCapFactor(tables: FontTables, lineHeight = tables.proportions().lineHeight): number {
  return 1 + lineHeight / tables.proportions().capHeight
}

/** About the size of a file in MB: measured with XO-Bitter, without and with all CJK letters. */
const LATIN_MB: [number, number][] = [[6, 0.55], [8, 0.7], [14, 1.4], [20, 2.4], [24, 3.2], [38, 7.3], [50, 12.3], [60, 17]]
const CJK_MB: [number, number][] = [[6, 5.2], [8, 7], [14, 15.3], [24, 38.7], [38, 92], [50, 156], [60, 220]]

/** `cjk`: the part of the CJK letters that the family has, 0 to 1. */
export function estimate(size: number, cjk: number): number {
  const at = (table: [number, number][]) => {
    const i = Math.max(1, table.findIndex(([s]) => s >= size))
    const [[a, x], [b, y]] = [table[i - 1], table[i]]
    return x + ((y - x) * (size - a)) / (b - a)
  }
  return at(LATIN_MB) + cjk * at(CJK_MB)
}

export function filesFor(reading: number[], factor: number): SizeFile[] {
  const files = new Map<number, SizeFile>()
  const add = (size: number, reason: string, isReading = false) => {
    if (size < MIN_SIZE || size > MAX_SIZE) return
    const file = files.get(size) ?? { size, reading: false, reasons: [] }
    file.reading ||= isReading
    file.reasons.push(reason)
    files.set(size, file)
  }
  for (const size of [...new Set(reading)].sort((a, b) => a - b)) {
    add(size, 'text', true)
    add(size - 4, `numbers for ${size}`)
    add(size - 2, `notes for ${size}`)
    add(size + 2, `small headings for ${size}`)
    add(size + 6, `large headings for ${size}`)
    add(Math.round(size * factor), `drop caps for ${size}`)
  }
  return [...files.values()].sort((a, b) => a.size - b.size)
}

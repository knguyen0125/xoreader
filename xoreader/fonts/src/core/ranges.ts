// Named groups of characters. The lists are the ones of CrossPoint's font
// builder (MIT, ../../LICENSE-crosspoint-tools), so that a name means the same in both.

export type Range = [number, number]

const DEFAULT: Range[] = [
  [0x0080, 0x00ff], [0x0100, 0x017f], [0x01a0, 0x01a1], [0x01af, 0x01b0], [0x01c4, 0x021f], [0x0300, 0x036f],
  [0x0400, 0x04ff], [0x1ea0, 0x1ef9], [0x20a0, 0x20cf], [0x2070, 0x209f], [0x2190, 0x21ff], [0x2200, 0x22ff],
  [0xfb00, 0xfb06],
]

export const RANGES: Record<string, Range[]> = {
  base: [[0x0000, 0x007f], [0x2000, 0x206f]],
  default: DEFAULT,
  reading: [
    ...DEFAULT, [0x0180, 0x019f], [0x01a2, 0x01ae], [0x01b1, 0x01c3], [0x0220, 0x024f], [0x0370, 0x03ff],
    [0x1e00, 0x1e9f], [0x1efa, 0x1eff], [0x2150, 0x218f], [0x2500, 0x257f], [0x25a0, 0x25ff], [0x2600, 0x26ff],
    [0x2700, 0x27bf], [0x2900, 0x29ff], [0x2e00, 0x2e7f], [0x3000, 0x303f],
  ],
  'latin-ext': [[0x0020, 0x007e], [0x0080, 0x00ff], [0x0100, 0x024f], [0x1e00, 0x1eff], [0x2000, 0x206f], [0xfb00, 0xfb06]],
  greek: [[0x0370, 0x03ff], [0x1f00, 0x1fff]],
  cyrillic: [[0x0400, 0x04ff], [0x0500, 0x052f]],
  vietnamese: [[0x01a0, 0x01b0], [0x1ea0, 0x1ef9]],
  hebrew: [[0x0590, 0x05ff], [0xfb1d, 0xfb4f]],
  armenian: [[0x0530, 0x058f]],
  georgian: [[0x10a0, 0x10ff], [0x2d00, 0x2d2f]],
  ethiopic: [[0x1200, 0x137f], [0x1380, 0x139f], [0x2d80, 0x2ddf]],
  cherokee: [[0x13a0, 0x13ff], [0xab70, 0xabbf]],
  tifinagh: [[0x2d30, 0x2d7f]],
  'cjk-sc': [[0x3000, 0x303f], [0x4e00, 0x9fff], [0xf900, 0xfaff], [0xff00, 0xffef]],
  'cjk-tc': [
    [0x3000, 0x303f], [0x3100, 0x312f], [0x31a0, 0x31bf], [0x3400, 0x4dbf], [0x4e00, 0x9fff], [0xf900, 0xfaff],
    [0xff00, 0xffef],
  ],
  'cjk-jp': [[0x3000, 0x303f], [0x3040, 0x309f], [0x30a0, 0x30ff], [0x4e00, 0x9fff], [0xf900, 0xfaff], [0xff00, 0xffef]],
  hangul: [[0xac00, 0xd7af], [0x1100, 0x11ff], [0x3130, 0x318f]],
  symbols: [
    [0x2070, 0x209f], [0x20a0, 0x20cf], [0x2150, 0x218f], [0x2190, 0x21ff], [0x2200, 0x22ff], [0x2500, 0x257f],
    [0x25a0, 0x25ff], [0x2600, 0x26ff], [0x2700, 0x27bf],
  ],
  emoji: [[0x2600, 0x27bf], [0x1f300, 0x1f64f], [0x1f680, 0x1f6ff], [0x1f900, 0x1f9ff], [0x1fa70, 0x1faff]],
  'ipa-chars': [[0x0250, 0x02af], [0x02b0, 0x02ff]],
  // Not in CrossPoint's list. Dictionaries, transcriptions (Qurʾan, ʿAlī) and textbooks use them.
  letterlike: [[0x2100, 0x214f]],
  phonetic: [[0x0250, 0x02ff], [0x1d00, 0x1dff], [0x2c60, 0x2c7f], [0xa700, 0xa7ff], [0xab30, 0xab6f]],
  signs: [[0x2300, 0x23ff], [0x2460, 0x24ff], [0x27c0, 0x27ef], [0x2b00, 0x2bff], [0x0500, 0x052f]],
  'cjk-signs': [[0x3200, 0x33ff]],
  /** Private characters: ASCII for code (blocks.ts). */
  monospace: [[0xec00, 0xec5e]],
}

/** Sorted, with ranges that touch joined. */
export function join(ranges: Range[]): Range[] {
  const out: Range[] = []
  for (const [start, end] of [...ranges].sort((a, b) => a[0] - b[0] || a[1] - b[1])) {
    const last = out.at(-1)
    if (last && start <= last[1] + 1) last[1] = Math.max(last[1], end)
    else out.push([start, end])
  }
  return out
}

/** Names of RANGES, 0x2100-0x214F or 0x2122, separated by commas or spaces. */
export function parseRanges(text: string): Range[] {
  return text.split(/[\s,]+/).filter(Boolean).flatMap((word) => {
    const named = RANGES[word.toLowerCase()]
    if (named) return named
    const hex = /^\(?(?:0x|U\+)([0-9a-f]{1,6})(?:-(?:0x|U\+)?([0-9a-f]{1,6}))?\)?$/i.exec(word)
    const start = hex ? parseInt(hex[1], 16) : NaN
    const end = hex?.[2] ? parseInt(hex[2], 16) : start
    if (!hex || start > end || end > 0x10ffff) {
      throw new Error(`Unknown characters "${word}": use a name (${Object.keys(RANGES).join(', ')}) or 0x2100-0x214F`)
    }
    return [[start, end] as Range]
  })
}

/** The requested characters, plus the ones that every font gets. */
export function fontRanges(text: string): Range[] {
  return join([...RANGES.base, ...parseRanges(text), [0xfffd, 0xfffd]])
}

/** Without the characters from `start` to `end`. */
export function without(ranges: Range[], start: number, end: number): Range[] {
  return ranges.flatMap(([s, e]): Range[] => {
    if (e < start || s > end) return [[s, e]]
    return [...(s < start ? [[s, start - 1] as Range] : []), ...(e > end ? [[end + 1, e] as Range] : [])]
  })
}

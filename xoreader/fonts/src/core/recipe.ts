// A recipe says everything about a family: its font files, fallback fonts,
// characters, sizes and options. The page and the command line make recipes,
// and buildRecipe turns one into .cpfont files, one size at a time.
import { type BuildCalls, type DrawOptions, type StyleSources, buildSize } from './build.ts'
import { instance } from './ft.ts'
import { fontRanges, parseRanges } from './ranges.ts'
import { FontTables } from './opentype.ts'
import { type SizeFile, dropCapFactor, filesFor } from './sizes.ts'
import { FontSource } from './source.ts'

export const STYLES = ['regular', 'bold', 'italic', 'bolditalic'] as const
export type Style = (typeof STYLES)[number]

export interface FontRef {
  /** A name of families.ts, or of a file that the user gave. */
  font: string
  /** Fixed values for the axes of a variable font: { wght: 500 }. */
  axes?: Record<string, number>
  /** Names or ranges of characters: the font supplies nothing else. */
  only?: string
}

export interface Recipe {
  name: string
  /** The sizes for the text of a book, in pt. */
  reading: number[]
  /** All files. Without it: the ones that the reading sizes need (sizes.ts). */
  sizes?: number[]
  /** Names or ranges of characters, see ranges.ts. */
  characters: string
  styles: { regular: FontRef } & Partial<Record<Style, FontRef>>
  /**
   * For characters that the family does not have: the fonts of the same style,
   * then the ones of regular, then `common`.
   */
  fallback: Partial<Record<Style, FontRef[]>>
  common: FontRef[]
  options: DrawOptions
}

export const DEFAULT_OPTIONS: DrawOptions = {
  hinting: 'auto', darken: true, recentre: true, smallCaps: 'font', figures: true, share: true,
}

/** Every font of a recipe, without repeats. */
export function fontsOf(recipe: Recipe): string[] {
  const refs = [...Object.values(recipe.styles), ...Object.values(recipe.fallback).flat(), ...recipe.common]
  return [...new Set(refs.map((r) => r.font))]
}

/** The reader takes the family from the folder name, 31 characters at most. */
export function checkName(name: string): string | null {
  return /^[A-Za-z0-9][A-Za-z0-9-]{0,30}$/.test(name) ? null : 'Use letters, digits and "-", 31 characters at most.'
}

/** The files of a recipe. `regular`: the bytes of its regular font. */
export function filesOf(recipe: Recipe, regular: Uint8Array): SizeFile[] {
  const files = filesFor(recipe.reading, dropCapFactor(new FontTables(regular, recipe.styles.regular.font), recipe.options.lineHeight))
  if (!recipe.sizes) return files
  return [...new Set(recipe.sizes)].sort((a, b) => a - b).map((size) => files.find((f) => f.size === size) ??
    { size, reading: recipe.reading.includes(size), reasons: ['selected'] })
}

export const fileName = (recipe: Recipe, size: number) => `${recipe.name}_${size}.cpfont`

/** The opened fonts of a recipe. They can build any size; free() them at the end. */
export class OpenRecipe {
  private readonly recipe: Recipe
  private readonly opened = new Map<string, FontSource>()
  private readonly styles: StyleSources[]

  constructor(recipe: Recipe, bytesOf: (font: string) => Uint8Array) {
    this.recipe = recipe
    const { smallCaps, figures } = recipe.options
    const open = (ref: FontRef): FontSource => {
      const key = JSON.stringify([ref.font, ref.axes, ref.only])
      const known = this.opened.get(key)
      if (known) return known
      const bytes = ref.axes ? instance(bytesOf(ref.font), ref.axes) : bytesOf(ref.font)
      const made = new FontSource(bytes, ref.font, { smallCaps, figures, only: ref.only ? parseRanges(ref.only) : undefined })
      this.opened.set(key, made)
      return made
    }
    const { fallback } = recipe
    try {
      this.styles = STYLES.flatMap((style, id) => {
        const own = recipe.styles[style]
        if (!own) return []
        const chain = [own, ...(id ? (fallback[style] ?? []) : []), ...(fallback.regular ?? []), ...recipe.common]
        return [{ id, sources: [...new Set(chain.map(open))] }]
      })
    } catch (error) {
      this.free()
      throw error
    }
  }

  build(size: number, calls?: BuildCalls): Uint8Array<ArrayBuffer> {
    return buildSize(this.styles, size, fontRanges(this.recipe.characters), this.recipe.options,
      { support: !this.recipe.reading.includes(size), ...calls })
  }

  /** The characters of `text` that the regular style will not have, without the private ones. */
  missing(text: Set<number>): number[] {
    const ranges = fontRanges(this.recipe.characters)
    return [...text].filter((cp) => cp > 0x20 && !(cp >= 0xe000 && cp <= 0xf8ff) && !(cp >= 0xfb00 && cp <= 0xfb06) &&
      cp !== 0xad && !(ranges.some(([s, e]) => cp >= s && cp <= e) && this.styles[0].sources.some((f) => f.glyphs.has(cp))))
  }

  free(): void {
    for (const source of this.opened.values()) source.free()
    this.opened.clear()
  }
}

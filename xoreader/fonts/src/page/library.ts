// The font files that a recipe can name: the ones of families.ts, loaded when
// they are needed, and the user's own.
import { SOURCES } from '../core/families.ts'
import { type Axis, FontTables } from '../core/opentype.ts'
import { dropCapFactor } from '../core/sizes.ts'
import type { FontRef, Recipe, Style } from '../core/recipe.ts'

export interface FontInfo {
  family: string
  bold: boolean
  italic: boolean
  /** How well it fits as the regular or bold one: 0 is best. */
  distance: number
  axes: Axis[]
  /** Line height / size, as the font says. */
  lineHeight: number
  dropCap(lineHeight?: number): number
}

interface Entry {
  title: string
  own: boolean
  blob?: Promise<Blob>
  info?: Promise<FontInfo>
}

const fonts = new Map<string, Entry>(Object.entries(SOURCES).map(([name, { title }]) => [name, { title, own: false }]))

export const titleOf = (font: string) => fonts.get(font)?.title ?? font
export const has = (font: string) => fonts.has(font)
export const names = () => [...fonts.keys()].sort((a, b) => Number(fonts.get(b)!.own) - Number(fonts.get(a)!.own))

export function blobOf(font: string): Promise<Blob> {
  const entry = fonts.get(font)
  if (!entry) return Promise.reject(new Error(`The font file "${font}" is missing. Choose it again.`))
  entry.blob ??= fetch(`/sources/${font}`).then(async (response) => {
    if (!response.ok) throw new Error(`${entry.title} did not load. ${await response.text()}`)
    return response.blob()
  }).catch((error: Error) => {
    entry.blob = undefined
    throw error
  })
  return entry.blob
}

export function infoOf(font: string): Promise<FontInfo> {
  const entry = fonts.get(font)!
  entry.info ??= blobOf(font).then(async (blob) => read(new Uint8Array(await blob.arrayBuffer()), font))
  return entry.info
}

function read(bytes: Uint8Array, label: string): FontInfo {
  const tables = new FontTables(bytes, label)
  const style = `${tables.name(17) || tables.name(2)} ${label.replace(/\.\w+$/, '')}`
  const weight = tables.axes.length ? 0 : /(regular|book|roman)\b/i.test(style) ? 0 : /medium/i.test(style) ? 1
    : /semi|demi/i.test(style) ? 2 : /(thin|light|black|heavy|extra|ultra)/i.test(style) ? 3 : 0
  return {
    family: tables.name(16) || tables.name(1), bold: /bold|black|heavy/i.test(style), italic: /italic|oblique/i.test(style),
    distance: weight, axes: tables.axes, lineHeight: tables.proportions().lineHeight,
    dropCap: (lineHeight) => dropCapFactor(tables, lineHeight),
  }
}

/** Adds the user's files. Returns the ones that are fonts, and an error for each of the others. */
export async function addFiles(files: Iterable<File>): Promise<{ added: string[]; errors: string[] }> {
  const added: string[] = []
  const errors: string[] = []
  for (const file of files) {
    try {
      const info = read(new Uint8Array(await file.arrayBuffer()), file.name)
      // An own file can have the name of a source: "./" keeps both, also for the command line.
      const name = file.name in SOURCES ? `./${file.name}` : file.name
      fonts.set(name, { title: file.name, own: true, blob: Promise.resolve(file), info: Promise.resolve(info) })
      added.push(name)
    } catch (error) {
      errors.push(`${file.name}: ${(error as Error).message.replace(`${file.name}: `, '')}`)
    }
  }
  return { added, errors }
}

/** Fixed values for the axes of a font: the weight of the style, else the font's own default. */
export async function refFor(font: string, bold: boolean): Promise<FontRef> {
  const { axes } = await infoOf(font)
  if (!axes.length) return { font }
  const weight = axes.find((a) => a.tag === 'wght')
  return { font, axes: weight ? { wght: Math.min(weight.max, Math.max(weight.min, bold ? 700 : 400)) } : {} }
}

/** Puts files into the styles that their names say. */
export async function stylesFrom(added: string[]): Promise<{ styles: Partial<Recipe['styles']>; family: string }> {
  const all = await Promise.all(added.map(async (font) => ({ font, info: await infoOf(font) })))
  all.sort((a, b) => a.info.distance - b.info.distance)
  const styles: Partial<Record<Style, FontRef>> = {}
  for (const [style, bold, italic] of [
    ['regular', false, false], ['bold', true, false], ['italic', false, true], ['bolditalic', true, true],
  ] as const) {
    const same = all.filter(({ info }) => info.italic === italic)
    const found = same.find(({ info }) => info.bold === bold && !info.axes.length) ??
      same.find(({ info }) => info.axes.some((a) => a.tag === 'wght')) ?? (bold ? undefined : same.find(({ info }) => info.axes.length))
    if (found) styles[style] = await refFor(found.font, bold)
  }
  if (!styles.regular && all.length) styles.regular = await refFor(all[0].font, false)
  return { styles, family: all[0]?.info.family ?? '' }
}

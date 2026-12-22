// The source fonts on disk: out/font-sources, downloaded once and checked.
import { createHash } from 'node:crypto'
import { existsSync, mkdirSync, readFileSync, renameSync, writeFileSync } from 'node:fs'
import { join } from 'node:path'
import { SOURCES } from '../core/families.ts'

export const ROOT = join(import.meta.dirname, '../../..')
export const SOURCE_DIR = join(ROOT, 'out/font-sources')
export const FONT_DIR = join(ROOT, 'out/fonts')

/** Writes a file in one step: a stopped program leaves no half file. */
export function writeWhole(path: string, data: Uint8Array): void {
  writeFileSync(`${path}.part`, data)
  renameSync(`${path}.part`, path)
}

const waiting = new Map<string, Promise<string>>()

/** The path of a source font. */
export function sourceFile(name: string, log: (line: string) => void = console.log): Promise<string> {
  const known = waiting.get(name)
  if (known) return known
  const made = get(name, log)
  waiting.set(name, made)
  made.catch(() => waiting.delete(name))
  return made
}

async function get(name: string, log: (line: string) => void): Promise<string> {
  const source = SOURCES[name]
  if (!source) throw new Error(`No source font has the name ${name}`)
  const path = join(SOURCE_DIR, name)
  if (!existsSync(path)) {
    log(`  download ${source.title}`)
    mkdirSync(SOURCE_DIR, { recursive: true })
    const response = await fetch(source.url)
    if (!response.ok) throw new Error(`${source.url}: ${response.status}`)
    writeWhole(path, new Uint8Array(await response.arrayBuffer()))
  }
  const got = createHash('sha256').update(readFileSync(path)).digest('hex')
  if (got !== source.sha256) throw new Error(`${path}: wrong content (SHA-256 ${got}). Delete the file and try again.`)
  return path
}

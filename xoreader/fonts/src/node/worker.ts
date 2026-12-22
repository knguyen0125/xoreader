// A thread of the command line: builds one size after the other.
import { mkdirSync, readFileSync } from 'node:fs'
import { join } from 'node:path'
import { parentPort, workerData } from 'node:worker_threads'
import { loadFontCore } from '../core/ft.ts'
import { OpenRecipe, type Recipe, fileName } from '../core/recipe.ts'
import { writeWhole } from './files.ts'

export interface Job {
  recipe: Recipe
  size: number
  dir: string
}

const { paths } = workerData as { paths: Record<string, string> }
await loadFontCore(readFileSync(new URL('../core/wasm/font_core.wasm', import.meta.url)))
let open: { name: string; fonts: OpenRecipe } | undefined

parentPort!.on('message', ({ recipe, size, dir }: Job) => {
  if (open?.name !== recipe.name) {
    open?.fonts.free()
    open = { name: recipe.name, fonts: new OpenRecipe(recipe, (font) => readFileSync(paths[font])) }
  }
  const notes = new Set<string>()
  const data = open.fonts.build(size, { log: (line) => notes.add(line) })
  mkdirSync(dir, { recursive: true })
  writeWhole(join(dir, fileName(recipe, size)), data)
  parentPort!.postMessage({ bytes: data.length, notes: [...notes] })
})

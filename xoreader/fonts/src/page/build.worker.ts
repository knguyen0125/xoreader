// A thread that builds sizes of one recipe. The page starts some of them.
import wasmUrl from '../core/wasm/font_core.wasm?url'
import { loadFontCore } from '../core/ft.ts'
import { OpenRecipe, type Recipe } from '../core/recipe.ts'
import { crc32 } from '../core/zip.ts'

export type BuildRequest = { recipe: Recipe; blobs: Record<string, Blob> } | { size: number }
export type BuildAnswer =
  | { type: 'ready' }
  | { type: 'progress'; size: number; done: number }
  | { type: 'done'; size: number; data: ArrayBuffer; crc: number; notes: string[] }
  | { type: 'error'; message: string }

const answer = (message: BuildAnswer, transfer: Transferable[] = []) => self.postMessage(message, { transfer })
let fonts: OpenRecipe

self.onmessage = async ({ data }: MessageEvent<BuildRequest>) => {
  try {
    if ('recipe' in data) {
      await loadFontCore(await (await fetch(wasmUrl)).arrayBuffer())
      const bytes: Record<string, Uint8Array> = {}
      for (const [font, blob] of Object.entries(data.blobs)) bytes[font] = new Uint8Array(await blob.arrayBuffer())
      fonts = new OpenRecipe(data.recipe, (font) => bytes[font])
      return answer({ type: 'ready' })
    }
    const { size } = data
    const notes = new Set<string>()
    const made = fonts.build(size, { log: (line) => notes.add(line), progress: (done) => answer({ type: 'progress', size, done }) })
    answer({ type: 'done', size, data: made.buffer, crc: crc32(made), notes: [...notes] }, [made.buffer])
  } catch (error) {
    answer({ type: 'error', message: (error as Error).message })
  }
}

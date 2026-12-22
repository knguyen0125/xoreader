// Draws book pages with the fonts of a recipe. The pages come from XOReader's
// engine (../../../sim/web), so their pixels are the pixels of the X4.
import wasmUrl from '../core/wasm/font_core.wasm?url'
import { loadFontCore } from '../core/ft.ts'
import { OpenRecipe, type Recipe, fileName } from '../core/recipe.ts'
import { bookCharacters, sampleBook } from '../core/sample.ts'

export interface PreviewRequest {
  id: number
  recipe: Recipe
  /** With numbers for the files: a Blob is another object in each message. */
  fonts: Record<string, { id: number; blob: Blob }>
  /** null: the sample, or `text`. */
  book: { id: number; blob: Blob } | null
  text: string
  size: number
  smooth: boolean
  /** Pages to turn from the one that shows. */
  turn: number
}
export type PreviewAnswer =
  | { id: number; gray: Uint8Array; chapter: number; chapters: number; page: number; pages: number; missing: string }
  | { id: number; error: string }

interface Engine {
  FS: { mkdir(p: string): void; writeFile(p: string, d: Uint8Array): void; readdir(p: string): string[]; unlink(p: string): void; rmdir(p: string): void; stat(p: string): { mode: number }; isDir(mode: number): boolean }
  HEAPU8: Uint8Array
  UTF8ToString(p: number): string
  _xw_open(size: number, smooth: number, width: number, height: number): number
  _xw_error(): number
  _xw_chapters(): number
  _xw_pages(chapter: number): number
  _xw_page(chapter: number, page: number): number
  _xw_close(): void
}

const WIDTH = 480
const HEIGHT = 800
let engine: Engine
let now = { fonts: '', book: null as number | string | null, view: '' }
let characters = new Set<number>()
let missing = ''
let chapter = 0
let page = 0
/** The fonts are copied once: a change of an option needs only the new images. */
const bytes = new Map<number, Uint8Array>()

async function start() {
  const [core, make] = await Promise.all([
    fetch(wasmUrl).then((r) => r.arrayBuffer()),
    import(/* @vite-ignore */ new URL('/engine/xo_web.mjs', self.location.origin).href).catch(() => {
      throw new Error('The preview needs the engine: run xoreader/scripts/build-web.sh, then load this page again.')
    }),
  ])
  await loadFontCore(core)
  engine = await make.default({ locateFile: (file: string) => `/engine/${file}` })
  engine.FS.mkdir('/fonts')
}
let started: Promise<void> | undefined

function clear(dir: string) {
  for (const name of engine.FS.readdir(dir)) {
    if (name === '.' || name === '..') continue
    const path = `${dir}/${name}`
    if (engine.FS.isDir(engine.FS.stat(path).mode)) {
      clear(path)
      engine.FS.rmdir(path)
    } else engine.FS.unlink(path)
  }
}

async function draw(r: PreviewRequest): Promise<PreviewAnswer> {
  await (started ??= start())
  const book = r.book?.id ?? r.text
  if (book !== now.book) {
    engine._xw_close()
    const epub = r.book ? new Uint8Array(await r.book.blob.arrayBuffer()) : sampleBook(r.text)
    characters = await bookCharacters(epub)
    engine.FS.writeFile('/book.epub', epub)
    now = { fonts: '', book, view: '' }
    chapter = page = 0
  }
  const fontKey = JSON.stringify([r.recipe, Object.values(r.fonts).map(({ id }) => id)])
  if (fontKey !== now.fonts) {
    now.fonts = now.view = ''
    engine._xw_close()
    const used = new Map<string, Uint8Array>()
    for (const [font, { id, blob }] of Object.entries(r.fonts)) {
      if (!bytes.has(id)) bytes.set(id, new Uint8Array(await blob.arrayBuffer()))
      used.set(font, bytes.get(id)!)
    }
    // The CJK fonts have 100 MB: keep only what this recipe uses.
    const ids = new Set(Object.values(r.fonts).map(({ id }) => id))
    for (const id of bytes.keys()) if (!ids.has(id)) bytes.delete(id)
    const fonts = new OpenRecipe(r.recipe, (font) => used.get(font)!)
    try {
      clear('/fonts')
      for (const size of r.recipe.sizes!) engine.FS.writeFile(`/fonts/${fileName(r.recipe, size)}`, fonts.build(size, { only: characters }))
      missing = String.fromCodePoint(...fonts.missing(characters).slice(0, 24))
    } finally {
      fonts.free()
    }
    now.fonts = fontKey
  }
  const view = `${r.size} ${r.smooth}`
  if (view !== now.view) {
    // The page numbers of another size or font are different: keep the place in the chapter.
    const part = page / Math.max(1, engine._xw_pages(chapter))
    try { clear('/cache') } catch { /* the first time there is none */ }
    if (!engine._xw_open(r.size, r.smooth ? 1 : 0, WIDTH, HEIGHT)) throw new Error(engine.UTF8ToString(engine._xw_error()))
    now.view = view
    page = Math.floor(part * Math.max(1, engine._xw_pages(chapter)))
  }
  const chapters = engine._xw_chapters()
  page += r.turn
  while (page < 0 && chapter > 0) page = engine._xw_pages(--chapter) - 1
  while (chapter < chapters - 1 && page >= engine._xw_pages(chapter)) [chapter, page] = [chapter + 1, 0]
  const pages = engine._xw_pages(chapter)
  page = Math.max(0, Math.min(page, pages - 1))
  const at = engine._xw_page(chapter, page)
  if (!at) throw new Error('This page cannot be drawn.')
  return { id: r.id, gray: engine.HEAPU8.slice(at, at + WIDTH * HEIGHT), chapter, chapters, page, pages, missing }
}

// One after the other: a newer request replaces one that waits, but the page turns of both count.
let next: PreviewRequest | undefined
let busy = false
self.onmessage = async ({ data }: MessageEvent<PreviewRequest>) => {
  next = next ? { ...data, turn: data.turn + next.turn } : data
  if (busy) return
  busy = true
  while (next) {
    const request: PreviewRequest = next
    next = undefined
    const reply = await draw(request).catch((error: Error): PreviewAnswer => ({ id: request.id, error: error.message }))
    self.postMessage(reply, { transfer: 'gray' in reply ? [reply.gray.buffer] : [] })
  }
  busy = false
}

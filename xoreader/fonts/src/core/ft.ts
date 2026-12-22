// FreeType and HarfBuzz (../../wasm/font_core.c): faces, glyph images, instances.
import createModule from './wasm/font_core.mjs'

type Module = {
  HEAPU8: Uint8Array
  HEAP32: Int32Array
  HEAPU32: Uint32Array
  HEAPF32: Float32Array
  _malloc(n: number): number
  _free(p: number): void
  _xf_init(): number
  _xf_face_new(data: number, len: number): number
  _xf_face_free(id: number): void
  _xf_set_size(id: number, size64: number): number
  _xf_metrics(id: number, out: number): number
  _xf_top(id: number, glyph: number): number
  _xf_render(id: number, glyph: number, flags: number, info: number, out: number, cap: number): number
  _xf_instance(data: number, len: number, tags: number, values: number, count: number, outLen: number): number
}

export const AUTOHINT = 1
export const NO_HINTING = 2
export const RECENTRE = 4
export const DARKEN = 8

const IMAGE_BYTES = 1 << 18
let mod: Module
let info = 0
let image = 0

/** Call once before anything else. `wasm`: the bytes of font_core.wasm. */
export async function loadFontCore(wasm: Uint8Array | ArrayBuffer): Promise<void> {
  if (mod) return
  const m = (await createModule({ wasmBinary: wasm })) as Module
  if (m._xf_init() !== 0) throw new Error('FreeType did not start')
  mod = m
  info = alloc(24)
  image = alloc(IMAGE_BYTES)
}

function alloc(bytes: number): number {
  const p = mod._malloc(bytes)
  if (!p) throw new Error('Out of memory')
  return p
}

function copyIn(bytes: Uint8Array): number {
  const p = alloc(bytes.byteLength)
  mod.HEAPU8.set(bytes, p)
  return p
}

export interface GlyphImage {
  width: number
  height: number
  left: number
  top: number
  /** in 1/16 px */
  advance: number
  /** 2 bits per pixel, rows without padding */
  data: Uint8Array
}

export class Face {
  private readonly id: number
  readonly label: string
  private size = 0

  constructor(bytes: Uint8Array, label: string) {
    this.label = label
    const p = copyIn(bytes)
    this.id = mod._xf_face_new(p, bytes.byteLength)
    if (this.id < 0) {
      mod._free(p)
      throw new Error(`${label}: not a TTF or OTF font`)
    }
  }

  /** The size in 1/64 pt, at 150 DPI. */
  setSize(size64: number): void {
    if (size64 === this.size) return
    if (mod._xf_set_size(this.id, size64) !== 0) throw new Error(`${this.label}: no size ${size64 / 64} pt`)
    this.size = size64
  }

  render(glyph: number, flags: number): GlyphImage {
    const status = mod._xf_render(this.id, glyph, flags, info, image, IMAGE_BYTES)
    if (status !== 0) throw new Error(`${this.label}: glyph ${glyph} cannot be drawn (${status})`)
    const [width, height, left, top, advance, length] = mod.HEAP32.subarray(info >> 2, (info >> 2) + 6)
    return { width, height, left, top, advance, data: mod.HEAPU8.slice(image, image + length) }
  }

  /** The highest point of the outline in font units; null without an outline. */
  top(glyph: number): number | null {
    const y = mod._xf_top(this.id, glyph)
    this.size = 0
    return y === -32768 ? null : y
  }

  /** Line height, ascender and descender in whole pixels. */
  metrics(): { lineHeight: number; ascender: number; descender: number } {
    mod._xf_metrics(this.id, info)
    const [lineHeight, ascender, descender] = mod.HEAP32.subarray(info >> 2, (info >> 2) + 3)
    return { lineHeight, ascender, descender }
  }

  free(): void {
    mod._xf_face_free(this.id)
  }
}

/** A variable font with its axes at fixed values. Other axes stay at their default. */
export function instance(bytes: Uint8Array, axes: Record<string, number>): Uint8Array {
  const names = Object.keys(axes)
  const data = copyIn(bytes)
  const tags = alloc(4 * names.length + 4)
  const values = alloc(4 * names.length + 4)
  names.forEach((tag, i) => {
    mod.HEAPU32[(tags >> 2) + i] = [0, 1, 2, 3].reduce((t, k) => t * 256 + (tag.charCodeAt(k) || 32), 0)
    mod.HEAPF32[(values >> 2) + i] = axes[tag]
  })
  const made = mod._xf_instance(data, bytes.byteLength, tags, values, names.length, info)
  const length = mod.HEAP32[info >> 2]
  for (const p of [data, tags, values]) mod._free(p)
  if (!made) throw new Error('The variable font cannot be fixed at this weight')
  const out = mod.HEAPU8.slice(made, made + length)
  mod._free(made)
  return out
}

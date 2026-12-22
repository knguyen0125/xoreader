import {
  COMMON_CJK, COMMON_MATH, FAMILIES, LATIN, SERIF_FALLBACK, WENKAI,
} from '../core/families.ts'
import { parseRanges } from '../core/ranges.ts'
import { DEFAULT_OPTIONS, type FontRef, type Recipe, STYLES, type Style, checkName, fileName, fontsOf } from '../core/recipe.ts'
import { MIN_SIZE, READING_SIZES, type SizeFile, estimate, filesFor } from '../core/sizes.ts'
import type { BuildAnswer, BuildRequest } from './build.worker.ts'
import { addFiles, blobOf, has, infoOf, names, refFor, stylesFrom, titleOf } from './library.ts'
import { type Made, canWriteFolder, download, downloadZip, saveToFolder } from './output.ts'
import type { PreviewAnswer, PreviewRequest } from './preview.worker.ts'

// --- What the page knows -------------------------------------------------------

const STYLE_NAMES: Record<Style, string> = { regular: 'Regular', bold: 'Bold', italic: 'Italic', bolditalic: 'Bold italic' }
const AXIS_NAMES: Record<string, string> = { wght: 'Weight', wdth: 'Width', opsz: 'Optical size', slnt: 'Slant', GRAD: 'Grade' }
/** Groups of characters, and the fallback font that has them. CJK groups use all of COMMON_CJK. */
const GROUPS: { id: string; label: string; font?: string }[] = [
  { id: 'cjk-sc', label: 'Chinese, simplified' }, { id: 'cjk-tc', label: 'Chinese, traditional' },
  { id: 'cjk-jp', label: 'Japanese' }, { id: 'hangul', label: 'Korean' },
  { id: 'hebrew', label: 'Hebrew', font: 'NotoSansHebrew-Regular.ttf' },
  { id: 'armenian', label: 'Armenian', font: 'NotoSansArmenian-Regular.ttf' },
  { id: 'georgian', label: 'Georgian', font: 'NotoSansGeorgian-Regular.ttf' },
  { id: 'ethiopic', label: 'Ethiopic', font: 'NotoSansEthiopic-Regular.ttf' },
  { id: 'cherokee', label: 'Cherokee', font: 'NotoSansCherokee-Regular.ttf' },
  { id: 'tifinagh', label: 'Tifinagh', font: 'NotoSansTifinagh-Regular.ttf' },
  { id: 'ipa-chars', label: 'Phonetic letters' }, { id: 'emoji', label: 'Emoji', font: 'NotoEmoji-Regular.ttf' },
]
const isCjk = (id: string) => id.startsWith('cjk-') || id === 'hangul'

const copy = (recipe: Recipe): Recipe => structuredClone(recipe)
let recipe = copy(FAMILIES[0].recipe)
/** All files that the recipe can have, and the ones that Human took out. */
let files: SizeFile[] = []
let without = new Set<number>()
/** The recipe with its files, for the workers. */
const complete = (): Recipe & { sizes: number[] } =>
  ({ ...copy(recipe), sizes: files.map((f) => f.size).filter((s) => !without.has(s)) })
const view = { size: 14, smooth: false, book: null as Blob | null, text: '' }

const $ = <T extends HTMLElement>(id: string) => document.getElementById(id) as T
type Child = Node | string
function h<K extends keyof HTMLElementTagNameMap>(
  tag: K, set: Partial<HTMLElementTagNameMap[K]> = {}, ...children: Child[]
): HTMLElementTagNameMap[K] {
  const element = Object.assign(document.createElement(tag), set)
  element.append(...children)
  return element
}
function check(id: string, label: Child, checked: boolean, change: (on: boolean) => void, type = 'checkbox', name = '') {
  const input = h('input', { type, id, checked, name })
  input.addEventListener('change', () => change(input.checked))
  return h('div', { className: 'check' }, input, h('label', { htmlFor: id }, label))
}
/** Fills an element again; the focus stays on the control with the same id. */
function fill(element: HTMLElement, ...children: Child[]) {
  const focus = document.activeElement?.id
  element.replaceChildren(...children)
  if (focus && focus !== document.activeElement?.id) document.getElementById(focus)?.focus()
}
const showError = (id: string, message: string) => {
  $(`${id}-error`).textContent = message
  $(id).setAttribute('aria-invalid', String(Boolean(message)))
}

// --- Characters ------------------------------------------------------------------

const words = () => recipe.characters.split(/[\s,]+/).filter(Boolean)
const groupsOn = () => GROUPS.filter(({ id }) => words().includes(id)).map(({ id }) => id)
const base = new Set(LATIN.split(', '))
const moreText = () => words().filter((w) => !base.has(w) && !GROUPS.some(({ id }) => id === w)).join(', ')

/** The characters of the recipe, and the fallback fonts that they need. */
function setCharacters(groups: string[], more: string) {
  recipe.characters = [LATIN, ...GROUPS.filter(({ id }) => groups.includes(id)).map(({ id }) => id), more].filter(Boolean).join(', ')
  const automatic = new Set([...COMMON_CJK.map((r) => r.font), ...COMMON_MATH.map((r) => r.font)])
  const added = recipe.common.filter((r) => !automatic.has(r.font))
  const start = recipe.fallback.regular?.some((r) => r.font === 'noto-serif.ttf') && recipe.name.startsWith('XO-Bitter')
    ? FAMILIES[0].recipe.common : COMMON_MATH
  recipe.common = [...added, ...(groups.some(isCjk) ? COMMON_CJK
    : [...start, ...GROUPS.filter(({ id, font }) => font && groups.includes(id)).map(({ font }) => ({ font: font! }))])]
  const chinese = groups.some((id) => id.startsWith('cjk-'))
  for (const style of STYLES) {
    const list = (recipe.fallback[style] ?? []).filter((r) => !r.font.startsWith('wenkai-'))
    if (chinese) list.push(style.startsWith('bold') ? WENKAI.medium : WENKAI.regular)
    recipe.fallback[style] = list
  }
}

// --- The form ----------------------------------------------------------------------

function showStart() {
  const chosen = FAMILIES.find((f) => f.recipe.name === recipe.name)?.recipe.name
  const legend = $('start').querySelector('legend')!
  fill($('start'), legend, ...FAMILIES.map((f, i) => check(`start-${i}`,
    h('span', {}, f.recipe.name, h('small', {}, f.about)), f.recipe.name === chosen, () => {
      recipe = copy(f.recipe)
      showAll()
    }, 'radio', 'start')))
}

function showStyles() {
  const rows = STYLES.flatMap((style) => {
    const id = `style-${style}`
    const select = h('select', { id },
      ...(style === 'regular' ? [] : [h('option', { value: '' }, 'None')]),
      ...names().map((font) => h('option', { value: font }, titleOf(font))))
    select.value = recipe.styles[style]?.font ?? ''
    select.addEventListener('change', async () => {
      if (select.value) recipe.styles[style] = await refFor(select.value, style.startsWith('bold'))
      else delete recipe.styles[style]
      if (style === 'regular') void showSizes()
      changed()
      void showAxes()
    })
    return [h('label', { htmlFor: id }, STYLE_NAMES[style]), select]
  })
  fill($('styles'), h('div', { className: 'pairs' }, ...rows))
}

async function showAxes() {
  const legend = $('axes').querySelector('legend')!
  const styles = STYLES.filter((style) => recipe.styles[style])
  const infos = await Promise.all(styles.map((style) => infoOf(recipe.styles[style]!.font).catch(() => null)))
  const sliders = styles.flatMap((style, i) => (infos[i]?.axes ?? []).filter((a) => a.max > a.min).map((axis) => {
    const ref = recipe.styles[style]!
    const id = `axis-${style}-${axis.tag}`
    const value = ref.axes?.[axis.tag] ?? axis.value
    const output = h('output', {}, String(value))
    output.htmlFor.add(id)
    const input = h('input', { type: 'range', id, min: String(axis.min), max: String(axis.max), step: axis.max - axis.min > 50 ? '10' : 'any' })
    input.value = String(value)
    input.addEventListener('input', () => {
      const now = Math.round(Number(input.value) * 10) / 10
      output.textContent = String(now)
      ref.axes = { ...ref.axes, [axis.tag]: now }
      changed()
    })
    return h('div', { className: 'slider' }, h('label', { htmlFor: id }, `${STYLE_NAMES[style]}: ${AXIS_NAMES[axis.tag] ?? axis.tag}`), input, output)
  }))
  fill($('axes'), legend, ...(sliders.length ? sliders : [h('p', { className: 'hint' }, 'These font files have one fixed weight.')]))
}

function showCharacters() {
  const on = groupsOn()
  const [legend, hint] = $('groups').children
  fill($('groups'), legend, hint, h('div', { className: 'checks' }, ...GROUPS.map(({ id, label }) =>
    check(`group-${id}`, label, on.includes(id), (now) => {
      setCharacters(now ? [...groupsOn(), id] : groupsOn().filter((g) => g !== id), moreText())
      showFallback()
      showSummary()
      changed()
    }))))
  $<HTMLInputElement>('more').value = moreText()
}

function setReading(sizes: number[]) {
  recipe.reading = [...new Set(sizes)].sort((a, b) => a - b)
  delete recipe.sizes
  without.clear()
  void showSizes()
}

/** Reading sizes, the files that they need, and the space that these take. */
async function showSizes() {
  const now = recipe
  const info = await infoOf(recipe.styles.regular.font).catch(() => null)
  if (now !== recipe) return
  files = filesFor(recipe.reading, info?.dropCap(recipe.options.lineHeight) ?? 2.8)
  if (document.activeElement?.id !== 'line-height') {
    $<HTMLInputElement>('line-height').value = (recipe.options.lineHeight ?? info?.lineHeight ?? 1.2).toFixed(2)
  }
  $('line-height-hint').textContent = `Space for one line, as a factor of the size. The font says ${(info?.lineHeight ?? 1.2).toFixed(2)}. ` +
    'A book or the reader settings can change it.'
  for (const size of recipe.sizes ?? []) { // loaded settings can have more files
    if (!files.some((f) => f.size === size)) files.push({ size, reading: false, reasons: ['selected'] })
  }
  files.sort((a, b) => a.size - b.size)
  const [legend, hint] = $('sizes').children
  fill($('sizes'), legend, hint, h('div', { className: 'checks' }, ...READING_SIZES.map((size) =>
    check(`size-${size}`, String(size), recipe.reading.includes(size), (on) =>
      setReading(on ? [...recipe.reading, size] : recipe.reading.filter((s) => s !== size))))))
  const other = recipe.reading.filter((s) => !READING_SIZES.includes(s)).join(', ')
  if (document.activeElement?.id !== 'other-sizes') $<HTMLInputElement>('other-sizes').value = other
  const [listLegend, listHint] = $('file-list').children
  fill($('file-list'), listLegend, listHint, ...files.map((f) =>
    check(`file-${f.size}`, h('span', {}, h('b', {}, `${f.size} pt`), h('small', {}, f.reasons.join(', '))), !without.has(f.size), (on) => {
      if (on) without.delete(f.size)
      else without.add(f.size)
      showSummary()
      changed()
    })))
  showSummary()
  showViewSizes()
  changed()
}

function showSummary() {
  const { sizes } = complete()
  const on = groupsOn()
  // The parts of the CJK letters, measured with XO-Bitter at 14 pt.
  const cjk = Math.max(on.includes('cjk-tc') ? 0.81 : 0, on.includes('cjk-sc') || on.includes('cjk-jp') ? 0.62 : 0) +
    (on.includes('hangul') ? 0.16 : 0) + (on.includes('emoji') ? 0.03 : 0)
  const megabytes = sizes.reduce((sum, size) => sum + estimate(size, cjk), 0)
  $('size-summary').textContent = sizes.length
    ? `${sizes.length} files: ${sizes.join(', ')} pt. About ${Math.round(megabytes)} MB.` : 'Select one size or more.'
}

function showOptions() {
  const { options } = recipe
  $<HTMLSelectElement>('hinting').value = options.hinting
  $<HTMLSelectElement>('smallCaps').value = options.smallCaps
  for (const id of ['darken', 'recentre', 'figures'] as const) $<HTMLInputElement>(id).checked = options[id]
}

function showFallback() {
  const list = (title: string, id: string, refs: FontRef[], set: (refs: FontRef[]) => void) => {
    const update = (now: FontRef[]) => {
      set(now)
      showFallback()
      changed()
    }
    const button = (key: string, text: string, label: string, disabled: boolean, click: () => void) => {
      const b = h('button', { type: 'button', id: `${id}-${key}`, disabled, title: label, ariaLabel: label }, text)
      b.addEventListener('click', click)
      return b
    }
    const items = refs.map((ref, i) => h('li', {},
      h('span', {}, titleOf(ref.font) + (ref.axes?.wght ? ` ${ref.axes.wght}` : '') + (ref.only ? ' (Chinese only)' : '')),
      button(`up-${i}`, '↑', `${titleOf(ref.font)}: earlier`, i === 0, () =>
        update(refs.with(i, refs[i - 1]).with(i - 1, ref))),
      button(`out-${i}`, '×', `${titleOf(ref.font)}: remove`, false, () => update(refs.toSpliced(i, 1)))))
    const add = h('select', { id: `${id}-add`, ariaLabel: `Add a fallback font: ${title}` }, h('option', { value: '' }, 'Add a font…'),
      ...names().map((font) => h('option', { value: font }, titleOf(font))))
    add.addEventListener('change', async () => {
      if (add.value) update([...refs, await refFor(add.value, title.startsWith('Bold'))])
    })
    return h('div', { className: 'list' }, h('h3', {}, title), h('ol', {}, ...items), add)
  }
  fill($('fallback-lists'),
    ...STYLES.map((style) => list(STYLE_NAMES[style], `fb-${style}`, recipe.fallback[style] ?? [], (refs) => {
      recipe.fallback[style] = refs
    })),
    list('All styles', 'fb-common', recipe.common, (refs) => { recipe.common = refs }))
}

function showViewSizes() {
  const select = $<HTMLSelectElement>('size')
  if (!recipe.reading.includes(view.size)) {
    view.size = recipe.reading.toSorted((a, b) => Math.abs(a - 14) - Math.abs(b - 14))[0] ?? 14
  }
  fill(select, ...recipe.reading.map((size) => h('option', { value: String(size) }, `${size} pt`)))
  select.value = String(view.size)
}

function showAll() {
  $<HTMLInputElement>('name').value = recipe.name
  showError('name', '')
  showError('more', '')
  showError('other-sizes', '')
  without = new Set(recipe.sizes ? files.map((f) => f.size).filter((s) => !recipe.sizes!.includes(s)) : [])
  showStart()
  showStyles()
  showCharacters()
  showOptions()
  showFallback()
  void showSizes()
  void showAxes()
}

// --- Preview -----------------------------------------------------------------------

const previewWorker = new Worker(new URL('./preview.worker.ts', import.meta.url), { type: 'module' })
let request = 0
let timer: ReturnType<typeof setTimeout> | undefined
let turns = 0

/** Something in the recipe or the view is different: draw again, and forget the built files. */
function changed(wait = 150) {
  if (!building) $('result').hidden = true
  $('status').textContent = ''
  clearTimeout(timer)
  timer = setTimeout(() => void askPreview(), wait)
}

const fileIds = new WeakMap<Blob, number>()
let lastId = 0
function numbered(blob: Blob) {
  if (!fileIds.has(blob)) fileIds.set(blob, ++lastId)
  return { id: fileIds.get(blob)!, blob }
}

async function blobsOf(fonts: string[]): Promise<Record<string, Blob>> {
  return Object.fromEntries(await Promise.all(fonts.map(async (font) => [font, await blobOf(font)] as const)))
}

async function askPreview() {
  const id = ++request
  const now = complete()
  const note = $('preview-note')
  if (!now.sizes.length) return void (note.textContent = 'Select one size or more.')
  const slow = setTimeout(() => { note.textContent = 'The page is not ready yet. New fallback fonts load once.' }, 700)
  try {
    const blobs = await blobsOf(fontsOf(now))
    if (id !== request) return
    const turn = turns
    turns = 0
    previewWorker.postMessage({
      id, recipe: now, turn, size: view.size, smooth: view.smooth, text: view.text, book: view.book && numbered(view.book),
      fonts: Object.fromEntries(Object.entries(blobs).map(([font, blob]) => [font, numbered(blob)])),
    } satisfies PreviewRequest)
    await new Promise<void>((done) => previewWorker.addEventListener('message', () => done(), { once: true }))
  } catch (error) {
    if (id === request) note.textContent = (error as Error).message
  } finally {
    clearTimeout(slow)
  }
}

previewWorker.onmessage = ({ data }: MessageEvent<PreviewAnswer>) => {
  if (data.id !== request) return
  const note = $('preview-note')
  if ('error' in data) return void (note.textContent = data.error)
  const canvas = $<HTMLCanvasElement>('page')
  const image = new ImageData(canvas.width, canvas.height)
  const pixels = new Uint32Array(image.data.buffer)
  data.gray.forEach((v, i) => { pixels[i] = 0xff000000 | (v << 16) | (v << 8) | v })
  canvas.getContext('2d')!.putImageData(image, 0, 0)
  $('where').textContent = (data.chapters > 1 ? `Chapter ${data.chapter + 1} of ${data.chapters}, page ` : 'Page ') + `${data.page + 1} of ${data.pages}`
  // The focus must not get lost, so the buttons stay enabled in name only.
  const first = data.page === 0 && data.chapter === 0
  const last = data.page === data.pages - 1 && data.chapter === data.chapters - 1
  $('previous').ariaDisabled = String(first)
  $('next').ariaDisabled = String(last)
  note.textContent = data.missing ? `Not in this family: ${[...data.missing].join(' ')}${[...data.missing].length === 24 ? ' …' : ''}` : ''
}

for (const [id, step] of [['previous', -1], ['next', 1]] as const) {
  $(id).addEventListener('click', () => {
    if ($(id).ariaDisabled === 'true') return
    turns += step
    clearTimeout(timer)
    void askPreview()
  })
}
$('size').addEventListener('change', () => {
  view.size = Number($<HTMLSelectElement>('size').value)
  void askPreview()
})
$('smooth').addEventListener('change', () => {
  view.smooth = $<HTMLInputElement>('smooth').checked
  void askPreview()
})
function showBook(book: Blob | null, text: string) {
  Object.assign(view, { book, text })
  $('sample').hidden = !book && !text
  turns = 0
  void askPreview()
}
let typing: ReturnType<typeof setTimeout> | undefined
$('text').addEventListener('input', () => {
  clearTimeout(typing)
  typing = setTimeout(() => showBook(null, $<HTMLTextAreaElement>('text').value), 300)
})
$('book').addEventListener('change', () => {
  const [file] = $<HTMLInputElement>('book').files ?? []
  if (file) showBook(file, '')
})
$('sample').addEventListener('click', () => {
  $<HTMLTextAreaElement>('text').value = ''
  $<HTMLInputElement>('book').value = ''
  $('text').focus()
  showBook(null, '')
})

// --- The controls that stay ------------------------------------------------------

$('name').addEventListener('input', () => {
  recipe.name = $<HTMLInputElement>('name').value.trim()
  if (!checkName(recipe.name)) showError('name', '')
  for (const radio of document.querySelectorAll<HTMLInputElement>('[name=start]')) radio.checked = false
  changed()
})
$('name').addEventListener('blur', () => showError('name', checkName(recipe.name) ?? ''))
for (const id of ['hinting', 'smallCaps'] as const) {
  $(id).addEventListener('change', () => {
    Object.assign(recipe.options, { [id]: $<HTMLSelectElement>(id).value })
    changed()
  })
}
for (const id of ['darken', 'recentre', 'figures'] as const) {
  $(id).addEventListener('change', () => {
    recipe.options[id] = $<HTMLInputElement>(id).checked
    changed()
  })
}
$('line-height').addEventListener('change', () => {
  const input = $<HTMLInputElement>('line-height')
  const value = Number(input.value)
  if (value >= 0.9 && value <= 2) recipe.options.lineHeight = value
  else delete recipe.options.lineHeight
  input.blur()
  void showSizes()
})
$('more').addEventListener('change', () => {
  const text = $<HTMLInputElement>('more').value.trim()
  try {
    parseRanges(text)
  } catch (error) {
    return showError('more', (error as Error).message)
  }
  showError('more', '')
  setCharacters(groupsOn(), text)
  showFallback()
  changed()
})

$('other-sizes').addEventListener('change', () => {
  const list = $<HTMLInputElement>('other-sizes').value.split(/[\s,;]+/).filter(Boolean).map(Number)
  if (!list.every((n) => Number.isInteger(n) && n >= MIN_SIZE && n <= 24)) {
    return showError('other-sizes', `Use whole numbers from ${MIN_SIZE} to 24.`)
  }
  showError('other-sizes', '')
  setReading([...recipe.reading.filter((s) => READING_SIZES.includes(s)), ...list])
})

async function useFiles(files: Iterable<File>) {
  const { added, errors } = await addFiles(files)
  if (added.length) {
    const { styles, family } = await stylesFrom(added)
    if (styles.regular) {
      recipe = {
        ...copy(FAMILIES[0].recipe), styles: styles as Recipe['styles'], fallback: structuredClone(SERIF_FALLBACK), common: COMMON_MATH,
        // Some fonts for computers have very close lines: too close for a book.
        options: { ...DEFAULT_OPTIONS, ...((await infoOf(styles.regular.font)).lineHeight < 1.15 ? { lineHeight: 1.3 } : {}) }, reading: recipe.reading, name: family.replace(/[^A-Za-z0-9]+/g, '-').replace(/^-+|-+$/g, '').slice(0, 31) || 'My-Font',
      }
      showAll()
    }
  }
  $('files-error').textContent = errors.join(' ')
}
$('files').addEventListener('change', () => {
  const input = $<HTMLInputElement>('files')
  void useFiles([...(input.files ?? [])]).then(() => { input.value = '' })
})
const drop = $('drop')
// The whole window takes files: a miss of the box must not open the file in the browser.
window.addEventListener('dragover', (event) => {
  if (!event.dataTransfer?.types.includes('Files')) return
  event.preventDefault()
  drop.classList.add('over')
})
window.addEventListener('dragleave', (event) => { if (!event.relatedTarget) drop.classList.remove('over') })
window.addEventListener('drop', (event) => {
  event.preventDefault()
  drop.classList.remove('over')
  const files = [...(event.dataTransfer?.files ?? [])]
  const book = files.find((f) => /\.epub$/i.test(f.name))
  if (book) showBook(book, '')
  const others = files.filter((f) => f !== book)
  if (others.length) void useFiles(others)
})

$('save-recipe').addEventListener('click', () =>
  download(`${recipe.name || 'font'}.json`, new Blob([JSON.stringify(without.size ? complete() : recipe, null, 2) + '\n'], { type: 'application/json' })))
$('load-recipe').addEventListener('change', async () => {
  const input = $<HTMLInputElement>('load-recipe')
  const [file] = input.files ?? []
  input.value = ''
  if (!file) return
  try {
    const loaded = JSON.parse(await file.text()) as Recipe
    if (!loaded.styles?.regular || !Array.isArray(loaded.reading)) throw new Error('This file has no font settings.')
    parseRanges(loaded.characters)
    const lost = fontsOf(loaded).filter((font) => !has(font))
    if (lost.length) throw new Error(`First choose these font files, then load the settings again: ${lost.join(', ')}`)
    recipe = { ...loaded, options: { ...DEFAULT_OPTIONS, ...loaded.options } }
    files = filesFor(recipe.reading, (await infoOf(recipe.styles.regular.font)).dropCap(recipe.options.lineHeight))
    showAll()
  } catch (error) {
    $('status').textContent = (error as Error).message
  }
})

// --- Build ---------------------------------------------------------------------------

let building: { cancel(): void } | undefined
let made: Made[] = []

function build(now: Recipe & { sizes: number[] }, blobs: Record<string, Blob>, progress: (done: number) => void): { files: Promise<Made[]>; cancel(): void } {
  const cjk = now.common.length === COMMON_CJK.length
  // A thread with the CJK fonts needs about 1 GB.
  const threads = Math.min(now.sizes.length, cjk ? 4 : 8, Math.max(1, navigator.hardwareConcurrency - 2))
  const jobs = now.sizes.toSorted((a, b) => b - a)
  const part = new Map(jobs.map((size) => [size, 0]))
  const files = new Map<number, Made>()
  const workers: Worker[] = []
  let stop: (error: Error) => void = () => {}
  const all = new Promise<Made[]>((done, fail) => {
    stop = fail
    for (let i = 0; i < threads; i++) {
      const worker = new Worker(new URL('./build.worker.ts', import.meta.url), { type: 'module' })
      workers.push(worker)
      const ask = (message: BuildRequest) => worker.postMessage(message)
      const next = () => {
        const size = jobs.shift()
        if (size) ask({ size })
        else worker.terminate()
      }
      worker.onerror = () => fail(new Error('A thread of the build stopped. Perhaps the memory of the browser is full: select fewer sizes.'))
      worker.onmessage = ({ data }: MessageEvent<BuildAnswer>) => {
        if (data.type === 'error') return fail(new Error(data.message))
        if (data.type === 'progress') {
          part.set(data.size, data.done)
          // A large size takes a little longer than a small one.
          return progress([...part.values()].reduce((a, b) => a + b, 0) / part.size)
        }
        if (data.type === 'done') {
          files.set(data.size, { name: fileName(now, data.size), blob: new Blob([data.data]), crc: data.crc })
          part.set(data.size, 1)
          if (files.size === now.sizes.length) done(now.sizes.map((size) => files.get(size)!))
        }
        next()
      }
      ask({ recipe: now, blobs })
    }
  }).finally(() => workers.forEach((w) => w.terminate()))
  return { files: all, cancel: () => stop(new Error('Cancelled.')) }
}

$('form').addEventListener('submit', async (event) => {
  event.preventDefault()
  if (building) return
  const wrongName = checkName(recipe.name)
  showError('name', wrongName ?? '')
  if (wrongName) return $('name').focus()
  if ($('more').getAttribute('aria-invalid') === 'true') {
    $<HTMLDetailsElement>('advanced').open = true
    return $('more').focus()
  }
  const now = complete()
  if (!recipe.reading.length || !now.sizes.length) {
    $('status').textContent = 'Select one reading size or more.'
    return $(`size-${READING_SIZES[0]}`).focus()
  }
  const bar = $<HTMLProgressElement>('bar')
  const button = $<HTMLButtonElement>('build')
  let cancelled = false
  building = { cancel: () => { cancelled = true } }
  button.disabled = true
  $('cancel').hidden = false
  $('result').hidden = true
  $('progress').hidden = false
  $('status').textContent = ''
  bar.removeAttribute('value')
  $('bar-label').textContent = 'The fonts load'
  try {
    const blobs = await blobsOf(fontsOf(now))
    if (cancelled) throw new Error('Cancelled.')
    $('bar-label').textContent = `${now.name}, ${now.sizes.length} sizes`
    const started = performance.now()
    const job = build(now, blobs, (done) => { bar.value = done })
    building = job
    made = await job.files
    const total = made.reduce((n, { blob }) => n + blob.size, 0)
    const mb = (n: number) => `${(n / 1e6).toFixed(1)} MB`
    $('files-made').replaceChildren(...made.map(({ name, blob }) => h('li', {}, h('span', {}, name), h('span', {}, mb(blob.size)))))
    $('status').textContent = `${now.name} is ready: ${made.length} files, ${mb(total)}, in ${((performance.now() - started) / 1000).toFixed(0)} s.`
    $('to-folder').onclick = () => void save(now.name)
    $('to-zip').onclick = () => downloadZip(now.name, made)
    $('result').hidden = false
  } catch (error) {
    $('status').textContent = (error as Error).message
  } finally {
    building = undefined
    button.disabled = false
    $('cancel').hidden = true
    $('progress').hidden = true
  }
})
$('cancel').addEventListener('click', () => building?.cancel())

async function save(family: string) {
  const button = $<HTMLButtonElement>('to-folder')
  button.disabled = true
  try {
    const path = await saveToFolder(family, made, (name) => { $('status').textContent = `${name} is written` },
      (old) => confirm(`This folder has ${old.length} files of an earlier build of ${family}:\n${old.join(', ')}\n\n` +
        'The X4 would show their sizes too. Remove these files?'))
    $('status').textContent = path ? `Saved in ${path}. Eject the card before it is removed.` : ''
  } catch (error) {
    $('status').textContent = `The files could not be written: ${(error as Error).message}`
  } finally {
    button.disabled = false
  }
}
if (!canWriteFolder()) {
  $('to-folder').hidden = true
  $('to-zip').classList.add('primary')
}

showAll()

// Builds .cpfont families from the command line. Run it through build.sh.
//
//   fonts/build.sh                      every family without CJK
//   fonts/build.sh XO-Bitter-CJK        one family of src/core/families.ts
//   fonts/build.sh --reading 14,16 XO-Bitter
//                                       reading sizes (default 14), with the files that they need: notes,
//                                       headings and drop caps
//   fonts/build.sh --sizes 14 XO-Bitter only these files
//   fonts/build.sh --list
//   fonts/build.sh --recipe my.json     settings that the page saved, with the font files next to it
//   fonts/build.sh --name MyFont --regular a.ttf [--bold b.ttf] [--italic c.ttf] [--bolditalic d.ttf] [--cjk]
//                                       a family from any TTF or OTF files
//
// Output: out/fonts/<family>/<family>_<pt>.cpfont. Copy the folder <family> to
// /fonts on the SD card. Files that exist are not built again.
import { closeSync, existsSync, openSync, readFileSync, readSync } from 'node:fs'
import { availableParallelism, totalmem } from 'node:os'
import { dirname, join, resolve } from 'node:path'
import { parseArgs } from 'node:util'
import { Worker } from 'node:worker_threads'
import { COMMON, COMMON_CJK, CJK, FAMILIES, LATIN, SERIF_FALLBACK, SOURCES, cjkFallback } from './core/families.ts'
import { DEFAULT_OPTIONS, type Recipe, STYLES, checkName, fileName, filesOf, fontsOf } from './core/recipe.ts'
import { SUPPORT_SIZE_FLAG } from './core/blocks.ts'
import { MAX_SIZE, MIN_SIZE } from './core/sizes.ts'
import { FONT_DIR, sourceFile } from './node/files.ts'
import type { Job } from './node/worker.ts'

function fail(text: string): never {
  console.error(text)
  process.exit(2)
}

const { values: args, positionals } = parseArgs({
  allowPositionals: true,
  options: {
    list: { type: 'boolean' }, reading: { type: 'string' }, sizes: { type: 'string' }, jobs: { type: 'string' }, out: { type: 'string' },
    recipe: { type: 'string' }, name: { type: 'string' }, cjk: { type: 'boolean' }, regular: { type: 'string' },
    bold: { type: 'string' }, italic: { type: 'string' }, bolditalic: { type: 'string' },
  },
})

if (args.list) {
  for (const { recipe, about } of FAMILIES) console.log(`${recipe.name.padEnd(20)} ${about}`)
  process.exit(0)
}

const isCjk = (recipe: Recipe) => recipe.characters.includes('cjk-')

function recipes(): Recipe[] {
  if (args.recipe) {
    // Own font files are next to the recipe.
    const recipe = JSON.parse(readFileSync(args.recipe, 'utf8')) as Recipe
    const refs = [...Object.values(recipe.styles), ...Object.values(recipe.fallback).flat(), ...recipe.common]
    for (const ref of refs) if (!SOURCES[ref.font]) ref.font = resolve(dirname(args.recipe), ref.font)
    return [recipe]
  }
  if (args.name) {
    if (!args.regular || positionals.length) fail('--name needs --regular, and no family of the list')
    const styles = Object.fromEntries(STYLES.filter((s) => args[s]).map((s) => [s, { font: resolve(args[s]!) }]))
    return [{
      name: args.name, reading: [14], characters: args.cjk ? `${LATIN}, ${CJK}` : LATIN,
      styles: styles as Recipe['styles'],
      fallback: args.cjk ? cjkFallback({ styles: styles as Recipe['styles'], fallback: SERIF_FALLBACK }) : SERIF_FALLBACK,
      common: args.cjk ? COMMON_CJK : COMMON, options: DEFAULT_OPTIONS,
    }]
  }
  if (!positionals.length) return FAMILIES.map((f) => f.recipe).filter((r) => !isCjk(r))
  return positionals.map((name) =>
    FAMILIES.find((f) => f.recipe.name === name)?.recipe ?? fail(`Unknown family ${name} (see --list)`))
}

function numbers(text: string): number[] {
  const list = text.split(',').map(Number)
  return list.every((n) => Number.isInteger(n) && n >= MIN_SIZE && n <= MAX_SIZE) ? list
    : fail(`Sizes are whole numbers from ${MIN_SIZE} to ${MAX_SIZE}, for example 12,14`)
}

/** A file that exists stays, except when its mark for reading sizes is different now. */
function isCurrent(path: string, reading: boolean): boolean {
  if (!existsSync(path)) return false
  const file = openSync(path, 'r')
  const header = Buffer.alloc(12)
  readSync(file, header, 0, 12, 0)
  closeSync(file)
  return ((header.readUInt16LE(10) & SUPPORT_SIZE_FLAG) === 0) === reading
}

const chosen = recipes().map((recipe) => ({
  ...recipe, reading: args.reading ? numbers(args.reading) : recipe.reading,
  sizes: args.sizes ? numbers(args.sizes) : args.reading ? undefined : recipe.sizes,
}))
const jobs: Job[] = []
const paths: Record<string, string> = {}
for (const recipe of chosen) {
  const wrong = checkName(recipe.name)
  if (wrong) fail(`The name "${recipe.name}": ${wrong}`)
  const dir = join(args.out ?? FONT_DIR, recipe.name)
  let missing: number[] = []
  // The regular font is the first one: its proportions decide the sizes.
  for (const font of fontsOf(recipe)) {
    if (!SOURCES[font] && !existsSync(font)) fail(`No such font file: ${font}`)
    paths[font] = SOURCES[font] ? await sourceFile(font) : font
    if (font !== recipe.styles.regular.font) continue
    const files = filesOf(recipe, readFileSync(paths[font]))
    missing = files.filter((f) => !isCurrent(join(dir, fileName(recipe, f.size)), f.reading)).map((f) => f.size)
    console.log(`${recipe.name}: ${files.map((f) => (f.reading ? `[${f.size}]` : f.size)).join(' ')} pt, ${missing.length} to build`)
    if (!missing.length) break
  }
  jobs.push(...missing.sort((a, b) => b - a).map((size) => ({ recipe, size, dir })))
}

// A thread with the CJK fonts needs up to 1.2 GB.
const memory = Math.floor(totalmem() / (chosen.some(isCjk) ? 3e9 : 1e9))
const threads = Math.min(jobs.length, Number(args.jobs) || Math.max(1, Math.min(availableParallelism() - 2, memory)))
let failed = 0
await Promise.all(Array.from({ length: threads }, () => new Promise<void>((done) => {
  const worker = new Worker(new URL('./node/worker.ts', import.meta.url), { workerData: { paths } })
  let job: Job | undefined
  const next = () => {
    job = jobs.shift()
    if (job) worker.postMessage(job)
    else void worker.terminate().then(() => done())
  }
  worker.on('message', ({ bytes, notes }: { bytes: number; notes: string[] }) => {
    console.log(`  ${fileName(job!.recipe, job!.size)}: ${(bytes / 1e6).toFixed(1)} MB${notes.map((n) => `\n    ${n}`).join('')}`)
    next()
  })
  worker.on('error', (error) => {
    console.error(`  FAILED ${job ? fileName(job.recipe, job.size) : ''}: ${(error as Error).message}`)
    failed++
    done()
  })
  next()
})))
process.exit(failed || jobs.length ? 1 : 0)

// Where the built files go: a folder (the SD card), or a ZIP download.
import { zipFrame } from '../core/zip.ts'

export interface Made {
  name: string
  blob: Blob
  crc: number
}

interface Folder {
  name: string
  keys(): AsyncIterable<string>
  removeEntry(name: string): Promise<void>
  getDirectoryHandle(name: string, options?: { create: boolean }): Promise<Folder>
  getFileHandle(name: string, options: { create: boolean }): Promise<{
    createWritable(): Promise<{ write(data: Blob): Promise<void>; close(): Promise<void> }>
  }>
}
declare global {
  interface Window {
    showDirectoryPicker?(options: { id: string; mode: 'readwrite' }): Promise<Folder>
  }
}

export const canWriteFolder = () => 'showDirectoryPicker' in window

/** Returns the path of the family folder, or null when the user cancels. */
export async function saveToFolder(
  family: string, files: Made[], progress: (name: string) => void, mayRemove: (names: string[]) => boolean,
): Promise<string | null> {
  let folder: Folder
  try {
    folder = await window.showDirectoryPicker!({ id: 'fonts', mode: 'readwrite' })
  } catch (error) {
    if ((error as DOMException).name === 'AbortError') return null
    throw error
  }
  let path = folder.name
  // The root of a card has one of these folders: the fonts belong into /fonts.
  const isCard = (await Promise.all(['.crosspoint', 'fonts', '.fonts'].map((name) =>
    folder.getDirectoryHandle(name).then(() => true, () => false)))).some(Boolean)
  if (isCard) {
    folder = await folder.getDirectoryHandle('fonts', { create: true })
    path += '/fonts'
  }
  if (folder.name !== family) {
    folder = await folder.getDirectoryHandle(family, { create: true })
    path += `/${family}`
  }
  // Files of an earlier build would stay in the list of sizes on the X4.
  const old: string[] = []
  for await (const name of folder.keys()) {
    if (name.startsWith(`${family}_`) && name.endsWith('.cpfont') && !files.some((f) => f.name === name)) old.push(name)
  }
  if (old.length && mayRemove(old.sort())) for (const name of old) await folder.removeEntry(name)
  for (const { name, blob } of files) {
    progress(name)
    const out = await (await folder.getFileHandle(name, { create: true })).createWritable()
    await out.write(blob)
    await out.close()
  }
  return path
}

export function download(name: string, blob: Blob): void {
  const url = URL.createObjectURL(blob)
  const link = Object.assign(document.createElement('a'), { href: url, download: name })
  link.click()
  setTimeout(() => URL.revokeObjectURL(url), 60_000)
}

/** The ZIP has the family folder in it. */
export function downloadZip(family: string, files: Made[]): void {
  const { before, end } = zipFrame(files.map(({ name, blob, crc }) => ({ name: `${family}/${name}`, size: blob.size, crc })))
  download(`${family}.zip`, new Blob([...files.flatMap(({ blob }, i) => [before[i], blob]), end], { type: 'application/zip' }))
}

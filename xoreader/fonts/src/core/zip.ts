// ZIP files without compression: the download of a family, and the sample
// book. Reading (also of compressed entries) finds the characters of a book.

const CRC_TABLE = Uint32Array.from({ length: 256 }, (_, n) => {
  for (let k = 0; k < 8; k++) n = n & 1 ? 0xedb88320 ^ (n >>> 1) : n >>> 1
  return n >>> 0
})

export function crc32(data: Uint8Array): number {
  let crc = 0xffffffff
  for (let i = 0; i < data.length; i++) crc = CRC_TABLE[(crc ^ data[i]) & 0xff] ^ (crc >>> 8)
  return (crc ^ 0xffffffff) >>> 0
}

export interface ZipEntry {
  name: string
  size: number
  crc: number
}

const utf8 = new TextEncoder()

/** A header of the ZIP format: numbers of 2 or 4 bytes, then text. */
function record(fields: [bytes: 2 | 4, value: number][], text: Uint8Array = new Uint8Array()): Uint8Array<ArrayBuffer> {
  const out = new Uint8Array(fields.reduce((n, [bytes]) => n + bytes, 0) + text.length)
  const d = new DataView(out.buffer)
  let at = 0
  for (const [bytes, value] of fields) {
    if (bytes === 2) d.setUint16(at, value, true)
    else d.setUint32(at, value, true)
    at += bytes
  }
  out.set(text, at)
  return out
}

/** The bytes before each entry's data, and the ones after the last. The data itself stays where it is. */
export function zipFrame(entries: ZipEntry[], date = new Date()): { before: Uint8Array<ArrayBuffer>[]; end: Uint8Array<ArrayBuffer> } {
  const time = (date.getHours() << 11) | (date.getMinutes() << 5) | (date.getSeconds() >> 1)
  const day = ((date.getFullYear() - 1980) << 9) | ((date.getMonth() + 1) << 5) | date.getDate()
  let at = 0
  const list: Uint8Array[] = []
  const before = entries.map(({ name, size, crc }) => {
    const text = utf8.encode(name)
    const common: [2 | 4, number][] = [[2, 0x0800], [2, 0], [2, time], [2, day], [4, crc], [4, size], [4, size], [2, text.length], [2, 0]]
    list.push(record([[4, 0x02014b50], [2, 20], [2, 20], ...common, [2, 0], [2, 0], [2, 0], [4, 0], [4, at]], text))
    const header = record([[4, 0x04034b50], [2, 20], ...common], text)
    at += header.length + size
    return header
  })
  const size = list.reduce((n, l) => n + l.length, 0)
  const end = new Uint8Array(size + 22)
  let to = 0
  for (const l of list) {
    end.set(l, to)
    to += l.length
  }
  end.set(record([[4, 0x06054b50], [2, 0], [2, 0], [2, entries.length], [2, entries.length], [4, size], [4, at], [2, 0]]), to)
  return { before, end }
}

export function zip(files: { name: string; data: Uint8Array }[]): Uint8Array<ArrayBuffer> {
  const { before, end } = zipFrame(files.map(({ name, data }) => ({ name, size: data.length, crc: crc32(data) })))
  const parts = [...files.flatMap(({ data }, i) => [before[i], data]), end]
  const out = new Uint8Array(parts.reduce((n, p) => n + p.length, 0))
  let at = 0
  for (const p of parts) {
    out.set(p, at)
    at += p.length
  }
  return out
}

/** The text of every entry whose name matches. */
export async function unzipText(file: Uint8Array, names: RegExp): Promise<string[]> {
  const d = new DataView(file.buffer, file.byteOffset, file.byteLength)
  let end = file.length - 22
  while (end >= 0 && d.getUint32(end, true) !== 0x06054b50) end--
  if (end < 0) throw new Error('Not an EPUB or ZIP file')
  const out: string[] = []
  let at = d.getUint32(end + 16, true)
  for (let i = 0, n = d.getUint16(end + 10, true); i < n; i++) {
    const nameLength = d.getUint16(at + 28, true)
    const name = new TextDecoder().decode(file.subarray(at + 46, at + 46 + nameLength))
    if (names.test(name)) {
      const local = d.getUint32(at + 42, true)
      const from = local + 30 + d.getUint16(local + 26, true) + d.getUint16(local + 28, true)
      const data = file.slice(from, from + d.getUint32(at + 20, true))
      const text = d.getUint16(at + 10, true) === 0 ? new Blob([data]).stream()
        : new Blob([data]).stream().pipeThrough(new DecompressionStream('deflate-raw'))
      out.push(await new Response(text).text())
    }
    at += 46 + nameLength + d.getUint16(at + 30, true) + d.getUint16(at + 32, true)
  }
  return out
}

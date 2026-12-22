import { createReadStream, existsSync, statSync } from 'node:fs'
import { join } from 'node:path'
import { type Connect, type Plugin, defineConfig } from 'vite'
import { SOURCES } from './src/core/families.ts'
import { ROOT, sourceFile } from './src/node/files.ts'

/** /sources/NAME: the source fonts (downloaded once). /engine/: the reader core for the preview. */
const files: Connect.NextHandleFunction = (request, response, next) => {
  const [, folder, name] = /^\/(sources|engine)\/([\w.-]+)$/.exec((request.url ?? '').split('?')[0]) ?? []
  if (!folder) return next()
  const send = (path: string) => {
    if (!existsSync(path)) {
      response.statusCode = 404
      return response.end()
    }
    response.setHeader('Content-Length', statSync(path).size)
    response.setHeader('Content-Type', path.endsWith('.mjs') ? 'text/javascript' : path.endsWith('.wasm') ? 'application/wasm' : 'font/ttf')
    createReadStream(path).pipe(response)
  }
  if (folder === 'engine') return send(join(ROOT, 'build/web', name))
  if (!SOURCES[name]) return next()
  sourceFile(name).then(send, (error: Error) => {
    response.statusCode = 502
    response.end(error.message)
  })
}

const localFiles: Plugin = {
  name: 'local-files',
  configureServer: (server) => void server.middlewares.use(files),
  configurePreviewServer: (server) => void server.middlewares.use(files),
}

export default defineConfig({
  plugins: [localFiles],
  worker: { format: 'es' },
  build: { target: 'es2024' },
  server: { host: 'localhost' },
})

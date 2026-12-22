#!/bin/sh
# Opens the font builder in the browser. The first start installs Vite and
# compiles the engine for the preview (Docker, about 10 s).
set -e
HERE="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
[ -d "$HERE/node_modules/vite" ] || (cd "$HERE" && npm ci)
"$HERE/../scripts/build-web.sh" || echo "The page works without the preview."
cd "$HERE" && exec npx vite --open "$@"

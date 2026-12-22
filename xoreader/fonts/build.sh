#!/bin/sh
# Builds the .cpfont fonts from the command line (Node 24 or newer, no packages).
# The first lines of src/cli.ts show the options.
set -e
exec node "$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)/src/cli.ts" "$@"

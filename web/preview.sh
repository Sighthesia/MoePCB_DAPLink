#!/bin/sh
set -eu
cd "$(dirname "$0")"
test -f dist/index.html || { echo 'Build first: npm ci && npm run build' >&2; exit 1; }
echo 'MoePCB: http://127.0.0.1:5178/  (Ctrl+C to stop)'
exec python3 -m http.server 5178 --bind 127.0.0.1 --directory dist

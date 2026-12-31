#!/usr/bin/env bash
# Stage built firmware + official presets + manifest.json for the `release` branch.
# Usage:
#   ./firmware/tools/publish_release.sh                 # stage only into /tmp/moepcb-release
#   ./firmware/tools/publish_release.sh --push          # stage and force-push orphan `release` branch
#   ./firmware/tools/publish_release.sh --out DIR --version v1.0.0
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT_DIR="/tmp/moepcb-release"
DO_PUSH=0
VERSION=""

while [ $# -gt 0 ]; do
  case "$1" in
    --out) OUT_DIR="$2"; shift 2 ;;
    --version) VERSION="$2"; shift 2 ;;
    --push) DO_PUSH=1; shift ;;
    *) echo "Unknown arg: $1" >&2; exit 2 ;;
  esac
done

mkdir -p "$OUT_DIR/firmware" "$OUT_DIR/presets"
rm -f "$OUT_DIR/firmware/"*.bin "$OUT_DIR/presets/"*.json "$OUT_DIR/manifest.json"

for name in cirno_app_vcp.bin cirno_factory_vcp.bin reimu_app_vcp.bin reimu_factory_vcp.bin; do
  src="$REPO_ROOT/firmware/build/$name"
  if [ -f "$src" ]; then
    cp "$src" "$OUT_DIR/firmware/"
  else
    echo "WARN: missing $src (skipped)" >&2
  fi
done

cp "$REPO_ROOT"/presets/*.json "$OUT_DIR/presets/"

args=(
  --build-dir "$OUT_DIR/firmware"
  --presets-dir "$OUT_DIR/presets"
  -o "$OUT_DIR/manifest.json"
)
if [ -n "$VERSION" ]; then
  args+=(--version "$VERSION")
fi
python3 "$REPO_ROOT/firmware/tools/gen_release_manifest.py" "${args[@]}"

if [ "$DO_PUSH" -eq 1 ]; then
  REMOTE_URL="$(git -C "$REPO_ROOT" remote get-url origin)"
  (
    cd "$OUT_DIR"
    rm -rf .git
    git init -b release
    git add -A
    git commit -m "chore(release): publish OTA firmware and presets"
    git remote add origin "$REMOTE_URL"
    git push --force origin release
  )
fi

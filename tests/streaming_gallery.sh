#!/usr/bin/env bash
set -euo pipefail

FURY="${FURY_BIN:-$1}"
ARTIFACTS=$2
RHI=${3:-metal}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
FIXTURE_DIR="$ROOT/tests/lua/_fixtures/streaming_gallery"
mkdir -p "$ARTIFACTS"
ARTIFACTS=$(cd "$ARTIFACTS" && pwd)
RUNTIME_DDC="$ARTIFACTS/ddc"
RUNTIME_CLOD="$ARTIFACTS/clod"
mkdir -p "$RUNTIME_DDC" "$RUNTIME_CLOD"
cp -R "$FIXTURE_DIR/ddc/" "$RUNTIME_DDC/"
cp -R "$FIXTURE_DIR/clod/" "$RUNTIME_CLOD/"

if ! (cd "$ROOT/examples" && FURY_DDC="$RUNTIME_DDC" FURY_CLOD_ROOT="$RUNTIME_CLOD" \
    "$FURY" ../tests/lua/scenes/streaming_gallery.lua \
    --rhi="$RHI" --screenshot "$ARTIFACTS/streaming-gallery.png" --screenshot-frame 40) \
    >"$ARTIFACTS/gallery.log" 2>&1; then
    cat "$ARTIFACTS/gallery.log" >&2
    exit 1
fi
grep -q "GALLERY_CHECKPOINT capture" "$ARTIFACTS/gallery.log"
if grep -q "streaming_gallery FAIL" "$ARTIFACTS/gallery.log"; then
    cat "$ARTIFACTS/gallery.log" >&2
    exit 1
fi
test -s "$ARTIFACTS/streaming-gallery.png"

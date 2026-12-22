#!/usr/bin/env bash
set -euo pipefail

FURY="${FURY_BIN:-$1}"
FURYCLI="${FURY_CLI_BIN:-$2}"
ARTIFACTS=$3
RHI=${4:-metal}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
mkdir -p "$ARTIFACTS"
ARTIFACTS=$(cd "$ARTIFACTS" && pwd)
PAK="$ARTIFACTS/streaming_gallery.pak"

if ! (cd "$ROOT/examples/Projects/feature" && FURY_DDC="$ROOT/examples/DDC" "$FURYCLI" package streaming_gallery.bin \
    --texture-target legacy --ddc ../../DDC --output "$PAK") >"$ARTIFACTS/package.log" 2>&1; then
    cat "$ARTIFACTS/package.log" >&2
    exit 1
fi
python3 -I -c 'import json,sys; d=json.load(open(sys.argv[1])); count=len(d.get("stream_meshes",[])); print(f"stream_meshes={count}"); sys.exit(0 if count == 4 else 1)' \
    "$ROOT/examples/Projects/feature/streaming_gallery.cookmanifest.json"
# Boot with an empty DDC so the packaged MSTR payloads must come from the
# pak, not the host cache.
EMPTY_DDC="$ARTIFACTS/empty-ddc"
mkdir -p "$EMPTY_DDC"
if ! (cd "$ROOT/examples" && FURY_DDC="$EMPTY_DDC" "$FURY" ../tests/lua/scenes/streaming_gallery.lua "$PAK" \
    --rhi="$RHI" --log-level INFO --screenshot "$ARTIFACTS/gallery.png" --screenshot-frame 40) \
    >"$ARTIFACTS/gallery.log" 2>&1; then
    cat "$ARTIFACTS/gallery.log" >&2
    exit 1
fi
grep -q "GALLERY_CHECKPOINT capture" "$ARTIFACTS/gallery.log"
if grep -q "streaming_gallery FAIL" "$ARTIFACTS/gallery.log"; then
    cat "$ARTIFACTS/gallery.log" >&2
    exit 1
fi
printf 'streaming_pak PASS: 4 MSTR payloads, gallery tour completed\n'

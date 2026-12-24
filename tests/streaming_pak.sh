#!/usr/bin/env bash
set -euo pipefail

FURY="${FURY_BIN:-$1}"
FURYCLI="${FURY_CLI_BIN:-$2}"
ARTIFACTS=$3
RHI=${4:-metal}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
FIXTURE_DIR="$ROOT/tests/lua/_fixtures/streaming_gallery"
mkdir -p "$ARTIFACTS"
ARTIFACTS=$(cd "$ARTIFACTS" && pwd)
PAK="$ARTIFACTS/streaming_gallery.pak"
MANIFEST="$ARTIFACTS/streaming_gallery.cookmanifest.json"

# Seed an artifact-local cook DDC so MSTR/CLOD lookups succeed without
# writing cooked caches or cookmanifests into the repository.
COOK_DDC="$ARTIFACTS/cook-ddc"
COOK_CLOD="$ARTIFACTS/cook-clod"
mkdir -p "$COOK_DDC" "$COOK_CLOD"
cp -R "$FIXTURE_DIR/ddc/" "$COOK_DDC/"
cp -R "$FIXTURE_DIR/clod/" "$COOK_CLOD/"

if ! (cd "$FIXTURE_DIR" && FURY_DDC="$COOK_DDC" FURY_CLOD_ROOT="$COOK_CLOD" "$FURYCLI" package streaming_gallery.bin \
    --texture-target legacy --ddc "$COOK_DDC" --manifest "$MANIFEST" --output "$PAK") >"$ARTIFACTS/package.log" 2>&1; then
    cat "$ARTIFACTS/package.log" >&2
    exit 1
fi
python3 -I -c 'import json,sys; d=json.load(open(sys.argv[1])); count=len(d.get("stream_meshes",[])); print(f"stream_meshes={count}"); sys.exit(0 if count == 4 else 1)' \
    "$MANIFEST"
# Boot with an empty DDC and CLOD root so MSTR and CLOD payloads must come
# from the pak, not the host cache.
EMPTY_DDC="$ARTIFACTS/empty-ddc"
EMPTY_CLOD="$ARTIFACTS/empty-clod"
mkdir -p "$EMPTY_DDC" "$EMPTY_CLOD"
if ! (cd "$ROOT/examples" && FURY_DDC="$EMPTY_DDC" FURY_CLOD_ROOT="$EMPTY_CLOD" "$FURY" ../tests/lua/scenes/streaming_gallery.lua "$PAK" \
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
test -s "$ARTIFACTS/gallery.png"
printf 'streaming_pak PASS: 4 MSTR payloads, gallery tour completed\n'

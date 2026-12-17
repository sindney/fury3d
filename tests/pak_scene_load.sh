#!/usr/bin/env bash
set -euo pipefail

ARTIFACTS=$1
RHI=$2
SCENE=Projects/ocean/ocean_island.bin
SCRIPT_DIR=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$ARTIFACTS"
ARTIFACTS=$(cd "$ARTIFACTS" && pwd)

"$FURY_CLI_BIN" package "$SCENE" --rhi "$RHI" --texture-target legacy \
    --output "$ARTIFACTS/ocean_island.pak" --manifest "$ARTIFACTS/ocean_island.cookmanifest.json"

cd "$ARTIFACTS"
"$FURY_BIN" exec ocean_island.pak "$SCRIPT_DIR/lua/pak_scene_load.lua" \
    11 267 Engine/Trees/PalmTree2/Palm1.tga '' check_config

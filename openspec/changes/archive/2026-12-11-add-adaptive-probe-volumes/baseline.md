# Baseline validation

Date: 2026-12-04
Commit: 1842da1

## Builds

- `cmake --build build -j12`: passed.
- `cmake --build build-asan -j12`: passed. ASAN outputs use `/tmp/fury-asan-bin`.

## Native tests

- `cd build && ctest --output-on-failure`: 22/22 passed. Vulkan indirect smoke tests skipped with their documented exit code 77 on MoltenVK.
- `cd build-asan && ctest --output-on-failure`: 22/22 passed with no ASAN reports.
- `cd examples && /tmp/fury-asan-bin/fury exec Projects/ocean/ocean_island.bin ../tests/lua/scene_smoke_iterate.lua`: passed with no ASAN reports.

## Manifest lanes

- `python3 -I tests/run.py run --lane headless --artifacts /tmp/fury-baseline-headless`: 37 passed, 1 skipped, 1 failed.
- `python3 -I tests/run.py run --tag streaming --artifacts /tmp/fury-baseline-streaming`: 7/7 passed.
- `python3 -I tests/run.py run --tag visibility --artifacts /tmp/fury-baseline-visibility`: 2/2 passed.

## Pre-existing results

- `pak_scene_load_pak` failed because `tests/manifest.json` expects 10 textures while the local `examples/Projects/ocean/ocean_island.pak` contains 11. Running `cd examples && ./fury exec Projects/ocean/ocean_island.pak ../tests/lua/pak_scene_load.lua 11` passed. The pak and manifest were left unchanged.
- `ui_saved_scene_verify` skipped because the headless-only artifact directory did not contain the editor UI lane's `saved_scene.json` prerequisite.

Build and test logs are under `/tmp/fury-baseline-*`; build logs are `/tmp/fury-baseline-build-normal.log` and `/tmp/fury-baseline-build-asan.log`.

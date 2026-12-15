# Verification: add-persistent-cvars-stat-dump

Date: 2026-12-14
Host: macOS arm64, OpenGL 4.1

## Native and headless suites

- `ctest --test-dir build --output-on-failure`: 32 passed, 2 skipped, 0 failed (34 total). The two Vulkan indirect tests skipped on this host.
- `python3 tests/run.py run --lane headless --artifacts /tmp/fury-change-headless`: 44 passed, 1 skipped, 0 failed (45 total). `ui_saved_scene_verify` skipped because its UI-produced scene precondition was absent.
- Full editor UI automation: 15/15 passed, including `profiler_tabs`, stat-panel creation, fixed positions, stacking/repacking, viewport anchoring, and the two-tab Profiler.
- `console_live_render.lua`: passed with `--render-thread=0` and `--render-thread=1`.
- `profiler_tabs` with render threading enabled: passed.
- `console_diagnostics_smoke`: stat discovery/headless errors and byte-identical memory, streaming, and pak dumps passed.
- `game_ui_rhi_settings`: legacy IslandGame RHI import wrote `r.rhi` to shared JSON, removed new RHI state from the private cfg, and preserved unrelated options.
- `docs/CONSOLE_API.md`: generated twice with byte-identical output.
- `git diff --check` and `tests/check_engine_ascii.py`: passed.

## Startup and persistence

The manifest cases `console_settings_headless`, `console_settings_json`, `console_settings_lua`, `console_settings_environment`, and `console_settings_cli` all passed. They cover offline isolation, JSON, Lua-over-JSON, environment-over-Lua, and CLI-over-environment precedence, startup-read-only rejection, and deferred scene-backed values.

A separate two-launch check used `/tmp/fury-console-persist.json`:

1. The first launch changed `r.csm.split` to 3 and `r.streaming.poolMiB` to 384 and saved.
2. The second launch restored both values plus `r.renderthread=0` and `r.rhi=opengl`.

Both phases passed. No developer settings file was used.

## Pak and visual checks

`furye-cli package Projects/feature/feature.bin --compression none --output /tmp/fury-feature-diagnostics.pak` produced a temporary pak with 2598 entries. `dump pak` reported one mount, the expected boot entry, and 23.77 MiB uncompressed content. `stat pak` displayed the same aggregate metrics.

Reviewed screenshots:

- `/tmp/fury-pak-stat.png`: fixed translucent pak panel and aggregate rows.
- `/tmp/fury-game-stats-3.png`: game-screen rendering/streaming panels, stacking, KiB/MiB and ms values.
- `/tmp/fury-editor-stats-visual-3/captures/profiler_tabs_0000.png`: editor Viewport panels, nonzero rendering metrics, and the two-tab Profiler.

The UI assertions also verified that closing a middle panel repacks later panels upward. The game console and editor Console both showed ordinary engine logs and single interactive command responses.

## ASAN

The delegated ASAN headless lane completed with 44 passed, 1 skipped, 0 failed before the local final changes. After the final bootstrap/precedence changes, a fresh ASAN build completed with:

- `ctest --test-dir build-asan --output-on-failure`: 32 passed, 2 skipped, 0 failed (34 total).
- `python3 tests/run.py run --filter console_ --fury /tmp/fury-asan-bin/fury`: 11 passed, 0 failed, including JSON/Lua/environment/CLI startup and streaming-pool precedence, dump determinism, and offline isolation.

A final normal rebuild then repeated 32 native passes plus 2 skips and all 15 editor UI tests. Normal `examples/fury`, `examples/furye`, and `examples/furye-ui-tests` binaries were restored.

## Not verified here

- Native Windows behavior and rendering.
- Backend-neutral GPU frame time: intentionally shown as `N/A`.
- Exact indirect primitive totals when GPU-generated command metadata is unavailable: intentionally marked partial.
- Process RSS or complete backend allocator totals: the memory panel reports only its labelled scopes.

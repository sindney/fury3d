## 1. Console registry and settings core

- [x] 1.1 Extend `ConsoleSetBy` with `Settings` and Lua-startup sources, update source names/priority formatting, and add native ordering/rejection tests.
- [x] 1.2 Add the startup-read-only variable registration type and console-owned startup window, preserving absolute read-only behavior and exposing the flags in help/docs.
- [x] 1.3 Implement longest-prefix multi-word command dispatch, help lookup, fuzzy acceptance, listing, and native coverage for `stat streaming`/`dump memory` style names.
- [x] 1.4 Implement `ConsoleSettings` with RapidJSON version 1 load/write, canonical names/string values, direct loose-file I/O, `FURY_CONSOLE_CONFIG`/`off`, unknown-entry preservation, and `/examples/Saved/` ignore rules.
- [x] 1.5 Add interactive-only override capture, coalesced dirty saves, frame/shutdown flush entry points, atomic temp+rename writes, and save-failure handling.
- [x] 1.6 Register `console.save`, `console.reload`, `console.reset <name>`, and `console.setstartup <name> <value>`; add Lua `Console.SetStartup` with next-run-only startup-read-only semantics.
- [x] 1.7 Add native settings tests for round trips, malformed/versioned input, invalid values, unknown entries, reset/reload, atomic failure, code-write exclusion, and temporary-path isolation.

## 2. Startup options and engine integration

- [x] 2.1 Register `r.rhi` and `r.renderThread` as startup-read-only CVars with platform/backend validation and generated-doc metadata.
- [x] 2.2 Route existing CLI, environment, Lua `Engine.run`, JSON, and editor-ini fallback resolution through those CVars while preserving CLI spellings, source precedence, fallback, and headless forced modes.
- [x] 2.3 Load settings during `Engine::Initialize` before Lua/RHI/render-thread decisions, retry unavailable scene-backed entries once after `on_init`, close the startup window, and flush saves at frame end/shutdown.
- [x] 2.4 Migrate IslandGame's RHI option to `Console.SetStartup`, add the one-time legacy cfg RHI import, and leave unrelated cfg options unchanged.
- [x] 2.5 Add startup integration tests proving JSON/Lua/environment/CLI precedence, runtime rejection, deferred scene-backed application, no autosave from CLI/headless paths, and no user-settings writes in automation.

## 3. Core log fan-out and console output

- [x] 3.1 Replace the single optional log sink with named add/remove subscribers, snapshot and invoke them outside the log mutex, and document the no-recursive-logging contract.
- [x] 3.2 Register independent game/editor 4096-entry log rings immediately after logger initialization, including dropped-output indication and clean shutdown removal.
- [x] 3.3 Route interactive game/editor command submissions and results through the core logger exactly once, and route `Editor.Log` through the same fan-out.
- [x] 3.4 Add tests for ordinary logs reaching both consoles, pre-ImGui/`on_init` capture, dropped-line reporting, thread-safe fan-out, and nonduplicated command responses.

## 4. Shared diagnostics framework and render instrumentation

- [x] 4.1 Add the runtime diagnostics registry with typed metric rows, fixed panel descriptors, activation-order toggles, headless errors, and shared KiB/MiB and ms/s formatters with unit tests.
- [x] 4.2 Implement the common translucent fixed-size ImGui panel renderer, vertical stacking/repacking, no-input/no-saved-settings flags, and game/editor viewport-origin hosts.
- [x] 4.3 Publish game FPS/frame duration, completed render-thread CPU duration, executed pass count, and thread mode through atomics or `FrameResult` without render-thread waits.
- [x] 4.4 Centralize draw-call and primitive accounting at the RHI submission boundary, cover indexed/instanced/indirect paths, and represent unknown indirect primitive totals explicitly.
- [x] 4.5 Wire the single diagnostics draw call after editor/post-render UI and before the game console, suppressing overlays when the editor Viewport is hidden without clearing toggles.

## 5. Live stat providers

- [x] 5.1 Implement `stat rendering` with FPS, game/render timing, draw/primitive/pass counts, mesh/skinned/light counts, thread state, and `N/A` GPU timing where unsupported.
- [x] 5.2 Implement `stat streaming` from game-thread runtime/pool/counter snapshots with correct shared-pool aggregation and no asset rows.
- [x] 5.3 Add a locked `AssetBackend` mounted-pak snapshot and implement `stat pak` aggregate mount/entry/byte/boot metrics.
- [x] 5.4 Add scene component counting and implement `stat engine` fixed-row node/component/resource-type counts on the game thread.
- [x] 5.5 Add publication-safe 64-bit `BufferManager` byte accounting and implement explicitly scoped `stat memory` texture/streaming/loader/resource metrics.

## 6. Deterministic dump commands

- [x] 6.1 Move the editor streaming residency collector into shared diagnostics and implement sorted `dump streaming` pool plus per-asset residency/byte/error output through `FURYI`/`FURYE`.
- [x] 6.2 Implement `dump memory` collectors for textures, static/skeletal meshes, materials, animations, particles, terrain/heightmaps, ocean assets, and probe volumes with deduplication, fixed type order, and scoped sizes.
- [x] 6.3 Implement `dump pak` with one stable row per mount containing path, boot entry, entry count, and uncompressed bytes.
- [x] 6.4 Register all dump commands in the `dump` group, return concise completion summaries, and add unchanged-state determinism, empty-scene, duplicate-reference, and headless log tests.

## 7. Editor replacement and user workflow

- [x] 7.1 Remove the Profiler Streaming tab and its asset-table code while preserving Perf and GBuffer behavior, tab order, row copying, and shadow previews.
- [x] 7.2 Update UI-test-host settings redirection and editor automation for the two-tab Profiler, stat toggles/stack positions, viewport anchoring, log output, and dump visibility.
- [x] 7.3 Verify IslandGame options still apply unrelated settings live, RHI remains next-run-only, and legacy RHI migration preserves the rest of the cfg file.

## 8. Documentation and generated artifacts

- [x] 8.1 Document JSON schema/path/precedence/startup-read-only behavior, `FURY_CONSOLE_CONFIG`, autosave/reset/reload/setstartup, and Lua usage in `docs/CLI.md` and `docs/LUA.md`.
- [x] 8.2 Replace Streaming-tab guidance in `docs/ASSET_STREAMING.md` with `stat streaming`/`dump streaming`, document all stat/dump metric scopes and limitations, and update `tests/README.md`.
- [x] 8.3 Regenerate `docs/CONSOLE_API.md` twice through the existing headless flow and verify byte-identical output containing all settings, startup, stat, and dump entries.

## 9. Verification

- [x] 9.1 Build normal and ASAN configurations, run native console/settings/diagnostics tests and the Lua manifest, and fix regressions with exact failure output recorded.
- [x] 9.2 Run ASAN-first streaming/dump/log stress coverage plus render-thread on/off A/B checks for stat rendering and CVar safe-point behavior.
- [x] 9.3 Run pak-mounted and IslandGame startup checks, including JSON persistence across two launches and legacy RHI migration.
- [x] 9.4 Delegate screenshot/UI verification of game and editor stat panels, console log routing, and the two-tab Profiler; inspect fixed layout, translucency, stacking, units, and input routing.
- [x] 9.5 Record verification evidence and any remaining platform-only checks in the change notes without claiming unrun visual or Windows validation.

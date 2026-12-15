## Why

The new native console makes live tuning possible, but useful CVar changes disappear on restart and still cannot reliably act as startup configuration. Performance investigation is also split between a bespoke editor-only Streaming tab and ad hoc log output, while the game console cannot show the engine log stream needed to diagnose commands and runtime systems in one place.

## What Changes

- Add a human-editable, JSON-backed CVar settings store loaded early enough to configure Lua, RHI, and render-thread startup. Define deterministic precedence among compiled defaults, settings, Lua startup options, environment, command line, code, and interactive console writes. The console settings layer owns startup/deferred application; individual systems do not gain settings-file logic.
- Persist successful interactive edits to ordinary runtime CVars automatically and provide console operations to save, reload, and reset persisted overrides without rebuilding the engine. Keep programmatic/runtime overrides distinct from user persistence.
- Add a startup-read-only CVar registration type accepting JSON, Lua startup options, environment, and command-line writes but rejecting runtime code/console changes. Expose `r.rhi` and `r.renderThread` through it while retaining their hardcoded CLI options and generated documentation entries.
- Move IslandGame's RHI startup persistence from its private config handling to the shared CVar settings store; unrelated game-specific options remain on their existing persistence path in this change.
- Add a shared `stat` command/panel framework with session-only toggle semantics. Initial panels: `stat streaming`, `stat rendering`, `stat pak`, `stat engine`, and `stat memory`.
- Draw stat panels as fixed-size, translucent metric tables anchored to the game viewport's top-left, or the editor Viewport's content top-left. Multiple panels stack vertically in activation order and close when their command is repeated.
- Add deterministic, one-shot `dump memory`, `dump streaming`, and `dump pak` commands. Dumps write snapshots through the existing logging system; asset detail listings belong to dumps, not live stat panels.
- Route ordinary engine log output into the game console's bounded output region as well as its existing destinations, so command responses, dumps, warnings, and errors use the same logging path as the editor Console.
- Register stat, dump, and settings operations in the existing console registry so fuzzy completion, help, listing, Lua dispatch, and generated `docs/CONSOLE_API.md` cover them.
- Remove the editor Profiler's Streaming tab and its duplicated asset table; retain Perf and GBuffer. Streaming controls remain CVars, live metrics move to `stat streaming`, and detailed residency listings move to `dump streaming`.
- Add native, Lua, UI-automation, persistence, formatting, and render-thread coverage plus user-facing documentation.

## Capabilities

### New Capabilities

- `console-settings`: Versioned JSON persistence, generic early loading and startup precedence, startup-read-only variables, console-owned deferred application, atomic saves, reset/reload behavior, and test isolation for console variables.
- `runtime-diagnostics`: Shared stat-panel lifecycle and layout, live rendering/streaming/pak/engine/memory metrics, log-based snapshot dumps, unit formatting, and metric-provider ownership across game and render threads.

### Modified Capabilities

- `runtime-console`: Add multi-word stat/dump commands and the startup-read-only variable contract to the common registry and documentation flow, and route native command responses and ordinary engine logs through the game console output.
- `editor-shell`: Replace the Profiler's Streaming tab with the shared runtime diagnostics commands, leaving Perf and GBuffer as the two Profiler tabs.
- `rhi-selection`: Add the startup-read-only `r.rhi` CVar and JSON settings source to the existing CLI/environment/Lua resolution chain; migrate IslandGame's RHI persistence.
- `render-thread`: Add the startup-read-only `r.renderThread` CVar and JSON settings source without changing runtime thread ownership or the single-threaded fallback.
- `game-ui-demo`: Persist the island options menu's RHI choice through shared CVar settings instead of its private key=value entry; other options retain their current behavior.

## Impact

- **Console/configuration:** `ConsoleManager`, `Console`, `ConsoleFeatures`, Lua bindings, CLI/startup code, RHI/render-thread option resolution, IslandGame RHI persistence, generated console documentation, and native console tests.
- **Diagnostics/UI:** new shared diagnostics registry and ImGui overlay rendering in `Gui`/editor viewport code; existing render, streaming, pak, scene, resource, and memory metric providers.
- **Logging:** the core log sink/fan-out and the bounded game console output buffer, without introducing a second logging API for command implementations.
- **Editor:** Profiler construction, related UI automation, `docs/CLI.md`, `docs/LUA.md`, and `docs/ASSET_STREAMING.md`.
- **Data/runtime:** a per-project JSON settings file, stable across working-directory changes; no scene serialization or pak format changes and no new third-party dependency is expected.

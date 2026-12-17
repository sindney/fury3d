## Why

Engine-wide settings (HDR, CSM, clustered lighting, cluster LOD, visibility buffer, RHI backend, render thread, Tracy, streaming) currently live in three stores that can disagree: the scene's `renderSettings` block, a global `Saved/Config/Console.json`, and editor keys in `imgui.ini`. A value typed in the console is re-applied over the scene on every launch, and the editor's GPU rows write the store that loses to Console.json. A scene should carry the settings it was authored with, and the defaults it overrides should be visible, editable files, so a scene opens and runs the same in the editor, in a packaged game, and on another machine.

## What Changes

- **BREAKING**: Console variables resolve from config layers, lowest priority first: hardcoded defaults, `Resource/Config/BaseEngine.json` (generated), `Config/DefaultEngine.json`, per-launch default overrides, scene config, editor layers (editor only), environment, command line, live writes.
- **BREAKING**: The generated base files take their variable lists from a JSON group mapping, `Resource/Config/layers.json`. Which names the editor layers override is decided by the JSON files, not by a list in code.
- **BREAKING**: A scene's config is a sibling file `<scene file name>.config.json` next to the scene. Any registered variable may appear in it; a scene normally has none. The scene document carries no console variable values.
- **BREAKING**: The scene `renderSettings` block keeps only scene data: pipeline path, wind parameters, and the ordered postprocess chain with per-effect overrides. Its engine-wide fields are removed, the scene format version is bumped, and no legacy reader is kept.
- **BREAKING**: The global CVar store is deleted: `ConsoleSettings`, `Saved/Config/Console.json`, `FURY_CONSOLE_CONFIG`, the `console.save` / `console.reload` / `console.reset` / `console.setstartup` commands, and Lua `Console.GetStartup`.
- Console typing and code writes change the running session only and never write a file. Only the Settings window, the Lua scene config API, and direct edits of a config file write persisted values.
- Loading a scene rebuilds the layers below the scene from their files and then applies the scene's config, so any sequence of scene opens yields the same values.
- A bad config entry (unknown name or invalid value) warns, is not applied, and is preserved on save.
- Startup-read-only settings (`r.rhi`, `r.renderThread`) follow the layers. A Lua game applies its boot scene's startup values with `Scene.ReadConfig` and `Console.SetStartup` before `Engine.run`; the editor reads a scene passed on its command line. `Engine.run` `rhi` and `render_thread` stay as per-launch default overrides.
- New `r.tracy` CVar replaces the imgui.ini Tracy key.
- The Settings window becomes one window with a tree sidebar: **Project** with **Render** and **Engine**, and **Editor** with **Misc**. The viewport debug menu owns the reference grid, the Console owns the log filter, and `dump cluster` reports cluster stats. In the editor the editor layers win over the scene for the names they contain.
- When a scene's startup-read-only values differ from the running editor, a popup names them and offers restart-in-place or ignore, and those rows are disabled with a tooltip until the editor restarts.
- A game can save settings to the sibling config file with `Scene.SaveConfig()`, without rewriting the scene document or a pak. The island game's engine-wide rows use it.
- All scenes in this repository are converted once with a throwaway converter; the converter and the old field code are deleted in the same change.
- Tests, specs and generated docs are updated with the change.

## Capabilities

### New Capabilities
- `config-layers`: The layered defaults: base and default files, the JSON group mapping that feeds the generator, the priority order, the rebuild on scene load, per-launch default overrides, and the data-driven scope of the editor layers.
- `scene-config`: The scene's sibling config file: schema and validation, live-only console writes, saving, the Lua config API, startup-read-only handling, and the editor's restart gating.

### Modified Capabilities
- `console-settings`: The capability is removed; the global JSON store, its startup pipeline, next-run persistence, autosave, and the save/reload/reset commands no longer exist.
- `project-render-settings`: Engine-wide fields leave the scene render settings block; the Project categories edit the scene config for them and keep editing the block only for chain, pipeline path and wind.
- `rhi-selection`: The resolution chain becomes the config layers; the editor RHI option is scene-owned and restart-gated; the island game saves its choice beside the scene.
- `runtime-console`: Console writes are live-only; set sources become the layer sources; `Console.SetStartup` sets the live startup value instead of persisting a next-run override.
- `scene-round-trip`: Scenes round-trip their config; the render settings block round-trips only its remaining fields.
- `archive-serialization`: The scene format version increases and the configuration moves to the sibling file.
- `tracy-profiling`: Runtime control moves from an imgui.ini editor key to the `r.tracy` CVar.
- `editor-shell`: The Settings window becomes a tree sidebar with Project and Editor roots; engine-wide rows are scene-owned; the restart popup and disabled-row behaviour are added; the imgui.ini keys for render thread, RHI and Tracy are removed.
- `game-ui-demo`: The island options menu's engine-wide rows and RHI choice persist to the scene's sibling config file.

## Impact

- **Scene format**: `Scene::Serialize`, `RenderSettings`, scene format version; every checked-in scene `.bin` under `examples/Projects` and `examples/Resource` is rewritten once to drop the engine-wide fields, and a sibling `.config.json` is added next to each scene that had them.
- **Console**: `ConsoleManager` (layer sources, rebuild, `Console.SetStartup` meaning), `ConsoleFeatures` (pipeline-optional setters, `r.tracy`), `ConsoleSettings` and its tests are deleted, `Console::Execute` no longer captures edits.
- **Config files**: new `Resource/Config/BaseEngine.json`, `BaseEditor.json`, `layers.json` (generated and checked in) and optional `Config/DefaultEngine.json`, `Config/DefaultEditor.json`.
- **Engine and launchers**: `Engine::Initialize` / `Engine::Run` startup ordering, `RenderThread::ResolveEnabled`, `RHI::ResolveBackend`, `examples/main.cpp`, `Cli.cpp`.
- **Editor**: `EditorWindows.cpp` settings window, `Editor.cpp` imgui.ini handler, restart-in-place, `Editor.lua`.
- **Lua**: `RenderSettings` loses engine-wide accessors, `Scene` gains config accessors, `Scene.ReadConfig` and `Scene.SaveConfig`, `Console.GetStartup` is removed and `Console.SetStartup` changes meaning; about 120 call sites across 31 scripts and tests in `examples/` and `tests/` move to the new API.
- **Tests**: `tests/native/ConsoleSettingsTests.cpp`, the `console_settings_*` cases, scene round-trip tests, editor UI automation, new layer and sibling-config tests.
- **Docs**: `docs/CONSOLE_API.md` (regenerated), `docs/LUA.md`, `docs/CLI.md`.

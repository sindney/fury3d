## Context

Engine-wide settings are stored in three places today:

- The scene's `renderSettings` block: pipeline path, HDR, CSM enable and tuning, clustered lighting, cluster LOD, visibility buffer, vegetation pre-z, wind, postprocess chain.
- `Saved/Config/Console.json` through `ConsoleSettings`: every CVar override, including `r.csm*`, `r.clusterLod*`, `r.rhi`, `r.renderThread`. Values typed in the console are captured here and re-applied over the scene on the next launch.
- `imgui.ini` `[FuryEditor][Editor]`: editor UI state plus `RenderThread=`, `RHI=`, `Tracy=`.

The stores disagree. `r.rhi` and `r.renderThread` resolve as CLI > env > `Engine.run` option > Console.json > imgui.ini > default, so the editor's GPU rows can be silently overridden by Console.json. A CSM Split Blend changed in the Settings panel is saved with the scene and then reset by Console.json at the next launch.

Decisions taken by the user:

- Config is layered like Unreal's `Base*` / `Default*` files, then the scene. The layered files are the restore step when a scene is opened.
- Any registered variable can appear in a scene config; an entry overrides the defaults for that scene.
- A scene's config is a sibling `<scene file name>.config.json` next to the scene; the scene document carries no console variable values.
- There is no global config file. Console typing and code writes are live-only.
- One Settings window with a tree sidebar: Project and Editor roots.
- Editor layers override the scene in the editor. Which names they apply to is decided by the JSON files, not by a list in code.
- For Lua games the script applies the boot scene's startup values itself before `Engine.run`. The editor starts without a scene on defaults and reports mismatches on scene open.
- All scenes in this repository are converted once; the converter and legacy field code are deleted in the same change.

## Goals / Non-Goals

**Goals:**
- One persisted home per setting: the config layers and scene config for console variables, `imgui.ini` for editor settings, the scene document for scene data.
- Opening a scene yields the same values for any sequence of scenes, because the restore rebuilds from files.
- The island game can save its settings to a loose JSON without rewriting the scene or a pak.
- Editor settings and project settings are visibly separate and never change what the scene does in the game, unless the user puts a name in an editor layer file.

**Non-Goals:**
- Moving per-object or per-effect data into CVars: postprocess chain entries, per-effect uniform overrides, pipeline path, wind parameters, physics gravity.
- A compatibility reader for scenes that still carry engine-wide fields in `renderSettings`.
- Runtime switching of `r.rhi` or `r.renderThread`.
- Undo/redo for settings edits.

## Decisions

### D1. Layers

Ascending priority:

| # | Layer | Source | Where |
|---|---|---|---|
| 1 | hardcoded defaults | constructor | registry |
| 2 | engine base | base | `Resource/Config/BaseEngine.json` (generated) |
| 3 | engine project defaults | default | `Config/DefaultEngine.json` |
| 4 | per-launch default overrides | Lua startup | `Engine.run` options, C++ API |
| 5 | scene config | scene | `<scene file name>.config.json` |
| 6 | editor layers (editor only) | editor | `Resource/Config/BaseEditor.json` (generated), `Config/DefaultEditor.json`, editor values in `imgui.ini` |
| 7 | environment, command line | environment, command line | process |
| 8 | live writes | code, console | session |

`ConsoleSetBy::Settings` disappears with `ConsoleSettings`. `Base`, `Default`, `Scene` and `Editor` are added. The three editor layers share the `editor` source and apply in file order.

The base files are generated from the registry, like `docs/CONSOLE_API.md`, so they cannot drift from the hardcoded defaults. `Default*` files are hand-edited and optional. A missing file leaves its layer empty.

### D2. The layer mapping lives in JSON

`Resource/Config/layers.json` maps registry groups to layers:

```json
{ "version": 1, "engine": ["render", "shadow", "streaming", "gi"], "editor": ["debug", "log"] }
```

The generator reads it and writes the variables of those groups into the matching base file. At runtime the editor layers apply to the names they contain, so a name added to `DefaultEditor.json` becomes an editor override without any code change. No C++ code holds a list of editor-owned or project-owned names.

Rejected alternative: a C++ list of editor-owned names. The user ruled it out as fragile.

### D3. Scene config: a sibling file

A scene's config lives in `<scene file name>.config.json` next to the scene, for example `ocean_island.config.json`:

```json
{ "version": 1, "variables": { "r.hdr": "1", "r.csm.mapSize": "2048" } }
```

- The scene document carries no console variable values.
- Reads try the loose file first and the asset backend second, so a copy inside a pak is found and a game can save a loose override beside the pak.
- The editor's scene save and Lua `Scene.SaveConfig()` both write the sibling file, creating it when needed. Saving the config never rewrites the scene document on its own. This is how a game saves settings without touching `scene.bin` or a pak.
- A name that is not a registered variable, or a value that fails validation, produces a warning naming the entry; the entry is kept in the scene's map unchanged so a save preserves it, and it is not applied. A scene with no config file loads with every variable at its defaults.

Rejected alternative: an embedded `config` block beside the sibling. The user chose a single source: no precedence rule, no stale copy, and a settings change is a small JSON diff instead of a scene binary rewrite.

### D4. Restore on scene load

After a scene finishes loading, the engine rebuilds: every variable is reset to its hardcoded default, then layers 2, 3 and 4 are re-applied, then the scene's config with the scene source. In the editor, layer 6 is applied last. Environment and command-line values outrank the scene, so a scene entry for such a name is skipped with a warning.

Because the rebuild starts from files, opening scenes in any order gives the same result, and a live console edit made while one scene was open cannot leak into the next.

### D5. Stored config and live state are two layers

`Scene` owns a `name -> value` map that is serialized verbatim to the sibling config file. CVar accessors keep reading and writing live state (`RenderSettings`, pipeline switches, engine state). Console and code writes change live state only. Project Settings, `Scene.SetConfig` and `Scene.SaveConfig` write the map and apply the value live. Saving never derives the map from live values.

Rejected alternative: making CVar setters write the map. It would make console typing persistent, which is the opposite of the intended behaviour.

### D6. Scene render setters do not require a pipeline

Setters write `RenderSettings` (or engine state) and push to `Pipeline::Active` only when a pipeline exists. The existing scene-load flow (`Pipeline.ApplyRenderSettings` in the editor and game scripts) carries the state into a pipeline created afterwards.

### D7. Startup-read-only settings

`r.rhi` and `r.renderThread` resolve through the layer stack: command line > environment > scene config > per-launch default override > `DefaultEngine.json` > `BaseEngine.json` > hardcoded default. `RHI::SetIniBackend`, `RenderThread::SetIniDefault` and the imgui.ini keys are removed. `Engine.run` `rhi` and `render_thread` stay as per-launch default overrides. The `StartupReadOnly` flag stays: it rejects code and console writes after the startup window.

### D8. Who applies the boot scene's startup values

- **Runtime Lua games** (`fury <game.lua>`, pak boot through `Player.lua`): the script calls `Scene.ReadConfig(path)` and `Console.SetStartup(name, value)` for the startup-read-only entries before `Engine.run`. `Console.SetStartup` writes the live startup value with the scene source while the startup window is open, and is rejected afterwards. It is how a boot scene's config is applied, not a default override: a script that wants a different startup value edits the scene's config file.
- **Editor**: the launcher reads the config of a scene passed on the command line and applies its startup-read-only entries before device creation. Restart-in-place relaunches with that scene path.
- **`fury exec`**: headless, no device.
- A scene loaded without its startup values having been applied logs a warning naming each startup-read-only entry that disagrees with the live value.

### D9. Settings window

One Settings window with a tree sidebar and the existing draggable splitter:

- **Project** has **Render** (rendering, shadows, GI and postprocess) and **Engine** (streaming, RHI, render thread and Tracy). Project rows for console variables read and write the scene config, apply runtime-capable values live and mark the scene dirty.
- **Editor** has **Misc** for theme, import, camera and snap settings. The viewport debug menu controls the grid and GI debug views. The Console toolbar controls log filtering, and `dump cluster` reports cluster stats. Editor grid and log-filter preferences are stored in `imgui.ini` through the editor CVar layer.

The detail pane uses collapsible sections that start expanded. Render has Lighting, Geometry, Shadows and Postprocess. Engine has Streaming and Runtime. Misc has Appearance, Import and Camera and Snap.

### D10. Editor pending-restart handling

The editor tracks the startup-read-only names whose scene config value differs from the live value.

- On scene open, and when an edit makes the set non-empty, a modal lists the names and offers **Restart** and **Ignore**.
- Those rows are disabled with a tooltip saying the scene's value differs and a restart is needed.
- Restart saves the scene and its config if dirty, then relaunches the editor executable with its original arguments plus the scene path.
- A scene without a path has nothing to read, so Restart is disabled with an explanation.

### D11. Lua surface

- `Scene.ReadConfig(path)` returns the `variables` table of a scene's sibling config without loading it.
- `Scene.SaveConfig()` writes the active scene's sibling config file.
- `Scene` gains `GetConfig(name)`, `SetConfig(name, value)` and `GetConfigNames()`.
- `RenderSettings` keeps chain, pipeline path and wind accessors; engine-wide accessors are removed.
- `Console.SetStartup(name, value)` keeps its name with the D8 meaning. `Console.GetStartup` is removed.

### D12. Island game

The options menu's engine-wide rows (CSM, shadow quality, shadow far, RHI) call `scene:SetConfig` and `Scene.SaveConfig()`, so they persist to `ocean_island.config.json` without touching the scene. RHI still needs a restart; the script applies the boot scene's value at startup. Other options (fps cap, resolution, sensitivity) keep `game_settings.cfg`.

### D13. Migration

A throwaway converter reads the engine-wide fields of `renderSettings` in every scene under `examples/Projects` and `examples/Resource`, writes them to a sibling `<scene file name>.config.json`, and removes them from `renderSettings`. `Scene::kFormatVersion` is bumped and the legacy fields and converter are deleted in the same change. `examples/Saved/Config/Console.json` becomes inert and can be deleted; stale `RHI=`, `RenderThread=` and `Tracy=` keys in an existing `imgui.ini` are ignored.

### D14. Tracy

`r.tracy` is a new runtime bool whose setter calls `Engine::SetTracyEnabled`, shown under Project > Engine. `FURY_TRACY=0` still disables collection for the run.

## Risks / Trade-offs

- **Large blast radius**: about 120 Lua call sites in 31 files, ten specs, every scene binary, and the console settings tests. Mitigation: the conversion is mechanical and lands in one pass; run the full headless, UI and render lanes before merge.
- **A name in an editor layer file overrides the scene in the editor**: that is the point of the data-driven rule, but it lets the editor viewport disagree with the game. Mitigation: the generated `BaseEditor.json` only holds the editor groups from `layers.json`; putting a project name into `DefaultEditor.json` is a deliberate act.
- **Scripts must apply boot startup values**: a Lua game that forgets `Scene.ReadConfig` plus `Console.SetStartup` silently runs the wrong backend or thread mode. Mitigation: the mismatch warning in D8, and one shared helper used by the three example game scripts.
- **Editor restart-in-place is new process handling**: spawning the executable and exiting cleanly interacts with window teardown and the render thread. Mitigation: save first, reuse the launcher's argument parsing, keep the untitled-scene path disabled.
- **Lenient config validation**: a bad entry is preserved and ignored, so a typo can look like a setting that "did not take". Mitigation: the warning names the entry and the scene.
- **A scene file copied without its sibling**: the settings silently fall back to the defaults. Mitigation: `fury convert`, test staging and packaging carry the sibling file; a missing file is the normal state for a scene with no overrides.
- **Console edits are discarded on scene load**: intended, but it removes `console.save` and friends that scripts may call. Mitigation: update the affected scripts and delete the console-settings tests in the same change.

## Migration Plan

1. Land the runtime pieces: sources and layer rebuild, base-file generator, `layers.json`, sibling scene config, `Scene.ReadConfig` / `SaveConfig`, startup resolution, `r.tracy`, Lua surface.
2. Run the converter over every in-repo scene and commit the rewritten `.bin` files.
3. Delete the legacy engine-wide fields from `RenderSettings`, the converter, `ConsoleSettings`, the removed commands and Lua functions, and the imgui.ini keys.
4. Rebuild the Settings window around the tree sidebar, add pending-restart handling and restart-in-place.
5. Update scripts, tests and docs; regenerate `docs/CONSOLE_API.md` and the base files; run all lanes.

Rollback is a revert of the change; scenes converted in step 2 are not readable by the previous build, which is acceptable while the engine is in development.

## Resolved Questions

- Sibling config files are named `<scene file name>.config.json`.
- Base files are generated from the registry.
- The editor-layer scope is defined by the JSON files (`layers.json` for generation, file membership at runtime), not by code.
- The Settings window is one window with a tree sidebar.
- Bad config entries warn and are preserved.

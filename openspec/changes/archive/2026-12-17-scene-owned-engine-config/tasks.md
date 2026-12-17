## 1. Console core

- [x] 1.1 Replace `ConsoleSetBy::Settings` with the layer sources `Base`, `Default`, `Scene` and `Editor`, ordered constructor < base < default < Lua startup < scene < editor < environment < command line < code < console; update priority comparisons, `ConsoleSetByName`, and the native console tests.
- [x] 1.2 Add the layer rebuild: reset every variable to its hardcoded default, re-apply the engine base, engine default and per-launch default layers, apply a scene map with the scene source, then apply the editor layers in the editor. Cover it with a native test (order-independent scene sequences, console edit does not leak, per-launch override survives as a default).
- [x] 1.3 Make the render-setting CVar setters in `ConsoleFeatures` write scene render state without requiring an active pipeline, pushing to `Pipeline::Active` only when one exists.
- [x] 1.4 Add the `r.tracy` runtime CVar whose setter calls `Engine::SetTracyEnabled`; keep the `FURY_TRACY=0` startup override.
- [x] 1.5 Repurpose `Console.SetStartup(name, value)` to write the live startup value with the scene source while the startup window is open, and reject it afterwards; remember the `Engine.run` per-launch default overrides for the rebuild; remove `Console.GetStartup`.
- [x] 1.6 Delete `ConsoleSettings`: the class and files, `FURY_CONSOLE_CONFIG` handling, the `Engine::Initialize` / frame / shutdown calls, `Console::Execute` capture, the `console.save` / `console.reload` / `console.reset` / `console.setstartup` commands, and any helper left unused.

## 2. Config layers

- [x] 2.1 Add `Resource/Config/layers.json` (group to layer mapping) and extend the doc-generation flow to write `Resource/Config/BaseEngine.json` and `BaseEditor.json` from the registry, deterministically and checked in.
- [x] 2.2 Load the layer files at startup (base through the asset backend, default files relative to the working directory), skip bad entries with a warning naming the file, and apply the editor layers only in the editor, scoped to the names the files contain.

## 3. Scene config

- [x] 3.1 Add the scene config as a sibling `<scene file name>.config.json`: lenient validation (warn, keep, do not apply), loose-file-first reads so a pak copy is found and a loose override wins, and `Scene` storage with `GetConfig` / `SetConfig` / `GetConfigNames`. `SetConfig` validates, stores, and applies live for runtime-capable variables; startup-read-only entries are stored without being applied.
- [x] 3.2 Stop serializing the engine-wide fields of `renderSettings` (pipeline path, wind and chain stay) and bump `Scene::kFormatVersion`; rebuild the layers and apply the scene's config when a scene finishes loading.
- [x] 3.3 Add `Scene.ReadConfig(path)` (Lua and C++), which returns a scene's sibling config without loading it, and `Scene.SaveConfig()`, which writes the active scene's sibling file. Editor scene save writes the sibling too, and console variable values never go into the scene document.
- [x] 3.4 Route startup-read-only resolution through the layers: remove `RHI::SetIniBackend` and `RenderThread::SetIniDefault`, keep the `Engine.run` `rhi` / `render_thread` options as per-launch default overrides, and warn when a loaded scene's startup-read-only entries were not applied.
- [x] 3.5 Update the Lua surface: `RenderSettings` keeps chain, pipeline path and wind accessors only; `Scene` exposes the config accessors, `ReadConfig` and `SaveConfig`.

## 4. Scene migration

- [x] 4.1 Write the throwaway converter that moves engine-wide `renderSettings` fields into a sibling `<scene file name>.config.json`, run it over every scene under `examples/Projects` and `examples/Resource`, and commit the rewritten scene files.
- [x] 4.2 Delete the converter and any legacy field reading; confirm a pre-conversion scene now fails with a format version error.

## 5. Editor

- [x] 5.1 Rebuild the Settings window with a draggable splitter and a tree sidebar. Show Render and Engine under Project, and Misc under Editor. Group every page's controls under collapsible feature headings. Keep the grid and GI debug views in the viewport, the log filter in the Console toolbar, and cluster stats in `dump cluster`.
- [x] 5.2 Make the Project rows read and write the scene's config, apply live where runtime-capable, and mark the scene dirty.
- [x] 5.3 Store the editor's values for console variables that appear in the editor layer files in `imgui.ini`, applied as the top editor layer; drop the `RenderThread`, `RHI` and `Tracy` keys and ignore stale ones.
- [x] 5.4 Add pending-restart tracking for startup-read-only values: the mismatch modal on scene open and on the first edit that creates a mismatch, disabled rows with a restart tooltip, and restart-in-place that saves the scene and its config and relaunches with the scene path (disabled for a scene without a path).
- [x] 5.5 Read the argv scene's config before device creation in the editor launcher and apply its startup-read-only entries.

## 6. Scripts, tests and docs

- [x] 6.1 Update the Lua scripts under `examples/`: `Player.lua`, `IslandGame.lua` and `FeatureGame.lua` apply their boot scene's startup values with `Scene.ReadConfig` and `Console.SetStartup` before `Engine.run` through one shared helper; `Editor.lua` and the project setup scripts move to the new config API; the island options menu's engine-wide rows and RHI choice persist through `Scene.SetConfig` and `Scene.SaveConfig`.
- [x] 6.2 Update the tests: delete `ConsoleSettingsTests.cpp` and the `console_settings_*` cases with their manifest entries; rewrite the scene round-trip and render smoke tests for the scene config; add native tests for the layer rebuild, the group mapping generator and sibling config reads (loose first, pak second); adjust `game_ui_rhi_settings`; extend editor UI automation for the tree sidebar, feature sections, Project rows and the restart modal.
- [x] 6.3 Regenerate `docs/CONSOLE_API.md` and the base config files; update `docs/LUA.md`, `docs/CLI.md` and `README.md` where they describe the removed store, commands or Lua functions.
- [ ] 6.4 Run the build plus the headless, UI and render lanes (and an ASAN pass) and fix fallout; confirm no references to removed symbols remain.

  The build, native tests, headless lane, editor UI suite, and AddressSanitizer checks passed. The render lane and focused probe rerun passed 40 of 51 cases between them. The nine feature image comparisons pass with the shadow shaders from before `43a6ed3`. Both island baselines already failed in the December 9 render run. The eleven image comparisons are pending baseline review.

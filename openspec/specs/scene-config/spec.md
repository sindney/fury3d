# scene-config Specification

## Purpose
TBD - created by archiving change scene-owned-engine-config. Update Purpose after archive.
## Requirements
### Requirement: A scene's config SHALL be a sibling JSON file

A scene's config SHALL live in a sibling file named `<scene file name>.config.json` next to the scene (for example `ocean_island.config.json`). The file SHALL be a JSON object with a numeric `version` and a `variables` object mapping canonical console variable names to canonical string values. Any registered variable MAY appear; commands SHALL NOT. An entry overrides the config layers below the scene for that scene. A scene normally has no config file. The scene document SHALL NOT carry console variable values.

#### Scenario: Scene saves its engine-wide settings

- **WHEN** a scene with HDR enabled and CSM map size 4096 is saved
- **THEN** `ocean_island.config.json` next to it contains `r.hdr` = `"1"` and `r.csm.mapSize` = `"4096"`

#### Scenario: Scene without a config file loads with the defaults

- **WHEN** a scene with no sibling config file is loaded
- **THEN** the scene loads and every console variable holds its value from the config layers below the scene

#### Scenario: Any variable can be stored

- **WHEN** a scene config contains `r.debug.meshBounds` = `"1"` and `log.filter` = `"warn"`
- **THEN** the scene loads and both entries are kept in the scene's config

#### Scenario: Config inside a pak is found

- **WHEN** a scene is loaded from a mounted pak that contains its sibling config file
- **THEN** the scene's config is that file's `variables`

### Requirement: A loose sibling config SHALL win over a pak copy

The sibling config SHALL be read from the loose file first and from the asset backend second, so that a game can save a config next to a pak that carries the original.

#### Scenario: Game override beside a pak

- **GIVEN** a mounted pak whose config file has `r.csm` = `"1"` and a loose sibling file with `r.csm` = `"0"`
- **WHEN** the scene is loaded
- **THEN** the scene's config reports `r.csm` = `"0"`

### Requirement: Bad scene config entries SHALL warn and be preserved

A scene config entry whose name is not a registered variable, or whose value fails the entry's validator, SHALL produce a warning naming the entry and the scene. The scene SHALL still load, the entry SHALL NOT be applied, and the entry SHALL be kept unchanged in the scene's map so that saving preserves it.

#### Scenario: Invalid value warns

- **WHEN** a scene config contains `r.csm.split` = `"9"`
- **THEN** the scene loads, a warning names `r.csm.split`, and `r.csm.split` keeps its default-layer value

#### Scenario: Unknown name survives a save

- **WHEN** a scene config contains `r.future.setting` = `"42"` and the scene is saved
- **THEN** the saved config still contains `r.future.setting` = `"42"`

### Requirement: Console and code writes SHALL be live-only

A successful console or code write to a variable SHALL change the running session only. No console or code write SHALL create or modify a scene config, a layer file, or any other persisted value. Only the Settings window, the Lua scene config API, and direct edits of a config file SHALL write persisted values.

#### Scenario: Console edit does not survive a save

- **GIVEN** a scene whose config has `r.csm` = `"1"`
- **WHEN** the user enters `r.csm 0` and the scene is saved
- **THEN** the saved config still contains `r.csm` = `"1"`
- **AND** the running session reports `r.csm` = 0

### Requirement: Loading a scene SHALL apply its config over the rebuilt defaults

After a scene finishes loading, the engine SHALL rebuild the config layers below the scene and then apply the scene's config with the scene source (see `config-layers`). Setters for scene render state SHALL NOT require an active pipeline; they SHALL write scene render state and push to the active pipeline when one exists.

#### Scenario: Config applies before a pipeline exists

- **WHEN** a runtime script loads a scene whose config sets `r.clustered` = `"1"` and creates the pipeline afterwards
- **THEN** the scene's render state holds clustered lighting enabled
- **AND** applying the render settings to the new pipeline turns clustering on

### Requirement: Startup-read-only settings SHALL come from the boot scene when applied before device creation

`r.rhi` and `r.renderThread` SHALL resolve through the config layers, with command line and environment above the scene config and per-launch default overrides below it. A runtime Lua game SHALL read its boot scene's config with `Scene.ReadConfig(path)` and apply startup-read-only entries with `Console.SetStartup(name, value)` before `Engine.run`. `Console.SetStartup` SHALL write the live startup value with the scene source while the startup window is open and SHALL be rejected afterwards. An editor launch with a scene path argument SHALL read that scene's config before device creation and apply its startup-read-only entries.

#### Scenario: Boot scene selects the backend

- **WHEN** a game script reads a boot scene whose config has `r.rhi` = `"metal"`, applies it with `Console.SetStartup`, and runs on macOS with no CLI or environment override
- **THEN** the Metal backend is created
- **AND** querying `r.rhi` reports the scene source

#### Scenario: Scene config beats the script's default override

- **GIVEN** `Engine.run` passes `render_thread = false` as a default override
- **WHEN** the boot scene's config has `r.renderThread` = `"1"` and it is applied before `Engine.run`
- **THEN** the render thread is enabled

#### Scenario: Command line still wins

- **WHEN** the boot scene config has `r.renderThread` = `"1"` and the command line disables the render thread
- **THEN** the render thread is disabled

#### Scenario: Scene loaded without its startup values warns

- **GIVEN** a game script starts without applying its boot scene's config
- **WHEN** it loads a scene whose config sets `r.rhi` to a different backend
- **THEN** the scene loads
- **AND** a warning names `r.rhi` and states that the startup value was not applied

### Requirement: The editor SHALL surface startup-read-only mismatches

The editor SHALL compare each startup-read-only config value with the live value. When they differ, the editor SHALL show a modal on scene open and whenever an edit makes the set non-empty, listing the differing settings and offering restart and ignore. The Project Settings rows for those settings SHALL be disabled with a tooltip stating that the scene's value differs and an editor restart is needed. Restart SHALL save the scene and its config when dirty, then relaunch the editor with its original arguments plus the scene path. Restart SHALL be disabled for a scene without a path.

#### Scenario: Opening a scene that needs a different backend

- **GIVEN** the editor was started without a scene and runs on the default backend
- **WHEN** a scene whose config sets `r.rhi` to another supported backend is opened
- **THEN** a modal names `r.rhi` and offers restart and ignore
- **AND** the RHI row is disabled with a restart tooltip

#### Scenario: Restart applies the scene's value

- **WHEN** the user chooses restart in that modal
- **THEN** the scene and its config are saved, the editor relaunches with the scene path, and the new launch runs the scene's backend

#### Scenario: Ignore keeps editing

- **WHEN** the user chooses ignore
- **THEN** the modal closes, the row stays disabled, and no restart happens

### Requirement: Project Settings rows SHALL edit the scene config

The Project Settings rows for console variables SHALL read the scene's config value, falling back to the default layers when the name is absent. Editing a row SHALL validate the value, write it into the scene's config, apply it to the running session when the variable is runtime-capable, and mark the scene dirty.

#### Scenario: Toggling HDR in the panel

- **WHEN** the user enables HDR in Project Settings
- **THEN** the running pipeline switches to HDR
- **AND** the scene's config holds `r.hdr` = `"1"` and the scene is dirty

#### Scenario: Panel shows the scene's value after a console edit

- **GIVEN** a scene whose config has `r.csm` = `"1"`
- **WHEN** the user enters `r.csm 0` in the console
- **THEN** the CSM row still shows enabled

### Requirement: Saving SHALL write the sibling config file

Saving a scene from the editor SHALL write its config map to the sibling config file, creating it when needed, and SHALL NOT put console variable values in the scene document. Lua `Scene.SaveConfig()` SHALL write the same sibling file. Saving the config SHALL NOT rewrite the scene document on its own.

#### Scenario: Editor save writes the sibling

- **WHEN** the user changes a Project Settings row and saves the scene
- **THEN** the sibling config file holds the new value
- **AND** the scene document contains no console variable values

#### Scenario: Game saves without touching the scene

- **WHEN** a game calls `scene:SetConfig("r.csm", "0")` and then `Scene.SaveConfig()`
- **THEN** the sibling config file holds `r.csm` = `"0"` and the scene file is unchanged

#### Scenario: Untitled scene keeps its config until saved

- **GIVEN** an editor scene with no file path
- **WHEN** the user changes a Project Settings row
- **THEN** the value is held in the scene's config map and is written when the scene is saved to a path

### Requirement: Scene config SHALL round-trip verbatim

Saving SHALL write the scene's config map unchanged, including entries that were not applied. Reloading SHALL report the same names and values.

#### Scenario: Config round-trips

- **WHEN** a scene with five config entries is saved and reloaded
- **THEN** the reloaded scene reports the same names and values

### Requirement: Lua SHALL expose scene config accessors

Lua SHALL expose `Scene.ReadConfig(path)`, which returns the `variables` table of a scene's sibling config without loading the scene, and `Scene.SaveConfig()`, which writes the active scene's sibling config file. The `Scene` usertype SHALL expose `GetConfig(name)`, `SetConfig(name, value)` and `GetConfigNames()`. `SetConfig` SHALL validate through the registry, write the scene's config, and apply the value live when the variable is runtime-capable. A startup-read-only entry SHALL be stored without being applied and SHALL apply at the next launch. `RenderSettings` SHALL keep only chain, pipeline path and wind accessors. `Console.GetStartup` SHALL NOT exist.

#### Scenario: Script authors a scene's config

- **WHEN** a script calls `scene:SetConfig("r.hdr", "1")`
- **THEN** the scene's config holds `r.hdr` = `"1"` and the running session renders in HDR

#### Scenario: Script rejects an invalid value

- **WHEN** a script calls `scene:SetConfig("r.csm.split", "9")`
- **THEN** the call reports the validator error and the config is unchanged

#### Scenario: Script stores a startup-read-only value

- **WHEN** a script calls `scene:SetConfig("r.rhi", "metal")` and then `Scene.SaveConfig()`
- **THEN** the scene's config holds `r.rhi` = `"metal"` and the running backend is unchanged

#### Scenario: Script reads a scene's config before loading it

- **WHEN** a script calls `Scene.ReadConfig(path)` on a scene with two config entries
- **THEN** it receives a table with those two names and values and no scene is loaded

#### Scenario: Script reads a config that is not there

- **WHEN** a script calls `Scene.ReadConfig(path)` on a scene with no sibling config file
- **THEN** it receives an empty table and no scene is loaded

### Requirement: The scene format SHALL drop engine-wide fields from `renderSettings`

The `renderSettings` block SHALL contain only the pipeline path, wind parameters and the ordered postprocess chain. The scene format version SHALL be incremented, and the engine SHALL NOT read scenes that carry engine-wide fields in `renderSettings`.

#### Scenario: Converted scene loads

- **WHEN** a converted scene with a chain-only `renderSettings` block and a sibling config file is loaded
- **THEN** the scene loads with its chain, pipeline path, wind and config intact

#### Scenario: Pre-conversion scene is rejected

- **WHEN** a scene saved before this change is loaded
- **THEN** loading fails with a format version error

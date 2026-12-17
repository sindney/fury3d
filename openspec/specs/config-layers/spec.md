# config-layers Specification

## Purpose
TBD - created by archiving change scene-owned-engine-config. Update Purpose after archive.
## Requirements
### Requirement: Console variables SHALL resolve from ordered config layers

Every console variable SHALL resolve from layers, lowest priority first: hardcoded registry default, `Resource/Config/BaseEngine.json`, `Config/DefaultEngine.json`, per-launch default overrides, scene config, editor layers (editor only), environment, command line, live code and console writes. Each layer SHALL apply through the ordinary CVar setters with its own set source. A lower-priority write SHALL be rejected by the normal priority rule.

#### Scenario: Project default overrides the base

- **GIVEN** `BaseEngine.json` has `r.csm.mapSize` = `"2048"` and `Config/DefaultEngine.json` has `r.csm.mapSize` = `"1024"`
- **WHEN** the engine starts
- **THEN** `r.csm.mapSize` reports 1024 with the default source

#### Scenario: Scene config overrides the project default

- **GIVEN** `Config/DefaultEngine.json` has `r.csm.mapSize` = `"1024"`
- **WHEN** a scene whose config has `r.csm.mapSize` = `"4096"` is loaded
- **THEN** `r.csm.mapSize` reports 4096 with the scene source

#### Scenario: Command line overrides the scene

- **WHEN** the command line sets a variable that the loaded scene's config also sets
- **THEN** the command-line value stays, and a warning names the scene entry that was not applied

### Requirement: Base files SHALL be generated from the registry through a JSON group mapping

`Resource/Config/BaseEngine.json` and `Resource/Config/BaseEditor.json` SHALL be generated from the console registry, like `docs/CONSOLE_API.md`. `Resource/Config/layers.json` SHALL map registry groups to layers with `engine` and `editor` arrays. The generator SHALL write the variables of each listed group, with their hardcoded defaults, into the matching base file. Regeneration SHALL be byte-identical for an unchanged registry. A missing base file SHALL leave its layer empty, so the hardcoded defaults apply.

#### Scenario: Group mapping decides the file

- **GIVEN** `layers.json` lists `debug` and `log` under `editor` and `render` under `engine`
- **WHEN** the base files are generated
- **THEN** `BaseEditor.json` contains the `debug` and `log` variables and `BaseEngine.json` contains the `render` variables

#### Scenario: Generated base matches the registry

- **WHEN** the base files are regenerated after a variable's default changed in code
- **THEN** the file shows the new default

### Requirement: Default files SHALL be optional hand-edited overrides

`Config/DefaultEngine.json` and `Config/DefaultEditor.json` SHALL be optional, hand-edited files resolved relative to the working directory, using the same `version` plus `variables` schema. A missing or empty file SHALL leave its layer empty. `DefaultEditor.json` SHALL be ignored outside the editor.

#### Scenario: Hand-edited default applies at startup

- **WHEN** `Config/DefaultEngine.json` contains `r.streaming.poolMiB` = `"768"`
- **THEN** the engine starts with a 768 MiB streaming pool

#### Scenario: Editor default is ignored at runtime

- **WHEN** `Config/DefaultEditor.json` contains `log.filter` = `"eror"` and a game runs
- **THEN** the runtime log filter is unaffected

### Requirement: Editor layers SHALL apply to the names their files contain

In the editor, `BaseEditor.json`, `DefaultEditor.json` and the editor's `imgui.ini` values SHALL be applied after the scene config, in that order, to the names those files contain. No code SHALL hold a list of editor-owned or project-owned names. A name that appears only in the scene config SHALL follow the scene in the editor. At runtime the editor layers SHALL NOT be applied.

#### Scenario: Editor default wins over the scene

- **GIVEN** `Config/DefaultEditor.json` contains `log.filter` = `"warn"`
- **WHEN** a scene whose config has `log.filter` = `"eror"` is opened in the editor
- **THEN** the editor's log filter is `warn`

#### Scenario: A name added to an editor file needs no code change

- **WHEN** `Config/DefaultEditor.json` is edited to add `r.csm` = `"0"`
- **THEN** the editor opens scenes with CSM disabled regardless of their config

#### Scenario: Scene-only name follows the scene in the editor

- **WHEN** a scene whose config has `r.hdr` = `"1"` is opened in the editor and no editor layer file mentions `r.hdr`
- **THEN** the editor renders that scene in HDR

### Requirement: Loading a scene SHALL rebuild the defaults before applying the config

After a scene finishes loading, the engine SHALL reset every variable to its hardcoded default, re-apply the engine base, engine default and per-launch default layers, and then apply the scene's config. In the editor it SHALL then apply the editor layers. Opening scenes in any order SHALL therefore produce the same values.

#### Scenario: Sequence of scenes is order-independent

- **GIVEN** scene A's config sets `r.clusterLod` = `"1"` and scene B's config sets `r.clusterLod` = `"0"`
- **WHEN** A is opened, then B, then A again
- **THEN** `r.clusterLod` after each open matches that scene's config

#### Scenario: Console edit does not leak into the next scene

- **GIVEN** the console set `r.csm 0` while scene A was open
- **WHEN** scene B whose config has `r.csm` = `"1"` is opened
- **THEN** `r.csm` reports 1 with the scene source

#### Scenario: Name absent from config returns to the defaults

- **GIVEN** scene A's config sets `r.clusterLod` = `"1"`
- **WHEN** scene B whose config omits `r.clusterLod` is opened
- **THEN** `r.clusterLod` reports its value from the default layers

### Requirement: Per-launch default overrides SHALL sit below scene config and survive scene loads

A default override set for the current launch, through an `Engine.run` option or a C++ call, SHALL outrank the base and default files and SHALL be outranked by scene config. The engine SHALL remember these overrides and re-apply them on every scene load.

#### Scenario: Override applies when the scene is silent

- **GIVEN** `Engine.run` sets `r.clusterLod` = `"0"` as a per-launch default override
- **WHEN** a scene whose config omits `r.clusterLod` is loaded
- **THEN** `r.clusterLod` reports 0 with the Lua startup source

#### Scenario: Scene config replaces the override

- **GIVEN** `Engine.run` sets `r.clusterLod` = `"0"` as a per-launch default override
- **WHEN** a scene whose config has `r.clusterLod` = `"1"` is loaded
- **THEN** `r.clusterLod` reports 1 with the scene source

### Requirement: Bad layer entries SHALL warn and be skipped

In any layer file, a name that is not a registered variable, a command name, or a value that fails the entry's validator SHALL produce a warning naming the file and the entry and SHALL NOT be applied. The engine SHALL NOT rewrite a layer file because of a bad entry.

#### Scenario: Invalid value in a default file

- **WHEN** `Config/DefaultEngine.json` contains `r.csm.split` = `"9"`
- **THEN** the engine starts, a warning names the file and `r.csm.split`, and `r.csm.split` keeps its base value

#### Scenario: Command name in a layer file

- **WHEN** a layer file contains `dump memory` = `"1"`
- **THEN** the engine starts and a warning names the entry

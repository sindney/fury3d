# console-settings Specification

## Purpose

Versioned JSON persistence for CVar overrides (`Saved/Config/Console.json`): generic console-owned startup loading and deferred scene-backed retry, source priority across settings/Lua/environment/CLI/code/console, startup-read-only CVars and next-run persistence, atomic autosave of interactive edits, console save/reload/reset commands, and isolation of automated and offline settings side effects.

## Requirements

### Requirement: CVar overrides SHALL use a versioned JSON settings store

The engine SHALL persist explicit CVar overrides in `Saved/Config/Console.json` beneath the launch working root. The file SHALL contain a numeric `version` and a `variables` object mapping canonical case-insensitive registry names to canonical string values. Settings I/O SHALL use direct loose-file streams rather than the pak asset backend or a scene working directory. `FURY_CONSOLE_CONFIG` SHALL override the path, and `FURY_CONSOLE_CONFIG=off` SHALL disable loading and saving.

The loader SHALL preserve unknown and unapplied entries for subsequent saves. Malformed JSON or an unsupported version SHALL NOT abort startup or be silently overwritten. Within a valid versioned file, invalid entries SHALL be reported by name without preventing other valid entries from applying.

#### Scenario: Human-edited values load at startup

- **GIVEN** a version 1 settings file contains `r.csm.split` = `"3"` and `r.rhi` = `"metal"`
- **WHEN** a supported windowed engine launch initializes
- **THEN** both values pass through their normal CVar parsers and validators
- **AND** no engine rebuild is required

#### Scenario: Malformed file does not abort startup

- **GIVEN** the settings file contains malformed JSON
- **WHEN** the engine starts
- **THEN** an error identifies the settings file
- **AND** startup continues with compiled defaults and other launch overrides
- **AND** the malformed file is not replaced by an implicit empty save

#### Scenario: Unknown entry survives a later save

- **GIVEN** the settings file contains an unregistered variable `future.setting` = `"42"`
- **WHEN** the user changes a different registered CVar and the settings are saved
- **THEN** `future.setting` and its original value remain in the JSON file

### Requirement: Settings SHALL use one generic console-owned startup pipeline

Native console registration and settings loading SHALL occur before Lua execution, RHI device creation, and render-thread resolution. Settings SHALL be applied through ordinary `ConsoleManager` setters with source priority `constructor < settings < lua < environment < commandline < code < console`. Individual subsystems SHALL NOT parse the settings file or implement settings-source-specific behavior.

Values rejected because their scene/pipeline context does not yet exist SHALL remain pending in the console settings layer and receive one generic retry after Lua `on_init` and before the first frame. There SHALL NOT be per-frame retries or implicit reapplication after later scene replacements.

#### Scenario: Startup option and scene-backed option both apply

- **GIVEN** JSON specifies `r.renderthread` = `"0"` and `r.csm.split` = `"2"`
- **WHEN** the engine launches a scene
- **THEN** render-thread resolution sees the saved value before choosing its thread mode
- **AND** the scene-backed cascade value is applied by the generic post-`on_init` retry before the first frame

#### Scenario: Higher-priority launch option wins

- **GIVEN** JSON selects one RHI backend and the command line selects another supported backend
- **WHEN** startup resolution completes
- **THEN** the command-line backend is selected
- **AND** the JSON file is not rewritten with the launch-only override

#### Scenario: Code writes are not overwritten by deferred settings

- **GIVEN** Lua startup code sets an ordinary CVar with a higher-priority source after JSON loaded
- **WHEN** the deferred settings pass reaches the same name
- **THEN** normal priority rules preserve the higher-priority value
- **AND** the rejection is reported without corrupting the active value

### Requirement: Startup-read-only CVars SHALL accept startup sources but reject runtime changes

The registry SHALL provide a startup-read-only variable registration type. During the startup window it SHALL accept validated `settings`, `lua`, `environment`, and `commandline` writes. It SHALL reject `code` and `console` writes, and after the startup window closes it SHALL reject reload/reapply attempts to change the active value. Its descriptor and generated documentation SHALL identify it as startup-only and read-only.

Absolute read-only variables SHALL remain immutable from every source. Startup-read-only behavior SHALL NOT weaken that existing contract.

#### Scenario: JSON and CLI can select a startup-read-only value

- **WHEN** `r.rhi` or `r.renderthread` is assigned from JSON, a Lua `Engine.run` startup option, environment, or its hardcoded CLI option during startup
- **THEN** the value is validated and used by startup resolution according to source priority

#### Scenario: Runtime console write is rejected

- **GIVEN** the engine has completed startup with `r.renderthread = 1`
- **WHEN** the user enters `r.renderthread 0`
- **THEN** the command reports that the variable is startup-read-only
- **AND** the active thread mode and stored current value remain unchanged

### Requirement: Startup-read-only options SHALL support explicit next-run persistence

A registered `console.setstartup <name> <value>` command and Lua `Console.SetStartup(name, value)` operation SHALL validate and update the named startup-read-only override for the next launch without changing the active value. Existing hardcoded command-line options SHALL remain per-launch overrides and SHALL NOT autosave. A next-run update SHALL report that restart is required.

#### Scenario: Island RHI choice changes next launch only

- **GIVEN** the island options menu currently runs on OpenGL
- **WHEN** it selects Metal through `Console.SetStartup("r.rhi", "metal")`
- **THEN** the JSON next-run value becomes `metal`
- **AND** the active backend and read-only `r.rhi` current value remain OpenGL for that process
- **AND** the options UI retains its restart-required hint

### Requirement: Interactive runtime edits SHALL autosave atomically

Every successful interactive set of an ordinary writable runtime variable SHALL update its explicit persisted override using the canonical result of `GetValue`. Failed sets, commands, absolute/startup read-only rejections, and programmatic `code` writes SHALL NOT dirty the store.

Dirty saves SHALL be coalesced to frame end and flushed during orderly shutdown. Saving SHALL write a sibling temporary file and rename it over the destination. A save failure SHALL leave the active value and dirty state intact and SHALL log the error.

#### Scenario: Console edit survives restart

- **WHEN** the user successfully enters `r.streaming.poolmib 768` and later exits orderly
- **THEN** the JSON value is `"768"`
- **AND** the next launch applies 768 through the streaming CVar setter

#### Scenario: Invalid edit does not modify settings

- **GIVEN** JSON contains a previously valid `r.csm.split` value
- **WHEN** the user enters `r.csm.split banana`
- **THEN** the active value and JSON value remain unchanged

#### Scenario: Programmatic override is not sticky

- **WHEN** native code sets an ordinary CVar with `ConsoleSetBy::Code`
- **THEN** the active value changes according to normal priority rules
- **AND** no new persisted override is created

### Requirement: Users SHALL be able to save, reload, and reset overrides through the console

The registry SHALL provide `console.save`, `console.reload`, and `console.reset <name>`. `console.save` SHALL immediately flush pending writes. `console.reload` SHALL re-read the file and apply its ordinary runtime entries to available systems; explicit user reload SHALL be allowed to replace current values and record their origin as `settings`, while startup-read-only active values SHALL remain unchanged until restart. `console.reset <name>` SHALL restore an ordinary variable's descriptor default and remove its override; for a startup-read-only variable it SHALL remove the next-run override without changing the active system.

#### Scenario: Reset removes an override

- **GIVEN** JSON contains `r.csm.split` = `"2"` and its descriptor default is 4
- **WHEN** the user executes `console.reset r.csm.split`
- **THEN** the active value becomes 4
- **AND** the saved variables object no longer contains that name

#### Scenario: Reload does not switch the active RHI

- **GIVEN** the user edits `r.rhi` in JSON while the engine is running
- **WHEN** the user executes `console.reload`
- **THEN** ordinary runtime entries reload
- **AND** the active backend remains unchanged
- **AND** the edited RHI value is retained for next launch

### Requirement: Automated and offline execution SHALL isolate settings side effects

Windowed UI automation SHALL redirect or disable the settings path. Headless/offline subcommands that do not initialize the engine SHALL NOT implicitly load or save the windowed settings file. Native settings tests SHALL use temporary paths and SHALL NOT touch a developer's real settings.

#### Scenario: Headless command test leaves user settings unchanged

- **GIVEN** a developer has an existing `Saved/Config/Console.json`
- **WHEN** an offline `fury exec` Lua test calls `Console.Execute` to change a CVar
- **THEN** the command retains its dispatcher behavior
- **AND** the developer's settings file is neither loaded nor rewritten

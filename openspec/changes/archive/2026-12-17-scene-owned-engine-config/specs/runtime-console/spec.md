## MODIFIED Requirements

### Requirement: Console execution SHALL follow UE-style get, set, help, and command semantics

The dispatcher SHALL implement `name` as get, `name value` as set-and-echo, `name ?` and `help name` as help, and `command args...` as action execution. Help output SHALL include name, kind, group, type where applicable, default, current value where available, compact description, and flags.

Registered commands MAY contain spaces. The dispatcher SHALL resolve the longest registered command-name prefix before treating remaining tokens as arguments, so `stat streaming` and `dump memory` are individual registry commands rather than hidden subcommands. Help, completion, and listing SHALL preserve the full multi-word command name.

The supported set-source priorities SHALL be constructor, engine base file, engine default file, Lua startup default overrides, scene config, editor layers, environment, command line, code, and console, in ascending order. Lower-priority writes SHALL be rejected, and a programmatic set-with-current-priority operation SHALL preserve the current source. The Lua startup source SHALL be reserved for `Engine.run` startup options; arbitrary runtime Lua execution SHALL NOT gain that source. `Console.SetStartup` SHALL write the live startup value with the scene source while the startup window is open and SHALL be rejected afterwards. Unknown native input SHALL return `Unhandled`. The existing editor Console SHALL attempt native dispatch before falling back to its Lua command handler; the game `~` overlay SHALL NOT evaluate fallback Lua. A successful console set SHALL change the running session only and SHALL NOT write any persisted value.

#### Scenario: Get and set round trip

- **WHEN** the user enters `r.csm 0` and then `r.csm`
- **THEN** CSM is disabled for subsequent frames
- **AND** the second line prints `r.csm = 0` and the console set source

#### Scenario: Help is part of the definition

- **WHEN** the user enters `r.csm ?`
- **THEN** the output includes the hardcoded description, bool type, default, current value, group, and runtime flag

#### Scenario: Multi-word command dispatches as one registry entry

- **WHEN** the user enters `stat streaming`
- **THEN** the dispatcher selects the registered `stat streaming` command
- **AND** `streaming` is not treated as an argument to a generic hidden command

#### Scenario: Multi-word command has help and completion

- **WHEN** the user requests help for `stat streaming` or accepts its fuzzy suggestion
- **THEN** the full command name and its registered help are used
- **AND** accepting completion leaves a submittable command rather than an incomplete `stat` prefix

#### Scenario: Startup source priority is deterministic

- **GIVEN** a Lua startup default override set a value before `Engine.run`
- **WHEN** the boot scene's config sets the same name
- **THEN** the scene config value wins
- **AND** an environment or command-line value wins over the scene config according to the documented priority

#### Scenario: Editor layer wins over scene config in the editor

- **GIVEN** an editor layer file sets a name
- **WHEN** the editor opens a scene whose config sets the same name
- **THEN** the editor layer value applies in the editor

#### Scenario: Scene load keeps a startup default override

- **GIVEN** a Lua startup default override set `r.csm` = 0 before `Engine.run`
- **WHEN** a scene whose config omits `r.csm` is loaded
- **THEN** `r.csm` reports 0 with the Lua startup source

#### Scenario: Scene config overrides a startup default override

- **GIVEN** a Lua startup default override set `r.csm` = 0 before `Engine.run`
- **WHEN** a scene whose config has `r.csm` = `"1"` is loaded
- **THEN** `r.csm` reports 1 with the scene source

#### Scenario: Console set is live-only

- **WHEN** the user enters `r.streaming.poolMiB 768`
- **THEN** the running session uses 768
- **AND** no scene config or settings file is written

#### Scenario: Unknown editor input retains Lua compatibility

- **WHEN** the native dispatcher returns `Unhandled` for text entered in the existing editor Console
- **THEN** the registered Lua command handler receives the text
- **AND** the same text entered in the game `~` overlay reports an unknown command without evaluating Lua

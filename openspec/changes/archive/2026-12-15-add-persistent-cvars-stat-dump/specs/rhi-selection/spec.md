## MODIFIED Requirements

### Requirement: The RHI backend SHALL be selectable at startup through a defined resolution chain

The active backend SHALL be resolved at engine startup, first source winning: `--rhi=<backend>` CLI arg, `FURY_RHI` environment variable, Lua `Engine.run` option (`rhi = "<backend>"`), shared JSON CVar setting (`r.rhi`), editor ini setting, platform default (`opengl`). Backend names SHALL be `opengl`, `vulkan`, `metal`. An unrecognized or unsupported value SHALL log a warning and resolve to the platform default. There SHALL be no runtime switching; changing the backend takes effect on next launch.

`r.rhi` SHALL be a registered startup-read-only string CVar with platform-matrix validation and generated documentation. JSON, Lua startup, environment, and CLI resolution SHALL feed the same CVar before device creation. Runtime code/console writes SHALL be rejected; `console.setstartup` and `Console.SetStartup` SHALL update only the next-run JSON value. The active backend after any fallback SHALL remain available through the existing active-backend query.

#### Scenario: CLI arg wins

- **WHEN** the engine launches with `--rhi=vulkan` while JSON and the editor ini say `opengl`
- **THEN** the Vulkan backend is selected and the log names the chosen backend and its source (CLI arg)

#### Scenario: JSON selects the backend

- **WHEN** JSON contains `r.rhi` = `"metal"` on a supported macOS build and no higher-priority source is present
- **THEN** Metal is selected before device creation
- **AND** querying `r.rhi` reports the settings source

#### Scenario: Runtime CVar write is rejected

- **GIVEN** startup has completed
- **WHEN** the user enters `r.rhi vulkan`
- **THEN** the command reports that `r.rhi` is startup-read-only
- **AND** the active backend and current CVar value do not change

#### Scenario: Default is OpenGL

- **WHEN** the engine launches with no rhi specified anywhere
- **THEN** the OpenGL backend is selected

#### Scenario: Unknown value falls to default

- **WHEN** the engine launches with `--rhi=dx12`
- **THEN** a warning is logged naming the unsupported value and the OpenGL backend is selected

### Requirement: Packaged games SHALL expose the RHI choice among platform-supported backends

The game-side options UI (island game) SHALL offer the platform's supported backends, persist the choice to the shared JSON CVar store through the next-run settings operation, apply it at next launch, and fall back per the fallback requirement. Lua SHALL expose the active backend name and the supported list. The island game's private key=value settings file SHALL no longer be the destination for new RHI choices; unrelated options SHALL retain their existing persistence behavior.

#### Scenario: Lua reports active backend

- **WHEN** a Lua script queries the active RHI
- **THEN** it returns the name of the backend actually in use (after any fallback), and the supported list matches the platform matrix

#### Scenario: Island RHI choice uses shared persistence

- **WHEN** the user changes the island game's RHI option and restarts
- **THEN** the choice is read from `r.rhi` in the shared JSON settings store
- **AND** the legacy key=value file is not updated with a new RHI value

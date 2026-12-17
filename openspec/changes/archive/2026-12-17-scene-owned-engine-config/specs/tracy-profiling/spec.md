## MODIFIED Requirements

### Requirement: Collection SHALL be on-demand and runtime-controllable

Enabled builds SHALL define `TRACY_ON_DEMAND` so no profiling data is gathered until a profiler connects. Setting the environment variable `FURY_TRACY=0` before startup SHALL disable collection entirely for that run. The registry SHALL provide a runtime CVar `r.tracy`, stored in the scene's sibling config file when a scene wants it, whose setter enables or disables collection for the running process. The editor SHALL expose it under Project > Engine and SHALL NOT persist a Tracy key in `imgui.ini`.

#### Scenario: Connect mid-session

- **WHEN** the app is started with Tracy enabled and the profiler connects 30 seconds later
- **THEN** the capture contains data from the moment of connection onward

#### Scenario: Env override disables collection

- **WHEN** the app is started with `FURY_TRACY=0`
- **THEN** a connecting profiler receives no zone data for that run

#### Scenario: Scene config arms collection

- **WHEN** a scene whose config has `r.tracy` = `"1"` is loaded in a Tracy-enabled build
- **THEN** collection is armed for the running process

#### Scenario: Editor toggle follows the scene

- **WHEN** the user toggles the Tracy row in Project Settings
- **THEN** the scene's config holds the new `r.tracy` value, the running process follows it, and the scene is marked dirty

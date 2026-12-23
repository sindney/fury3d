# render-thread delta

## MODIFIED Requirements

### Requirement: A single rendering code path SHALL serve threaded and single-threaded modes

The engine SHALL implement rendering once - packet build, then packet execution. With render threading disabled, the same packet path SHALL execute synchronously on the main thread. Native toggle resolution remains: `--render-thread=0|1` CLI flag, then `FURY_RENDER_THREAD` env var, then the Lua `Engine.run` `render_thread` option, then shared JSON CVar setting `r.renderthread`, then the editor ini setting, defaulting to ON. Headless/no-window CLI tools (`exec`, `render-mesh`, `info`, `convert`) SHALL force single-threaded mode without persisting that forced value. Browser builds SHALL force single-threaded mode regardless of those inputs, log that render threading is unavailable, and SHALL NOT construct a render thread.

`r.renderThread` SHALL be registered as a startup-read-only bool CVar, displayed in canonical generated documentation as `r.renderthread`. JSON, Lua startup, environment, and CLI resolution SHALL feed the CVar before thread creation on native. Runtime code/console writes SHALL be rejected and SHALL NOT start, stop, or reconfigure the render thread on any platform. The effective browser CVar value SHALL be 0.

#### Scenario: Toggle off restores synchronous behavior

- **WHEN** a scene runs with `--render-thread=0` or `FURY_RENDER_THREAD=0`
- **THEN** all rendering executes on the main thread in the same call order as before this change
- **AND** no render thread is spawned

#### Scenario: Browser forces synchronous packet execution

- **WHEN** the browser scene or launch options request `render_thread = true`
- **THEN** the request is reported and ignored, `r.renderthread` resolves to 0, and the same packet executes inline

#### Scenario: JSON disables render threading

- **GIVEN** JSON contains `r.renderthread` = `"0"` and no higher-priority override exists
- **WHEN** a native windowed scene starts
- **THEN** the shared packet path executes inline on the main thread
- **AND** `r.renderthread` reports 0 with the settings source

#### Scenario: Runtime CVar write cannot change thread mode

- **GIVEN** startup completed with render threading enabled
- **WHEN** the user enters `r.renderthread 0`
- **THEN** the command reports that the variable is startup-read-only
- **AND** the render thread continues with unchanged ownership and lifecycle

#### Scenario: Toggle on is the native default

- **WHEN** native `fury` or `furye` runs with no toggle overrides
- **THEN** the render thread is used

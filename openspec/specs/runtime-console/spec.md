# runtime-console Specification

## Purpose

UE-inspired typed console variable and command registry shared by `fury` and `furye`: case-insensitive namespaced registration, get/set/help/command execution semantics, multi-word command dispatch, deterministic grouped listing, the `~` game overlay and editor Console focus routing, core log fan-out to bounded console buffers, shared fuzzy completion, headless `Console.Execute` dispatch, frame-safe-point application, live rendering/streaming/adaptive-probe-GI controls, and deterministic checked-in console documentation.
## Requirements
### Requirement: The engine SHALL provide a unified typed console registry

The engine SHALL provide a core console manager shared by `fury` and `furye`. It SHALL register console variables and commands in one case-insensitive namespace with RAII lifetime management. Each descriptor SHALL contain a canonical lowercase name, kind, explicit group, nonempty compact help, default text, flags, and last-set source. Variables SHALL support bool, int, float, and string values through owned storage, static-storage references, or getter/setter accessors. Static references SHALL NOT bind destroyed or replaceable scene/pipeline objects.

Duplicate registration SHALL be rejected. Typed parsing SHALL reject malformed and out-of-range input without changing the previous value. Registry enumeration SHALL snapshot descriptors under the registry lock and release the lock before filtering, sorting, printing, or invoking callbacks.

#### Scenario: Static variable changes at runtime

- **WHEN** a bool variable bound to static storage is set with `feature.enabled 1`
- **THEN** the referenced static value becomes true
- **AND** subsequent `feature.enabled` output reports the new value

#### Scenario: Invalid input preserves value

- **GIVEN** `r.csm.split` currently equals 4
- **WHEN** the user enters `r.csm.split banana` or `r.csm.split 9`
- **THEN** the command reports a validation error
- **AND** the active cascade count remains 4

#### Scenario: Accessor handles unavailable scene state

- **WHEN** a scene-backed variable is queried while no active scene or pipeline exists
- **THEN** the registry remains valid
- **AND** the command reports that the value is unavailable instead of dereferencing a stale object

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

### Requirement: Commands and variables SHALL be listable in deterministic sorted groups

A built-in `console.list [filter] [group]` command SHALL list matching variables and commands with kind, current value or argument pattern, and compact help. Results SHALL be ordered by explicit group and then case-insensitive canonical name, with a case-sensitive tie-break. Filtering SHALL be deterministic and SHALL NOT depend on hash-map iteration order. Built-in groups SHALL cover at least render, shadow, postprocess, streaming, gi, debug, console, and capture.

#### Scenario: Grouped listing is stable

- **WHEN** `console.list` runs twice without registration changes
- **THEN** both outputs are byte-identical
- **AND** entries are grouped and sorted by name within each group

#### Scenario: Filter and group narrow output

- **WHEN** the user enters `console.list csm shadow`
- **THEN** only matching shadow-group entries are shown
- **AND** each entry includes its compact description

### Requirement: Both executables SHALL provide focused console input with fuzzy completion

With GUI support enabled, grave-accent (`~`/backtick) SHALL open the developer console overlay in `fury` and focus the existing Console window input in `furye` without opening a second overlay. The game overlay SHALL display a single-line input at the bottom of the screen with a compact recent-output region above it. Escape SHALL close the game overlay, and closing SHALL restore normal gameplay keyboard routing. Existing text fields SHALL retain priority while the overlay is closed.

The recent-output region SHALL receive ordinary engine log messages through a core log subscriber in addition to interactive command submissions and responses. Editor and game console buffers SHALL be independent bounded rings with a 4096-entry capacity and dropped-output indication. Log subscribers SHALL be registered early enough to capture settings and Lua `on_init` diagnostics. Interactive command submissions and results SHALL pass through the core logger exactly once; dump output SHALL use ordinary logging without a console-specific producer API.

Both input locations SHALL maintain session history and display ranked fuzzy command suggestions while a command name is typed. Exact, prefix, substring, and subsequence matches SHALL be ranked in that order. Up/Down SHALL navigate visible suggestions and otherwise navigate history. Enter or Tab SHALL accept the highlighted suggestion, mouse selection SHALL accept a clicked suggestion, and Enter SHALL submit a completed command line. Accepting a suggestion SHALL preserve input focus.

Headless runs SHALL expose the same dispatcher through `Console.Execute` in Lua without requiring the overlay.

#### Scenario: Runtime console opens without editor

- **WHEN** the user presses grave-accent in `fury`
- **THEN** the bottom input appears and receives keyboard focus
- **AND** entering `r.csm 0` executes on the next game-thread safe point

#### Scenario: Ordinary engine log reaches game output

- **GIVEN** the game developer console is closed and its log subscriber is registered
- **WHEN** engine code emits a warning through `FURYW` and the user opens the console
- **THEN** the warning appears in the recent-output region
- **AND** it remains present in its other configured log destinations

#### Scenario: Editor captures startup diagnostics

- **WHEN** settings loading or Lua `on_init` emits an engine log message before editor ImGui initialization
- **THEN** the editor Console ring retains that message for display

#### Scenario: Command response is not duplicated

- **WHEN** an interactive native command returns one success message
- **THEN** that response is appended once through the core log fan-out
- **AND** no second direct console-only copy is emitted

#### Scenario: Editor console focuses existing log input

- **WHEN** the user presses grave-accent in `furye`
- **THEN** the existing Console window is visible and its command input receives keyboard focus
- **AND** no developer console overlay is created

#### Scenario: Fuzzy suggestion accepts keyboard and mouse selection

- **WHEN** the user types a subsequence matching a registered command in either console input
- **THEN** ranked matching commands are displayed
- **AND** arrow+Enter or a mouse click inserts the selected command and preserves input focus

#### Scenario: Console closes without stealing gameplay input

- **WHEN** the user presses Escape
- **THEN** the overlay closes
- **AND** subsequent keyboard input returns to the game

#### Scenario: Headless command execution

- **WHEN** a Lua test calls `Console.Execute("r.csm.split 3")`
- **THEN** the native dispatcher applies and returns the same result as overlay input
- **AND** no GUI context is required

### Requirement: Console changes SHALL apply at explicit frame safe points

Overlay-submitted commands SHALL be queued and drained on the game thread before frame gather. Accessors SHALL update scene/pipeline state before its values are copied into the frame packet. Render-resource work SHALL use the existing render-thread dispatch path. Console-owned values SHALL NOT introduce unsynchronized direct reads from the render thread.

#### Scenario: Render-threaded CSM update

- **WHEN** render threading is enabled and the user enters `r.csm.split 3`
- **THEN** the next gathered frame uses three cascades
- **AND** no game-thread/render-thread data race is introduced

### Requirement: Rendering and debug features SHALL expose live console controls

The registry SHALL provide `r.csm`, `r.csm.split` (1..4 active cascades), `r.csm.splitBlend` (0..1), `r.csm.mapSize`, `r.csm.far`, `r.hdr`, `r.clustered`, `r.clusterLod`, `r.clusterLod.error`, `r.visibility`, `r.visibility.threshold`, and `r.vegetation.prez`. It SHALL also expose the existing light/mesh/custom/octree bounds, LOD debug color, and editor grid switches through shared setters used by their UI controls.

Postprocess coverage SHALL include `r.effect <name> [0|1]` to get/set a named chain effect and `r.effect.param <name> <uniform> <value>` to tune a registered effect uniform. Console changes SHALL affect the active session without implicitly saving the scene.

#### Scenario: Select three cascades

- **WHEN** a scene uses CSM and the user enters `r.csm.split 3`
- **THEN** subsequent shadow rendering and cascade selection use exactly three active cascades
- **AND** the stored four-split capacity remains only an upper bound

#### Scenario: Toggle a postprocess effect

- **WHEN** the active chain contains FXAA and the user enters `r.effect FXAA 0`
- **THEN** subsequent frames skip FXAA
- **AND** entering `r.effect FXAA` reports disabled

#### Scenario: UI and console share state

- **WHEN** the user changes a debug switch through the console and then opens its existing editor control
- **THEN** the control reflects the console-selected value

### Requirement: Streaming SHALL expose runtime controls and diagnostics actions

The registry SHALL cover streaming enable/disable, pause/resume, force-full-detail, shared/separate pool sizes, promotion/eviction thresholds, dwell, hidden grace, and flush. Live enable/disable SHALL reconfigure streaming through `AssetStreamingRuntime::Configure` at the game-thread safe point. Pool changes SHALL use the eviction-aware resize path. Invalid reconfiguration SHALL leave the previous working configuration active and report the error.

#### Scenario: Disable and re-enable streaming live

- **WHEN** streaming is active and the user disables then re-enables it through the console
- **THEN** workers are safely torn down and recreated through the runtime configuration path
- **AND** subsequent loading follows the selected synchronous or streamed behavior

#### Scenario: Flush through the console

- **WHEN** streaming work is pending and the user invokes the flush command
- **THEN** the existing flush/idle semantics run
- **AND** completion is reported without terminating the process

### Requirement: Adaptive-probe GI SHALL expose non-serializing runtime overrides

The registry SHALL provide a global `r.gi` gate plus `r.gi.skyOcclusion` and `r.gi.debug` overrides. These values SHALL affect volume gather and shading for subsequent frames without rewriting scene components or bake settings. Bake-only parameters SHALL NOT be presented as live rendering variables.

#### Scenario: Disable GI without editing the scene

- **WHEN** a scene contains baked adaptive probe volumes and the user enters `r.gi 0`
- **THEN** subsequent frames exclude probe GI
- **AND** the saved volume components and bake data are unchanged

### Requirement: The build SHALL generate deterministic checked-in console documentation

A process-level `--console-doc <path>` mode SHALL emit Markdown from static registry metadata without creating a window. The document SHALL contain name, kind, group, type, default, help, and flags for every registered variable and command, including generic command argument patterns. It SHALL NOT contain current scene-dependent values. The existing post-build documentation flow SHALL regenerate `docs/CONSOLE_API.md`, and the file SHALL be checked in.

#### Scenario: Documentation generation is headless and deterministic

- **WHEN** the documentation command runs twice in the same build on a machine without a display
- **THEN** both invocations succeed without creating a window
- **AND** the generated files are byte-identical

#### Scenario: New registration appears in documentation

- **WHEN** a developer adds a registry entry with compact help and rebuilds
- **THEN** `docs/CONSOLE_API.md` contains that entry in its sorted group

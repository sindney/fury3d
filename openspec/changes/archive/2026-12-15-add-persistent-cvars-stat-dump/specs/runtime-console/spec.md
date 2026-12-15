## MODIFIED Requirements

### Requirement: Console execution SHALL follow UE-style get, set, help, and command semantics

The dispatcher SHALL implement `name` as get, `name value` as set-and-echo, `name ?` and `help name` as help, and `command args...` as action execution. Help output SHALL include name, kind, group, type where applicable, default, current value where available, compact description, and flags.

Registered commands MAY contain spaces. The dispatcher SHALL resolve the longest registered command-name prefix before treating remaining tokens as arguments, so `stat streaming` and `dump memory` are individual registry commands rather than hidden subcommands. Help, completion, and listing SHALL preserve the full multi-word command name.

The supported set-source priorities SHALL be constructor, settings, Lua startup options, environment, command line, code, and console, in ascending order. Lower-priority writes SHALL be rejected, and a programmatic set-with-current-priority operation SHALL preserve the current source. The Lua startup source SHALL be reserved for `Engine.run` startup options; arbitrary runtime Lua execution SHALL NOT gain that source. Unknown native input SHALL return `Unhandled`. The existing editor Console SHALL attempt native dispatch before falling back to its Lua command handler; the game `~` overlay SHALL NOT evaluate fallback Lua.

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

- **GIVEN** JSON selects a startup value and a Lua `Engine.run` option selects another
- **WHEN** neither environment nor command line overrides that value
- **THEN** the Lua startup value wins over settings
- **AND** a later environment or command-line value wins over Lua according to the documented priority

#### Scenario: Unknown editor input retains Lua compatibility

- **WHEN** the native dispatcher returns `Unhandled` for text entered in the existing editor Console
- **THEN** the registered Lua command handler receives the text
- **AND** the same text entered in the game `~` overlay reports an unknown command without evaluating Lua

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

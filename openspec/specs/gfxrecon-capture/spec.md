# gfxrecon-capture Specification

## Purpose

Opt-in gfxrecon-gui integration for replayable API captures: pinned hash-verified prebuilt tool acquisition and discovery, a documented startup wrapper that launches an instrumented `fury`/`furye` capture session, the desktop JSONL capture client and `gpucapture` commands, the supported host/backend capture matrix, and the conditional editor Capture button with folder and gfxrecon-gui result actions.

## Requirements

### Requirement: The build SHALL acquire pinned hash-verified gfxrecon tools

The build SHALL use gfxrecon-gui v0.1.3 prebuilt archives for macOS arm64 and Windows x64 through the shared pinned-archive download mechanism. The expected archive SHA-256 SHALL be `9cc2974e769740656220c0bb12f889c459932aa4d8cc6cf58425f4bfb7945366` on macOS arm64 and `53150bfef74c9948b2a8ca1d6d6fa1186a58ff4d680bf097dd5bbbbab8ea2155` on Windows x64. Downloaded payloads SHALL NOT be committed. The CLI and GUI bundle SHALL be staged with the executable tools, and explicit home/CLI/GUI path overrides SHALL be supported.

Tool discovery SHALL validate `doctor desktop` before starting a session. Normal engine startup SHALL NOT download, spawn, or initialize gfxrecon.

#### Scenario: Archive integrity mismatch is rejected

- **WHEN** a downloaded archive does not match its platform SHA-256
- **THEN** extraction and installation fail with an actionable error
- **AND** no partial payload is treated as ready

#### Scenario: Unsupported host API is explicit

- **WHEN** desktop capabilities are queried on macOS for Vulkan
- **THEN** the integration reports `unsupported_platform`
- **AND** it does not show an armed Vulkan capture action

### Requirement: Capture instrumentation SHALL be opt-in at process launch

The repository SHALL provide a documented `gfxrecon_session.py` startup wrapper that launches `fury` or `furye` through `gfxrecon-cli capture desktop`. The wrapper SHALL allocate a fresh session directory, configure an isolated tool-settings directory, set `FURY_GPU_CAPTURE_SESSION` for the controller and child, pass literal argument arrays without shell interpolation, omit `--close-app`, and tee controller JSONL to `<session>/events.jsonl`.

Without that launch wrapper, the engine SHALL NOT load a capture layer or run a capture controller. The `~` console SHALL remain available, but capture commands SHALL report how to relaunch with capture enabled.

#### Scenario: Ordinary launch has no capture overhead

- **WHEN** `fury` or `furye` starts normally
- **THEN** no gfxrecon controller or capture-layer environment is installed by Fury
- **AND** the Capture toolbar button is absent

#### Scenario: Armed launch advertises session control

- **WHEN** a compatible app starts through the wrapper
- **THEN** the app receives the absolute session path
- **AND** the controller's `armed` event enables capture actions

### Requirement: The capture client SHALL implement the desktop JSONL protocol

The engine capture client SHALL incrementally read `events.jsonl`, track `armed`, `recording`, `capture_complete`, `capture_failed`, and `session_ended`, and expose status to console and editor UI. `gpucapture [request-id]` SHALL generate a unique valid ID when omitted, write a closed temporary request file, and atomically rename it into the advertised requests inbox. IDs SHALL be unique per session. Completion SHALL be matched by request ID and SHALL validate the absolute capture path, nonempty trace, frame range, and, for OpenGL traces, the adjacent asset directory before reporting success.

`gpucapture.status` SHALL print current state and the latest artifact or error. `gpucapture.stop` SHALL create the advertised stop file without closing Fury. `gpucapture.open [path]` SHALL open a completed or explicitly named capture in the GUI.

#### Scenario: Two captures in one process

- **WHEN** an armed OpenGL session receives two unique capture requests sequentially
- **THEN** each produces a separate finalized trace with the launch-selected frame count
- **AND** Fury continues presenting after each capture and after the controller stops

#### Scenario: Vulkan completion needs no companion assets

- **WHEN** an armed Windows Vulkan session reports `capture_complete` for a `.gfxr` capture
- **THEN** the client validates the capture file and frame range and reports success
- **AND** a missing `<capture>.assets` directory does not fail the capture

#### Scenario: Request publication is atomic

- **WHEN** the engine submits a capture request
- **THEN** the controller sees only a closed `<request-id>.json` file after rename
- **AND** temporary files with other extensions are not treated as requests

#### Scenario: Capture without an armed session

- **WHEN** the user enters `gpucapture` in an ordinary launch
- **THEN** no request file or trace is created
- **AND** the output prints the startup wrapper command and explains that capture cannot attach retroactively

### Requirement: Capture SHALL support the verified host and backend matrix

Desktop OpenGL sessions SHALL support repeated bounded captures on macOS arm64 and Windows x64. Desktop Vulkan sessions SHALL support repeated bounded captures on Windows x64. Captures SHALL retain the startup/resource history required for frame and selected-draw replay. Unsupported combinations, missing tools, wrapper failure, timeout, or incomplete artifacts SHALL produce distinct errors rather than a successful capture result.

#### Scenario: macOS OpenGL trace replays a frame

- **WHEN** a completed macOS OpenGL Fury capture is passed to `replay opengl --frame 2`
- **THEN** replay succeeds and returns a rendered PNG

#### Scenario: Selected draw replay includes resources

- **WHEN** a valid draw execution from a completed OpenGL capture is replayed
- **THEN** the result identifies the draw and frame
- **AND** it returns the draw image and available pipeline/resource data

### Requirement: The editor SHALL show a conditional Capture button before Play

The editor menu bar SHALL place a Capture button immediately before the existing Play button only while a compatible capture session is armed. Clicking Capture SHALL invoke the same request path as `gpucapture`. While a request is active, the control SHALL show its state and reject duplicate submission. Completion or failure SHALL NOT change the existing Play behavior or close the editor/runtime.

#### Scenario: Capture button follows armed state

- **WHEN** an armed session is active
- **THEN** Capture appears directly before Play
- **WHEN** the session ends or the editor was launched normally
- **THEN** Capture is absent and Play remains in its documented behavior

#### Scenario: Repeated clicks do not duplicate a request

- **WHEN** the user clicks Capture while an earlier request is recording or finalizing
- **THEN** only the original request ID is active
- **AND** no additional request file is published

### Requirement: Successful editor capture SHALL offer folder and GUI actions

A successful editor capture SHALL open a result dialog containing the capture path and Open Folder, Open in gfxrecon-gui, and Close actions. Open Folder SHALL reveal the trace in the platform file manager. Open in gfxrecon-gui SHALL launch the staged or overridden GUI with `--open <absolute-capture-path>` and the managed settings directory. The GUI SHALL open `.trace` and `.gfxr` captures after initialization. Failure to launch either action SHALL leave the dialog available and show an actionable error. Runtime-only completion SHALL log the path and equivalent open command.

#### Scenario: Open captured Fury trace

- **WHEN** the user chooses Open in gfxrecon-gui for a completed `.trace`
- **THEN** the GUI starts with that trace open
- **AND** its adjacent assets remain available for indexing and replay

#### Scenario: Capture failure preserves diagnostics

- **WHEN** the controller emits `capture_failed`
- **THEN** the result UI shows the request ID and controller error
- **AND** no successful Open action is offered for an incomplete artifact

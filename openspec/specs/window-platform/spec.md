# window-platform Specification

## Purpose

Backend-neutral native window abstraction: canonical window descriptions, events, and input identifiers, GPU and non-GPU window creation, size/DPI and native-handle descriptors, OpenGL context ownership, deterministic SFML/SDL selection, and dual-backend validation.

## Requirements

### Requirement: Engine window boundaries SHALL use backend-neutral platform types

The engine, editor, UI, and RHI SHALL consume a `WindowPlatform` interface and backend-neutral window descriptions, events, key/button identifiers, size/DPI values, and native-handle descriptors. Public engine boundaries SHALL NOT expose `sf::Window`, `sf::WindowBase`, `sf::Event`, SDL types, or native OS event structures. Backend-specific types SHALL remain inside their adapter translation units.

#### Scenario: SDL event reaches an engine consumer

- **WHEN** the SDL adapter delivers a key, mouse, text, focus, or resize event
- **THEN** the engine receives the corresponding platform event and no SDL type appears in the consumer's API

#### Scenario: RHI receives a native surface without a window-library dependency

- **WHEN** a non-OpenGL RHI creates a surface
- **THEN** it consumes a backend-neutral native-handle descriptor and does not include SFML or SDL headers

### Requirement: The platform interface SHALL support GPU and non-GPU window creation

A window backend SHALL create a window with either no graphics context or an OpenGL core context negotiated from 4.6 down to 3.3. Non-GL windows SHALL support Vulkan, Metal, and future WebGPU surfaces without creating a dormant OpenGL context. Window creation failures SHALL identify the requested backend and graphics mode.

#### Scenario: Non-GL window has no OpenGL context

- **WHEN** the engine starts with a non-OpenGL RHI
- **THEN** the active window backend creates a non-GL window and the native RHI owns its surface

#### Scenario: OpenGL negotiation preserves the baseline

- **WHEN** a 4.3 or newer context is unavailable
- **THEN** the backend negotiates the highest available supported version down to 3.3 and reports compute capabilities accordingly

### Requirement: Platform events SHALL preserve established input and focus semantics

Backends SHALL translate key/button down and up, cursor motion, precise and discrete wheel movement, Unicode text, resize, focus loss/gain, and close requests into one canonical event model. Invalid or unknown keys SHALL NOT index input arrays. Focus transitions SHALL clear transient state and seed cursor position as required by `platform-input`.

#### Scenario: Focus round trip cannot leave a held key stuck

- **WHEN** the window loses focus while a key is held and later regains focus
- **THEN** held key/button state is reset and one cursor seed is emitted on focus gain

#### Scenario: Unicode input is preserved

- **WHEN** a user enters text through the active native backend
- **THEN** RmlUi and other consumers receive the same Unicode code points regardless of the originating backend

### Requirement: The interface SHALL expose size, scale, and native handles without render-thread OS calls

The interface SHALL distinguish logical window size, drawable pixel size, and display scale where the host exposes them. Game-thread event handling SHALL snapshot values needed by rendering. RHI surface code SHALL consume native window/view handles without calling window-library or AppKit methods from the render thread.

#### Scenario: Resize updates the drawable correctly

- **WHEN** a resize or display-scale change is pumped on the game thread
- **THEN** the next frame receives consistent logical and drawable dimensions and the active RHI resizes its surface

### Requirement: OpenGL context operations SHALL preserve thread ownership

The OpenGL portion of the interface SHALL provide context activation/deactivation, procedure loading, vertical sync, and presentation. Context handoff SHALL support the existing render-thread lifecycle and return ownership to the main thread before teardown.

#### Scenario: Render-thread start and stop

- **WHEN** rendering starts and stops with threading enabled
- **THEN** the context is current on exactly one thread at a time under both SFML and SDL

### Requirement: Headless input initialization SHALL not require a window backend instance

Headless `fury exec` and native test paths SHALL use a null input adapter or disconnected defaults that initialize keyboard, mouse, and joystick state without creating a native window. Disconnected joystick queries SHALL retain their existing safe behavior.

#### Scenario: Headless joystick smoke

- **WHEN** a headless Lua test queries input and joystick state with no window
- **THEN** all disconnected defaults are valid and no SFML or SDL window/library initialization is required

### Requirement: Native window backend selection SHALL be deterministic

Native startup SHALL resolve `--window=sfml|sdl`, then `FURY_WINDOW`, then the build default. SFML SHALL remain the default. Unknown, unsupported, or compiled-out values SHALL log a clear error and use SFML when available; selection SHALL NOT change at runtime.

#### Scenario: CLI selects SDL

- **WHEN** a supported native binary starts with `--window=sdl`
- **THEN** the log names SDL as the active window backend and all windows/events use it for that launch

#### Scenario: Unknown backend is visible

- **WHEN** startup receives `--window=unknown`
- **THEN** a warning names the unsupported value and the active fallback backend

### Requirement: SFML SHALL remain a behavior-preserving backend

Existing SFML window creation, GL negotiation, event behavior, native surface bridges, and default selection SHALL move behind the interface without changing game-facing input, rendering output, or saved project formats.

#### Scenario: Default launch matches the prior SFML path

- **WHEN** no window option is supplied
- **THEN** SFML is selected and the existing native runtime/editor suites produce equivalent results

### Requirement: Native validation SHALL exercise both backends

Automated tests SHALL cover event translation without a physical window, OpenGL runtime rendering with both backends, non-GL surface creation with both backends where supported, and render-thread shutdown. Interactive acceptance SHALL verify editor text entry, focus, resize, and RmlUi input with SDL.

#### Scenario: SDL is not a compile-only backend

- **WHEN** native acceptance runs
- **THEN** SDL boots and renders the canonical OpenGL scene and at least one supported non-GL RHI scene, with semantic and screenshot checks

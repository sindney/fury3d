# platform-input

## Purpose

Cross-platform input-layer correctness for the editor. Bounds-checks SFML key events to prevent out-of-bounds writes, bootstraps and re-seeds the focus state so the first user click after launch routes to the editor's hit-tests, and provides a transient-state reset helper for focus round trips.

## Requirements

### Requirement: `InputUtil` SHALL expose a `ResetTransientInputState()` helper

`InputUtil::ResetTransientInputState()` SHALL zero every entry of `m_KeyDown`, every entry of `m_MouseDown`, `m_MouseWheel`, and `m_MousePosition`. The helper is called by `Engine::HandleEvent` on `FocusLost` (to drop held-key/button state that SFML may have failed to deliver while unfocused) and on `FocusGained` (before seeding the cursor position). It is also exposed for callers that need to reset input state without a focus event.

#### Scenario: ResetTransientInputState clears held input

- **WHEN** the engine calls `InputUtil::ResetTransientInputState()`
- **THEN** every entry of `m_KeyDown` is `false`
- **AND** every entry of `m_MouseDown` is `false`
- **AND** `m_MouseWheel` is `0.0f`
- **AND** `m_MousePosition` is reset to `(0, 0)`

### Requirement: The engine SHALL bounds-check `sf::Event::KeyPressed` and `KeyReleased` codes to prevent out-of-bounds writes (Windows-specific)

Each window adapter SHALL validate native key codes before translating them to canonical key identifiers. `Engine::HandleEvent` SHALL reject canonical `Unknown` keys and any value outside the engine's valid key range before indexing `m_KeyDown`. The SFML adapter SHALL retain the existing Win32 rejection of `sf::Keyboard::Key::Unknown` and values outside `[0, sf::Keyboard::KeyCount)`, including IME-generated `VK_PROCESSKEY` and `VK_KANJI` cases; other backends SHALL apply equivalent validation to their native values.

The check SHALL be the first key-down/key-up handling step and SHALL use platform/key types from the window-platform interface rather than exposing native event structures to engine consumers. Rejection SHALL be silent per event. The engine SHALL emit at most one `FURYW << "rejected N invalid KeyPressed events this frame"` summary at end-of-frame when invalid keys were dropped.

#### Scenario: Unknown key code is rejected

- **WHEN** the active backend receives an unknown native key code
- **THEN** no write to `m_KeyDown` occurs
- **AND** no `OnKeyDown` signal is emitted
- **AND** no `FURYW` log line is emitted for that single event

#### Scenario: Out-of-range key code is rejected

- **WHEN** a backend receives a key code outside its valid mapping range
- **THEN** no write to `m_KeyDown` occurs
- **AND** no `OnKeyDown` signal is emitted

#### Scenario: Valid key code is processed normally

- **WHEN** the engine receives the canonical W key
- **THEN** `m_KeyDown` for W is set to `true`
- **AND** `OnKeyDown` fires with the same canonical key

#### Scenario: Chinese IME active no longer corrupts memory

- **WHEN** a user has a Chinese IME active
- **AND** presses WASD on Windows through either native backend
- **THEN** no out-of-bounds write occurs
- **AND** the editor does not crash

### Requirement: The engine SHALL seed the mouse position on `FocusGained` so the first click is accurate

When the canonical event stream reports focus gained, or the SFML adapter reports the macOS mouse-enter path associated with native dialog dismissal, the engine SHALL:

1. Read the current cursor position through the active window backend and write it to `InputUtil::m_MousePosition`.
2. Call `InputUtil::ResetTransientInputState()` to drop stale key/button state.
3. Emit a synthetic `OnMouseMove(mx, my)` signal with the seeded coordinates.
4. Emit `InputUtil::OnWindowFocus->Emit(true)`.

The seed SHALL fire exactly once per focus-gain transition, NOT on every focus event. The macOS dialog-dismissal mouse-enter compatibility behavior SHALL remain inside the SFML adapter; other adapters SHALL provide the equivalent focus/cursor semantics when their native event model requires it.

#### Scenario: First focus after launch seeds the cursor

- **WHEN** the engine window first receives focus gained
- **THEN** `InputUtil::m_MousePosition` equals the active backend's current cursor position
- **AND** one `OnMouseMove` is emitted with that position
- **AND** `OnWindowFocus(true)` is emitted

#### Scenario: Subsequent focus-gains do not re-seed

- **WHEN** the engine loses focus and regains it 10 seconds later
- **THEN** exactly one seed-and-emit cycle happens for that transition

#### Scenario: macOS open dialog dismissal seeds the cursor

- **WHEN** the user dismisses the native open dialog
- **AND** the active backend reports the corresponding mouse-enter/focus path
- **THEN** `InputUtil::m_MousePosition` is updated to the cursor position at that moment
- **AND** one `OnMouseMove` is emitted

#### Scenario: Held keys are dropped on focus gain

- **WHEN** the engine regains focus
- **AND** the native backend did not deliver release events for a key held before focus was lost
- **THEN** `InputUtil::ResetTransientInputState()` clears the stale `m_KeyDown` state
- **AND** the `OnMouseMove` emission is the only post-focus-gain event besides `OnWindowFocus(true)`

### Requirement: The engine SHALL bootstrap the focus state at `Engine::Initialize` from `window.hasFocus()`

`Engine::Initialize` SHALL query the active window backend's focus state after window and `InputUtil` initialization. If focused, it SHALL set `InputUtil::m_WindowFocused = true` and emit `InputUtil::OnWindowFocus->Emit(true)` exactly once. If not focused, the existing `false` default SHALL remain and no signal SHALL be emitted until a later focus-gain event.

The bootstrap SHALL run once per process on every platform/backend. Subsequent focus transitions SHALL use the canonical focus-event path. This preserves the existing Windows workaround for windows created already focused and the Lua drag gate that reads `input:GetWindowFocused()`.

#### Scenario: Window created with focus boots focused

- **WHEN** a native window is created already focused through either backend
- **THEN** the active backend reports focused at the end of `Engine::Initialize`
- **AND** `InputUtil::m_WindowFocused` is `true`
- **AND** `InputUtil::OnWindowFocus->Emit(true)` has fired exactly once before `Engine::Run`
- **AND** the first user mouse-drag interaction works without a focus transition

#### Scenario: Window created without focus stays unfocused

- **WHEN** the engine is launched without foreground focus
- **THEN** the active backend reports not focused at the end of `Engine::Initialize`
- **AND** `InputUtil::m_WindowFocused` remains `false`
- **AND** no `OnWindowFocus(true)` signal is emitted during initialization
- **AND** canonical focus handling owns the later transition

#### Scenario: After dialog dismissal, bootstrap state survives

- **WHEN** a user opens a native file dialog and dismisses it
- **AND** no new focus-gained event is delivered
- **THEN** `InputUtil::m_WindowFocused` remains whatever it was before the dialog opened
- **NOTE**: initialization bootstrap remains one-shot; the focus-seed path handles subsequent focus recovery

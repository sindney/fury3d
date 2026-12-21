# game-ui delta

## MODIFIED Requirements

### Requirement: SFML input SHALL be forwarded to the UI with capture gating

Canonical window-platform events SHALL be forwarded to the RmlUi context at the existing `Engine.cpp HandleEvent` choke point (mouse move/button/wheel, key down/up, text input as Unicode), independent of whether SFML or SDL produced them. The engine SHALL expose `GameUI.WantCaptureMouse()` and `GameUI.WantCaptureKeyboard()` (C++ and Lua) so game code can gate world input behind UI, mirroring the existing `Gui` capture API. Native event-library types SHALL NOT cross the GameUI boundary.

#### Scenario: Click on a UI button

- **WHEN** the user clicks on a visible button element through either native window backend
- **THEN** the click is forwarded to the context, the button's click event fires
- **AND** `WantCaptureMouse()` reports the UI wants the mouse so the game does not also process the click

#### Scenario: Click outside the UI

- **WHEN** the user clicks where no UI element is present
- **THEN** the context reports the event unhandled
- **AND** game input proceeds normally

#### Scenario: Text input into a UI field

- **WHEN** an input element has focus and the user types
- **THEN** canonical Unicode text reaches the context and the element's text updates identically under SFML and SDL

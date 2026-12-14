## ADDED Requirements

### Requirement: The menu bar SHALL place conditional GPU capture before Play

When the `gfxrecon-capture` capability reports an armed compatible session, the editor menu bar SHALL show a Capture button immediately before Play. The button SHALL use the same capture state machine as `gpucapture`, display active progress, prevent duplicate requests, and open the capture result dialog on completion. Its visibility or use SHALL NOT change Play's scene serialization, child-process arguments, F5 shortcut, or detached lifetime behavior.

#### Scenario: Capture and Play remain independent

- **GIVEN** an armed capture session and a loaded scene
- **WHEN** the user completes a capture and then clicks Play
- **THEN** the capture result remains available
- **AND** Play writes the usual temporary scene and launches ordinary `fury Player.lua <temp scene>` without capture instrumentation unless explicitly requested through the capture wrapper

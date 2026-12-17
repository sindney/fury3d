## MODIFIED Requirements

### Requirement: Grid visibility SHALL be user-toggleable and persisted

The Viewport debug menu SHALL expose the **Show Grid** toggle. The grid SHALL default to on. The toggle SHALL persist the `r.debug.grid` editor-layer value under `[FuryEditor][Editor]` in `imgui.ini` and set `PipelineSwitch::EDITOR_GRID` on the active pipeline. Changes SHALL take effect on the next rendered frame and survive scene loads and editor restarts.

#### Scenario: Toggle persists across runs

- **WHEN** the user turns the grid off in the Viewport debug menu and restarts the editor
- **THEN** the grid starts hidden and **Show Grid** is unchecked

#### Scenario: Default is visible

- **WHEN** the editor starts without a grid preference
- **THEN** the grid renders and **Show Grid** is checked

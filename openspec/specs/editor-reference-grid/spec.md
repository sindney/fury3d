# editor-reference-grid

## Purpose

Editor-only infinite reference grid rendered on the world XZ plane as a screen-space pass over the final scene color. Provides spatial grounding for scene authoring without imposing a fixed-size ground quad.
## Requirements
### Requirement: The editor viewport SHALL render a toggleable infinite reference grid

The editor SHALL render a reference grid on the world XZ plane (Y = 0) in the Viewport window, implemented as a screen-space pass over the final scene color: world position reconstructed from the scene's depth, grid lines emitted with derivative-based (`fwidth`) anti-aliasing, alpha-blended over the scene. The pass SHALL NOT write depth and SHALL NOT disturb subsequent passes (gizmo, selection outlines, joint overlays, editor UI). The grid SHALL extend to the horizon (distance-faded) rather than being a fixed-size quad, and SHALL remain visible regardless of scene content or camera position.

#### Scenario: Grid renders over an empty scene

- **GIVEN** the grid toggle is on and the active scene is empty
- **WHEN** the Viewport renders
- **THEN** grid lines on the XZ plane are visible, fading with distance

#### Scenario: Grid respects scene depth

- **GIVEN** the grid toggle is on and a cube sits on the XZ plane
- **WHEN** the camera looks at the cube from above
- **THEN** grid lines are occluded by the cube's faces (no grid bleeding through geometry)

### Requirement: Grid visibility SHALL be user-toggleable and persisted

The Viewport debug menu SHALL expose the **Show Grid** toggle. The grid SHALL default to on. The toggle SHALL persist the `r.debug.grid` editor-layer value under `[FuryEditor][Editor]` in `imgui.ini` and set `PipelineSwitch::EDITOR_GRID` on the active pipeline. Changes SHALL take effect on the next rendered frame and survive scene loads and editor restarts.

#### Scenario: Toggle persists across runs

- **WHEN** the user turns the grid off in the Viewport debug menu and restarts the editor
- **THEN** the grid starts hidden and **Show Grid** is unchecked

#### Scenario: Default is visible

- **WHEN** the editor starts without a grid preference
- **THEN** the grid renders and **Show Grid** is checked

## RENAMED Requirements

- FROM: `### Requirement: The editor SHALL ship a Settings window with Editor, Import, and Engine sections`
- TO: `### Requirement: The editor SHALL ship one Settings window with a tree sidebar separating Project and Editor settings`

## MODIFIED Requirements

### Requirement: The editor SHALL ship one Settings window with a tree sidebar separating Project and Editor settings

The Settings window SHALL be hidden by default and is opened via `File → Settings`. It SHALL show a tree sidebar with two roots, **Project** and **Editor**, whose children are setting categories, and a detail pane that renders the selected category. The sidebar and detail pane SHALL be separated by a draggable splitter. Each detail page SHALL group its controls under collapsible feature headings. The window SHALL NOT mix editor settings with scene settings.

**Project** categories edit the open scene (see `scene-config`). **Render** has **Lighting** for HDR, clustered lighting and adaptive probe GI, **Geometry** for cluster LOD and the visibility buffer, **Shadows** for cascaded shadows and their tuning, and **Postprocess** for the chain editor (see `project-render-settings`). **Engine** groups streaming options under **Streaming** and the RHI backend, render thread and Tracy under **Runtime**.

**Editor** has a **Misc** category with **Appearance** for the theme combo, **Import** for import flags (`auto_focus`, `auto_default_sun`, `auto_scale_detect`, `normals_smooth`, `optimize_mesh`), and **Camera and Snap** for project-supplied camera controls and gizmo snapping. The theme combo SHALL list all registered themes and apply the selected style immediately. The camera controls SHALL show the supplied settings or a placeholder when none are registered.

The Viewport debug menu SHALL expose the grid and GI debug controls (see `editor-reference-grid`). The Console toolbar SHALL expose the log filter. Cluster stats SHALL be available through `dump cluster`.

The selected theme SHALL be persisted via an ImGui custom settings handler (`ImGui::AddSettingsHandler`) so it ends up in the same `imgui.ini` file as window layout / open-state. On startup the editor SHALL apply the persisted theme before rendering any window.

#### Scenario: Settings window opens via File menu

- **WHEN** the user clicks `File → Settings`
- **THEN** the Settings window becomes visible (floating, by default)
- **AND** clicking it again toggles it closed

#### Scenario: Sidebar separates Project and Editor

- **WHEN** the Settings window opens
- **THEN** the sidebar shows the Project and Editor roots with their categories
- **AND** selecting a category renders only that category's rows in the detail pane

#### Scenario: Sections collapse in the detail pane

- **WHEN** the user selects Project > Render and collapses Shadows
- **THEN** the Shadows heading stays visible and its controls are hidden
- **AND** the other Render sections keep their current state

#### Scenario: Themes section applies styles immediately

- **WHEN** the user selects `Forest Green` from the theme combo under Editor > Misc
- **THEN** the next frame's UI uses the Forest Green palette (`ImGuiCol_WindowBg ≈ {0.06,0.09,0.06,1.0}`)
- **AND** the selection is stored in `imgui.ini`

#### Scenario: Theme persists across restart

- **WHEN** the user picks `Dracula` and restarts the engine
- **THEN** the next launch starts up rendered with the Dracula palette before any window draws

#### Scenario: Categories do not mix settings

- **WHEN** the user selects a Project category
- **THEN** no theme, import, camera or snap row is shown
- **AND** Editor categories show no scene setting

## ADDED Requirements

### Requirement: Project Settings rows SHALL edit the scene config

The Project Settings rows for console variables SHALL read and write the open scene's config (see `scene-config`). Editing a row SHALL apply the value to the running session when the variable is runtime-capable and SHALL mark the scene dirty. Rows for startup-read-only variables whose scene value differs from the live value SHALL be disabled with a restart tooltip.

#### Scenario: Row edit dirties the scene

- **WHEN** the user toggles the CSM checkbox under Project > Render
- **THEN** the pipeline's CSM switch updates, the scene's config holds the new `r.csm` value, and the scene is marked dirty

#### Scenario: Rows follow the opened scene

- **WHEN** a scene whose config enables HDR is opened
- **THEN** the HDR row shows enabled without any editor setting being read

#### Scenario: Startup-read-only row is disabled on mismatch

- **WHEN** the open scene's config selects a render-thread mode other than the running one
- **THEN** the Render Thread row is disabled with a tooltip that says an editor restart is needed

### Requirement: Editor settings persistence SHALL cover editor settings only

The `[FuryEditor][Editor]` block in `imgui.ini` SHALL hold editor settings: theme, layout version, window visibility, import flags, camera controls, gizmo state, Content Browser state, and the editor's values for console variables that appear in the editor layer files. It SHALL NOT contain render-thread, RHI-backend or Tracy keys, and stale keys from earlier builds SHALL be ignored.

#### Scenario: Log filter persists as an editor setting

- **WHEN** the user changes the console log filter in the Console toolbar and restarts the editor
- **THEN** the filter is restored from `imgui.ini`

#### Scenario: Stale startup keys are ignored

- **WHEN** an `imgui.ini` from an earlier build contains `RenderThread=`, `RHI=` or `Tracy=` keys
- **THEN** startup ignores them and the config layers decide those values

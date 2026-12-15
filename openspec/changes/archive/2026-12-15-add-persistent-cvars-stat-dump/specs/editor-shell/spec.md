## MODIFIED Requirements

### Requirement: The editor SHALL ship a table-based Profiler with Perf, Streaming, and combined GBuffer/shadow debug

The standalone `Profiler`, `GBuffer`, and `Shadow Buffers` windows previously emitted by `Gui::ShowDefault` SHALL be consolidated into one editor-owned **Profiler** window with two tabs (`ImGui::BeginTabBar` + `BeginTabItem`) in this order:

- **Perf** - the existing FPS graph followed by a two-column Metric/Value table containing CPU/GPU memory, drawcall/triangle/mesh/skinned-mesh/light counts, camera position/rotation, the live per-LOD histogram, and the OcTree Spatial readout. Streaming controls and diagnostics SHALL NOT appear here. The Debug Overlay multi-select combo and LOD Debug Colors toggle remain in the Viewport toolbar, not this tab.
- **GBuffer** - the existing depth/normal/diffuse/light and current SSAO/SSR previews, followed by the shadow-debug section defined by `shadow-debug-per-light`. There SHALL NOT be a standalone Shadows tab.

Every scalar Perf row SHALL copy a stable `Metric: Value` string to the OS clipboard when clicked. Copied rows SHALL show brief non-modal feedback and SHALL NOT become editable controls.

Streaming summary metrics, pause/force-full-detail/flush controls, and per-asset residency listings SHALL NOT appear as a Profiler tab. Existing streaming CVars/commands provide controls, `stat streaming` provides live metrics, and `dump streaming` provides detailed snapshots.

The window SHALL be hidden by default and toggled from `Window -> Profiler`.

#### Scenario: Profiler window has two tabs

- **WHEN** the user clicks `Window -> Profiler`
- **THEN** a window titled `Profiler` is visible
- **AND** the window contains `Perf` and `GBuffer` tabs in that order
- **AND** no `Streaming` or `Shadows` tab is present

#### Scenario: Perf metrics use a table

- **WHEN** the Perf tab is visible
- **THEN** the FPS plot remains visible
- **AND** memory, renderer counters, camera values, LOD counts, and octree counters appear in aligned Metric/Value rows
- **AND** no streaming pool or streaming-asset controls appear in the tab

#### Scenario: Clicking a Perf row copies it

- **GIVEN** the Perf table contains a `DrawCall` row with value `42`
- **WHEN** the user clicks that row
- **THEN** the clipboard contains `DrawCall: 42`
- **AND** the row value and renderer state are unchanged

#### Scenario: Streaming diagnostics use shared runtime commands

- **WHEN** the user needs live streaming pool metrics or a detailed residency listing
- **THEN** `stat streaming` opens the shared live metric panel
- **AND** `dump streaming` writes the detailed snapshot through ordinary logging
- **AND** neither view is duplicated inside the Profiler

#### Scenario: GBuffer tab shows deferred targets and shadows

- **WHEN** the GBuffer tab is visible with deferred render targets and shadow-casting lights
- **THEN** the existing depth, normal, diffuse, and light previews render in the GBuffer section
- **AND** the shadow selector and selected light's live shadow texture render in the shadow section

#### Scenario: Shadow debug handles no casters

- **WHEN** the GBuffer tab is visible and the active scene has no shadow-casting lights
- **THEN** the GBuffer previews remain available
- **AND** the shadow section renders `(no shadow-casting lights)`

#### Scenario: Perf retains LOD debug without overlays

- **WHEN** the Perf tab is visible
- **THEN** the LOD histogram appears with the other metrics after the spatial counters
- **AND** no Debug Overlays combo is rendered in the tab

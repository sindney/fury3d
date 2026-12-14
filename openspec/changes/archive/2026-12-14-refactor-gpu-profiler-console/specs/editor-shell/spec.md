## RENAMED Requirements

- FROM: `### Requirement: The editor SHALL ship a Profiler window combining FPS, GBuffer, and shadow-buffer debug`
- TO: `### Requirement: The editor SHALL ship a table-based Profiler with Perf, Streaming, and combined GBuffer/shadow debug`

## MODIFIED Requirements

### Requirement: The editor SHALL ship a table-based Profiler with Perf, Streaming, and combined GBuffer/shadow debug

The standalone `Profiler`, `GBuffer`, and `Shadow Buffers` windows previously emitted by `Gui::ShowDefault` SHALL be consolidated into one editor-owned **Profiler** window with three tabs (`ImGui::BeginTabBar` + `BeginTabItem`) in this order:

- **Perf** - the existing FPS graph followed by a two-column Metric/Value table containing CPU/GPU memory, drawcall/triangle/mesh/skinned-mesh/light counts, camera position/rotation, the live per-LOD histogram, and the OcTree Spatial readout. Streaming controls and diagnostics SHALL NOT appear here. The Debug Overlay multi-select combo and LOD Debug Colors toggle remain in the Viewport toolbar, not this tab.
- **Streaming** - pause/resume, force-full-detail, and flush controls above texture/mesh pool-utilization progress bars, followed by a two-column summary table for texture/mesh pool, budget, transfer, promotion/eviction/failure, and stale-work metrics. A separate virtualized asset table SHALL list all reported streaming assets with type, name, residency/LOD, and byte counts rather than stopping at the former fixed display cap.
- **GBuffer** - the existing depth/normal/diffuse/light and current SSAO/SSR previews, followed by the shadow-debug section defined by `shadow-debug-per-light`. There SHALL NOT be a standalone Shadows tab.

Every scalar Perf and streaming-summary row SHALL copy a stable `Metric: Value` string to the OS clipboard when clicked. Every streaming-asset row SHALL copy its displayed fields in a stable tab-separated representation. Copied rows SHALL show brief non-modal feedback and SHALL NOT become editable controls.

The window SHALL be hidden by default and toggled from `Window -> Profiler`.

#### Scenario: Profiler window has three tabs

- **WHEN** the user clicks `Window -> Profiler`
- **THEN** a window titled `Profiler` is visible
- **AND** the window contains `Perf`, `Streaming`, and `GBuffer` tabs in that order
- **AND** no `Shadows` tab is present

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

#### Scenario: Streaming diagnostics use tables

- **WHEN** the Streaming tab is visible with active texture and mesh streaming
- **THEN** summary metrics and all reported assets appear in separate aligned tables
- **AND** pause, force-full-detail, and flush controls remain available above the tables

#### Scenario: Streaming asset rows copy their fields

- **WHEN** the user clicks a streaming texture row
- **THEN** the clipboard contains its displayed type, name, residency/LOD, and byte fields in stable column order
- **AND** no streaming operation is triggered by the copy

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

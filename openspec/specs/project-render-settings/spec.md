# project-render-settings

## Purpose

The per-scene `renderSettings` block: the single home for project-level render configuration (referenced pipeline, HDR/LDR mode, CSM, ordered postprocess chain). Persisted with the scene, seeded into the active pipeline on load, and edited in the Engine settings panel.
## Requirements
### Requirement: Settings window sections open collapsed by default

The Settings window `Render` and `Postprocess` sections (which host the render-settings widgets) SHALL start in their collapsed state on first appearance. Headers remain interactive; clicking a header toggles open/closed. See `editor-settings-collapsed-default` for the global behavior.

#### Scenario: Render sections start collapsed

- **WHEN** the Settings window first appears
- **THEN** the Render and Postprocess sections are collapsed and their headers can be expanded

### Requirement: Scene owns a per-project render settings block

A `Scene` SHALL persist a `renderSettings` block containing the referenced pipeline path, wind parameters, and an ordered postprocess chain. Engine-wide render settings (HDR/LDR mode, Cascaded Shadow Map enablement and tuning, clustered lighting, cluster LOD, visibility buffer, vegetation pre-z) SHALL live in the scene's sibling config file as CVars and SHALL NOT be fields of `renderSettings` (see `scene-config`). `renderSettings` SHALL NOT be stored on the Camera component or on individual nodes.

#### Scenario: Persisting render settings

- **WHEN** a scene with a postprocess chain and `r.hdr` = `"1"` in its config is saved and reloaded
- **THEN** the reloaded scene reports the same postprocess chain and HDR enabled

#### Scenario: Loading a scene without render settings

- **WHEN** a scene with no `renderSettings` block and no sibling config file is loaded
- **THEN** render settings default to an empty postprocess chain, and engine-wide settings hold their CVar defaults, and the scene loads successfully

### Requirement: Render settings seed the active pipeline on load

On scene load, the scene's sibling config file SHALL be applied to the scene-owned CVars, whose setters write scene render state and the active pipeline switches (HDR/LDR mode, CSM, clustered lighting, cluster LOD, visibility buffer, vegetation pre-z). The `renderSettings` block SHALL configure the referenced pipeline and the resolved postprocess chain. Seeded switches SHALL reach a pipeline created after the scene load through the existing render-settings apply step.

#### Scenario: Seeding CSM from settings

- **WHEN** a scene whose config has `r.csm` = `"1"` is loaded
- **THEN** the active pipeline's CSM switch is turned on

#### Scenario: Seeding HDR mode from settings

- **WHEN** a scene whose config has `r.hdr` = `"1"` is loaded
- **THEN** the active pipeline renders in HDR mode

#### Scenario: Pipeline created after the scene load

- **WHEN** a runtime script loads a scene with `r.clustered` = `"1"` and creates the pipeline afterwards
- **THEN** applying the scene's render settings to the new pipeline turns clustering on

### Requirement: Render settings hold an ordered postprocess chain

The `renderSettings` block SHALL maintain a list of postprocess entries, each referencing an effect by name with an independent enabled flag and an optional map of per-instance uniform overrides. Entry order in the file is retained for round-tripping but SHALL NOT define execution order — the pipeline applies effects in the engine-owned canonical order (stage, order, name; see postprocess-effects). An entry whose effect name cannot be resolved SHALL be retained but treated as disabled rather than aborting the load. Entries saved before this change (without a `uniforms` field) SHALL load with empty overrides, i.e. effect defaults.

#### Scenario: Saved order does not drive execution

- **WHEN** a scene's chain entries are stored as `[CRT, SSAO]`
- **THEN** the pipeline executes SSAO first (pre-tonemap stage) and CRT last regardless of file order

#### Scenario: Toggling a single effect

- **WHEN** an effect entry's enabled flag is set to false
- **THEN** that effect is skipped while the remaining enabled effects still apply in canonical order

#### Scenario: Unresolved effect name

- **WHEN** the chain references an effect name that is not registered
- **THEN** the scene still loads and that entry is skipped during rendering

#### Scenario: Uniform overrides round-trip

- **WHEN** a chain entry overrides `u_strength` to 2.5 and the scene is saved and reloaded
- **THEN** the reloaded entry reports the same override and the effect renders with strength 2.5

#### Scenario: Legacy entry without uniforms

- **WHEN** a scene saved before this change contains a chain entry with only `effect` and `enabled`
- **THEN** it loads with empty overrides and the effect renders with its descriptor defaults

### Requirement: Render settings are editable in the Engine settings panel

Project > Render in the Settings window SHALL expose the postprocess chain editor: every registered effect once, in canonical order with stage group labels (pre-tonemap / tonemap / post-tonemap), offering only an **Enabled** checkbox and an **Edit** button per effect — no add/remove/reorder UI. The tonemap-stage row SHALL display the HDR state and SHALL NOT be user-toggleable (tooltip explains it is automatic). Each **Edit** button SHALL open a per-effect settings dialog listing the effect's declared uniforms with type-appropriate widgets (scalar drag for float1, drag or color edit for float3/float4); edits write into the entry's uniform overrides (an entry is created on demand when the effect has none). Chain changes SHALL apply to the active pipeline and mark the scene dirty. The dialog SHALL offer a reset-to-defaults action that clears the entry's overrides. Saved entries that no longer resolve SHALL be shown flagged with a remove affordance. Engine-wide rows (HDR, CSM, clustered lighting, cluster LOD, visibility buffer) SHALL edit the scene's sibling config file instead of `renderSettings` (see `scene-config`).

#### Scenario: Toggling HDR in the settings panel

- **WHEN** the user toggles HDR/LDR in the Settings window
- **THEN** the active pipeline switches mode, the scene's config holds the new `r.hdr` value, and the scene is marked dirty

#### Scenario: Toggling CSM in the settings panel

- **WHEN** the user toggles CSM in the Settings window
- **THEN** the pipeline's CSM switch updates and the new `r.csm` value is persisted with the scene

#### Scenario: Toggling an effect in the settings panel

- **WHEN** the user checks or unchecks an effect's Enabled checkbox
- **THEN** the chain entry in `renderSettings` is created or updated and the scene is marked dirty

#### Scenario: Tonemap row is automatic

- **WHEN** HDR is enabled
- **THEN** the tonemap row shows as enabled and its checkbox is disabled

#### Scenario: Tuning an effect uniform via the Edit dialog

- **WHEN** the user clicks a chain entry's Edit button and changes a uniform value in the dialog
- **THEN** the entry's overrides update, the change is visible in the viewport on the next frame, and the scene is marked dirty

#### Scenario: Reset to defaults

- **WHEN** the user clicks reset-to-defaults in the Edit dialog
- **THEN** the entry's overrides are cleared and the effect renders with its descriptor defaults

### Requirement: Render settings SHALL hold CSM tuning parameters and own cascade split computation

CSM tuning SHALL be stored in the scene's sibling config file as the CVars `r.csm.mapSize` (per-cascade depth map resolution; only 512, 1024, 2048, and 4096 are accepted — other values are rejected — default 2048), `r.csm.far` (cascade range in cm; 0 = cover the camera's full far plane; default 20000), `r.csm.splitBlend` (0 = linear, 1 = logarithmic, in-between blends, clamped to [0, 1]; default 0.7), and `r.csm.split` (active cascade count, 1..4).
`RenderSettings::ComputeCsmSplits(nearPlane, cameraFar, outSplits4)` SHALL remain THE single source of the 4 cascade far distances: the shadow-map render and the light shader's cascade picker SHALL both derive their splits from it, and the cascade range SHALL never stretch past the camera's far plane. The Settings window SHALL expose the map-size combo, shadow-far drag and split-blend slider, writing the scene's config and marking the scene dirty on edit.

#### Scenario: Splits blend linear to logarithmic

- **WHEN** `r.csm.splitBlend` moves from 0 to 1
- **THEN** `ComputeCsmSplits` output interpolates between the linear and logarithmic split schemes

#### Scenario: Shadow far caps the cascade range

- **WHEN** `r.csm.far` is below the camera's far plane
- **THEN** the outermost cascade ends at `r.csm.far` rather than the camera far

#### Scenario: Scenes without tuning entries get the shipped defaults

- **WHEN** a scene whose config omits the CSM tuning names is loaded
- **THEN** map size / shadow far / split blend default to 2048 / 20000 / 0.7 and rendering is unchanged

#### Scenario: Edit CSM settings in the panel

- **WHEN** the user changes the CSM map size or split blend in the Settings window
- **THEN** the new values are written to the scene's config, the shadow maps rebuild at the new resolution, and the scene is marked dirty

### Requirement: Render settings SHALL persist and edit clustered-lighting enablement

Clustered-lighting enablement SHALL be stored in the scene's sibling config file as `r.clustered`, defaulting to `false` when absent. The Settings window SHALL expose a clustered-lighting checkbox that writes the config, updates the active pipeline, and marks the scene dirty. The saved value represents the user's request; the active pipeline SHALL independently resolve backend capability and fall back without rewriting the saved preference. The checkbox tooltip SHALL indicate when the requested mode is unavailable on the active backend.

#### Scenario: Clustered setting round-trips

- **WHEN** a scene whose config has `r.clustered` = `"1"` is saved and reloaded
- **THEN** the setting remains enabled and the active pipeline uses clustering if supported

#### Scenario: Missing entry remains at the default

- **WHEN** a scene whose config omits `r.clustered` is loaded
- **THEN** the setting defaults to disabled and the existing deferred path remains active

#### Scenario: Unsupported request does not alter the saved preference

- **WHEN** a scene requesting clustered lighting is opened on an unsupported backend
- **THEN** rendering falls back, the checkbox tooltip shows the unavailable state, and saving the scene preserves the requested value unless the user changes it


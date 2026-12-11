# adaptive-probe-volumes Specification

## Purpose

Adaptive probe volumes provide deterministic baked diffuse indirect lighting and directional sky visibility for static scenes. They cover adaptive placement, headless baking, deferred sampling, editor diagnostics, and rebuildable assets.

## Requirements

### Requirement: Adaptive probe volumes SHALL be persistent scene components

The engine SHALL register an `AdaptiveProbeVolume` component with enabled state, local bounds, overlap priority, probe spacing and quality controls, normal bias, sky-occlusion enablement, and a canonical baked-asset path. It SHALL implement load, save, and clone in JSON and compressed scene formats. The editor SHALL provide fit-to-static-geometry bounds. Scenes without the component SHALL retain their existing lighting and asset dependencies.

#### Scenario: Probe volume settings round-trip

- **WHEN** a configured `AdaptiveProbeVolume` and its baked-asset reference are saved and loaded into a fresh scene
- **THEN** every persistent setting, the bounds, priority, and canonical asset path compare equal
- **AND** cloning the component preserves the settings without sharing mutable bake-job state

#### Scenario: Legacy scene has no probe dependency

- **WHEN** a scene saved before probe volumes existed is loaded
- **THEN** no probe component or probe asset is invented
- **AND** rendering and cook discovery behave as before

### Requirement: Probe placement SHALL be automatic, geometry-adaptive, and deterministic

Placement SHALL build nested world-space levels with factor-of-three spacing between the minimum and maximum settings. Each brick SHALL contain 64 probes in a 4x4x4 grid. A deterministic geometry-density metric SHALL refine detailed surfaces while leaving empty or simple regions coarse. Bricks SHALL cover the bounds without same-level overlap, and same-level neighbors SHALL share boundary probes or values. Preview and bake SHALL use the same placement result.

#### Scenario: Bake snapshot uses eligible full-detail inputs

- **WHEN** a bake snapshot is gathered independently of current render LOD and residency
- **THEN** full-detail static triangles and world transforms are acquired through the synchronous asset-loading path
- **AND** opaque static whole meshes, static instances, and cluster-LOD source meshes are eligible
- **AND** animated, dynamic, editor-only, sky, water, particle, transparent, and wind-deformed content is excluded
- **AND** relevant geometry, transform, material, light, or placement edits mark the asset stale rather than changing runtime layout

#### Scenario: Detailed and empty regions receive different densities

- **WHEN** placement runs on a fixture containing a dense detailed corner and a large empty region with the same volume bounds
- **THEN** the detailed corner contains bricks at a finer allowed spacing
- **AND** the empty region uses coarser bricks without filling every finest-level cell

#### Scenario: Streamed render LOD does not weaken the bake

- **WHEN** a static mesh currently has only its coarse streaming LOD resident
- **THEN** placement and ray tracing acquire the full LOD0 CPU payload through the synchronous asset-loading path
- **AND** the bake uses the same geometry as a full-residency bake without changing runtime residency budgets

#### Scenario: Placement is reproducible

- **WHEN** the same immutable scene snapshot and settings are placed twice with different worker counts
- **THEN** level assignments, brick origins, probe positions, and ordering are identical

### Requirement: The offline baker SHALL produce deterministic L2 diffuse indirect lighting

The baker SHALL trace an immutable CPU geometry/material/light snapshot and store RGB L2 spherical-harmonic diffuse indirect radiance at each probe. It SHALL use documented deterministic sampling, configurable sample and bounce counts, next-event directional/point/spot lighting, albedo, emission, and visibility rays. Direct lighting on the receiving pixel remains the renderer's responsibility. Sky radiance SHALL NOT enter this static indirect dataset.

#### Scenario: Constant environment matches the analytic SH solution

- **WHEN** the SH projection and evaluation fixture receives a known constant radiance field
- **THEN** the reconstructed irradiance matches the analytic Lambertian result within floating-point tolerance
- **AND** higher-order coefficients do not introduce negative or NaN output in the runtime reconstruction

#### Scenario: Opaque bounce carries material color

- **WHEN** a probe views a lit colored diffuse wall in a controlled multi-bounce fixture
- **THEN** the baked indirect response contains the wall's albedo tint
- **AND** disabling the contributing light or making its visibility ray occluded removes that response on a subsequent bake

#### Scenario: Cancellation preserves the previous asset

- **WHEN** a bake is cancelled or fails after a previous valid asset exists
- **THEN** partial results are discarded
- **AND** the previous valid asset remains intact

#### Scenario: Worker count does not change output

- **WHEN** the same small scene is baked with one worker and with multiple workers
- **THEN** both completed probe assets have identical content hashes

### Requirement: Probe validity and sampling SHALL reduce interpolation leaks safely

The bake SHALL classify occluded or enclosed probes as invalid and persist validity. Optional deterministic neighbor dilation SHALL fill invalid probes from nearby valid samples without overwriting valid samples. Runtime SHALL remove or attenuate invalid corners, renormalize valid trilinear weights, and use no more than three normal-offset retries before established ambient fallback. Validity handling SHALL NOT change probe positions.

#### Scenario: Invalid wall probe cannot darken a valid receiver

- **WHEN** one or more corners of a receiver's brick cell are marked inside opaque geometry
- **THEN** those corners do not contribute with their original trilinear weight
- **AND** the remaining valid weights sum to one or the documented fallback is selected

#### Scenario: Thin-wall leak fixture uses a safe retry

- **WHEN** a receiver next to a thin wall initially straddles interior and exterior probes
- **THEN** normal-offset retry or coarser-cell fallback reduces the cross-wall contribution relative to unguarded trilinear sampling
- **AND** a receiver on the other side of the wall remains lit from its own valid probes

#### Scenario: Entire cell is invalid

- **WHEN** every candidate probe and retry is invalid
- **THEN** the shader returns the established ambient fallback with finite RGB output

#### Scenario: Degenerate sampling has finite fallback

- **WHEN** sampling is out of bounds or receives a zero-length normal
- **THEN** the result is finite fallback lighting
- **AND** no NaN, divide-by-zero, or out-of-bounds read occurs

### Requirement: Adaptive-level transitions SHALL be continuous by construction

At a face shared by different levels, the bake SHALL replace fine-side boundary lighting, validity, and sky visibility with values interpolated from the adjacent coarse field. Nested factor-of-three grids SHALL make those values match coarse and fine trilinear evaluation on the shared face. Runtime lookup SHALL select the finest valid containing brick and SHALL NOT blend unrelated volumes or nonadjacent probes.

#### Scenario: Coarse-to-fine face has no lighting step

- **WHEN** a synthetic coarse field is linear across a face adjacent to a finer brick
- **THEN** evaluating either side of the shared face at several face positions gives the same SH coefficients within interpolation tolerance
- **AND** moving a sample across the face does not cause a discontinuity beyond that tolerance

### Requirement: Baked probe assets SHALL be versioned, validated, and atomically replaceable

A probe asset SHALL contain format and baker versions, world bounds, level and brick tables, canonical probe-grid data, RGB L2 static indirect coefficients, validity, optional L2 sky visibility, bake settings, statistics, and source fingerprints. Fingerprints SHALL cover geometry, transforms, materials, lights, placement, quality, and the SH/baker schema. The asset SHALL use canonical path identity and complete temporary-file write plus rename so interruption cannot truncate the previous asset.

#### Scenario: Loading validates before publication

- **WHEN** a probe asset is loaded
- **THEN** sizes, counts, indices, required finite values, versions, and payload integrity are validated before rendering sees a generation
- **AND** missing, corrupt, or unsupported data disables only probe lighting with an actionable diagnostic

#### Scenario: Unsupported asset fails closed

- **WHEN** a component references an asset with an unsupported version, truncated payload, or invalid brick index
- **THEN** the asset is rejected before GPU upload
- **AND** the scene continues with its non-probe lighting and names the failing asset and reason

#### Scenario: Relevant scene edit marks the bake stale

- **WHEN** an eligible mesh transform, bounce material, baked light, or placement setting changes after baking
- **THEN** the component reports the asset as stale with the changed input category
- **AND** it is not described as current and no automatic runtime rebake occurs
- **AND** editing only a camera or probe debug-view option does not mark it stale

### Requirement: Deferred receivers SHALL sample baked diffuse GI per pixel

For supported opaque deferred pixels in an enabled baked volume, the renderer SHALL reconstruct world position and normal, select the volume and brick, interpolate eight probes, and evaluate RGB L2 irradiance along the normal. The result SHALL affect only diffuse indirect lighting, with albedo applied exactly once. Direct light, shadows, emission, specular reflection, sky pixels, and postprocessing SHALL retain established behavior. Static and dynamic receivers SHALL share the world-space path.

#### Scenario: Static and dynamic receivers agree at the same position

- **WHEN** a static receiver and a dynamic deferred receiver occupy equivalent positions and orientations in a baked fixture
- **THEN** their probe diffuse terms agree within shading tolerance
- **AND** moving the dynamic receiver changes its sampled lighting without another bake

#### Scenario: Overlap selection is stable

- **WHEN** two valid volumes contain the same pixel with different priorities
- **THEN** the higher-priority volume supplies the complete probe sample
- **AND** equal-priority ties use the documented deterministic tie-breakers

#### Scenario: No valid probe asset preserves current rendering

- **WHEN** the volume is disabled, its asset is missing, or the pixel is outside all volumes
- **THEN** the deferred output matches the established non-probe path within image-comparison tolerance

### Requirement: Sky occlusion SHALL relight baked visibility with the current ambient sky

When sky occlusion is enabled, the baker SHALL store a separate scalar directional L2 visibility function at each probe. Runtime SHALL combine interpolated visibility with the current RGB L2 ambient sky probe to produce approximate diffuse skylight, replacing the sky contribution excluded from static indirect lighting. Time-of-day, ambient color, and ambient intensity changes SHALL update the result without modifying the asset or placement.

#### Scenario: Covered courtyard responds to sunset without rebaking

- **WHEN** a baked covered courtyard changes from noon to sunset ambient sky
- **THEN** open and covered receivers preserve their relative baked sky shadowing while both adopt the sunset color and intensity
- **AND** the probe asset content hash remains unchanged

#### Scenario: Sky-only relighting and disable behavior

- **WHEN** time of day changes or sky occlusion is disabled
- **THEN** only sky-derived diffuse lighting changes and the static indirect dataset is unchanged
- **AND** directional and punctual bounce lighting is not updated without a rebake
- **AND** disabling sky occlusion restores the non-occlusion behavior

#### Scenario: Unoccluded receiver matches ambient reference

- **WHEN** a receiver with unobstructed sky visibility is lit by a known ambient SH probe
- **THEN** its sky diffuse result matches the same ambient SH without sky occlusion within tolerance

### Requirement: Probe rendering SHALL obey backend and render-thread resource contracts

Probe upload, immutable frame snapshots, binding, replacement, and retirement SHALL follow existing RHI and render-thread ownership rules. Sampling SHALL use portable texture and fragment-shader facilities on OpenGL, Metal, and Vulkan, binding every declared sampler on every draw. It SHALL NOT require compute baking, native graphics calls outside RHI, or per-frame CPU readback. Preparation failure SHALL disable probe lighting with a diagnostic.

#### Scenario: Replacing an asset during rendering is safe

- **WHEN** a new bake generation replaces an asset while earlier frames are in flight
- **THEN** each frame uses one complete old or new generation
- **AND** old textures are retired only after their frames complete with no ASAN or backend validation errors

#### Scenario: Visibility and indirect GBuffer paths share probe lighting

- **WHEN** the same mixed scene renders through visibility resolve and indirect cluster GBuffer with the same camera and probe asset
- **THEN** their final probe-lit opaque results agree within the established backend comparison tolerance

### Requirement: Editor tools SHALL expose placement, baking, staleness, and sampling diagnostics

The component inspector SHALL expose all persistent settings, fit-bounds and placement-preview actions, bake and cancel controls, progress, probe/brick counts, elapsed bake time, asset path, and current/stale/error state. Viewport debugging SHALL provide selectable probe, brick-level, validity, static SH, sky-visibility, and sampled-weight visualizations with a none state. Debug drawing SHALL be editor-only and SHALL NOT be serialized into the game scene or alter the baked asset.

#### Scenario: Preview and bake share placement

- **WHEN** a user previews placement and then bakes without changing relevant inputs
- **THEN** the viewport brick and probe counts match the completed asset statistics

#### Scenario: Cancellation preserves the last valid bake

- **WHEN** a user cancels an in-progress bake after a previous valid asset exists
- **THEN** the previous asset and rendered generation remain intact
- **AND** the inspector reports cancellation rather than success

#### Scenario: Viewport X-Ray controls probe and brick occlusion

- **GIVEN** a viewport shows a probe or brick overlay
- **THEN** scene geometry hides occluded parts of the overlay by default
- **WHEN** the user enables X-Ray at the top level of Debug Views
- **THEN** the 3D overlays can be seen through scene geometry
- **AND** the selected GI debug mode and scene dirty state are preserved

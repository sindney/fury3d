## ADDED Requirements

### Requirement: Adaptive probe volumes SHALL be persistent scene components

The engine SHALL register an `AdaptiveProbeVolume` component with enabled state, local bounds, overlap priority, minimum and maximum probe spacing, ray-sample count, bounce count, dilation iterations, normal bias, sky-occlusion enablement, and a canonical baked-asset path. The component SHALL implement the standard load, save, and clone contract in both JSON and compressed scene formats. The editor SHALL provide a fit-to-static-geometry action for its bounds. Scenes without the component SHALL retain their existing lighting and asset dependencies.

#### Scenario: Probe volume settings round-trip

- **WHEN** a configured `AdaptiveProbeVolume` and its baked-asset reference are saved and loaded into a fresh scene
- **THEN** every persistent setting, the bounds, priority, and canonical asset path compare equal
- **AND** cloning the component preserves the settings without sharing mutable bake-job state

#### Scenario: Legacy scene has no probe dependency

- **WHEN** a scene saved before probe volumes existed is loaded
- **THEN** no probe component or probe asset is invented
- **AND** rendering and cook discovery behave as before

### Requirement: Probe placement SHALL be automatic, geometry-adaptive, and deterministic

Placement SHALL build nested world-space levels whose adjacent probe spacings differ by a factor of three, bounded by the component's minimum and maximum spacing. Each allocated brick SHALL contain exactly 64 probes in a 4x4x4 grid. A deterministic geometry-density metric SHALL select finer bricks near eligible static surfaces and smaller features while leaving empty or simple regions coarse. Placement SHALL cover the configured bounds without overlapping same-level bricks, and neighboring same-level bricks SHALL share coincident boundary probes or values. The placement preview and the actual bake SHALL consume the same placement result.

The baker SHALL gather full-detail static triangle geometry and world transforms independently of current render LOD and texture/mesh residency. Opaque static whole meshes, static instances, and cluster-LOD source meshes SHALL be eligible; skinned or otherwise animated geometry, editor-only nodes, sky, water, particles, transparent surfaces, and wind-deformed geometry SHALL NOT contribute to the static bake. A scene edit that changes eligible geometry, transforms, materials, lights, or placement settings SHALL mark the baked asset stale rather than silently changing its layout at runtime.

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

The baker SHALL trace against an immutable CPU geometry/material/light snapshot and store RGB second-order spherical harmonics (nine coefficients per color) at each probe. It SHALL use cosine-weighted hemisphere sampling with a documented seed and sample sequence, configurable sample and bounce counts, next-event evaluation of enabled directional, point, and spot lights at hit points, surface albedo, emission, and visibility rays. Direct lighting on the receiving pixel remains the renderer's responsibility; the probe asset stores incoming indirect radiance gathered by the bake. Sky radiance SHALL NOT be accumulated into this static indirect dataset.

Identical snapshots and settings SHALL produce bit-identical assets independent of bake worker count. The implementation MAY use deterministic per-probe seeds and ordered reductions to satisfy this requirement. Cancellation or failure SHALL discard the partial result and preserve any previous valid asset.

#### Scenario: Constant environment matches the analytic SH solution

- **WHEN** the SH projection and evaluation fixture receives a known constant radiance field
- **THEN** the reconstructed irradiance matches the analytic Lambertian result within floating-point tolerance
- **AND** higher-order coefficients do not introduce negative or NaN output in the runtime reconstruction

#### Scenario: Opaque bounce carries material color

- **WHEN** a probe views a lit colored diffuse wall in a controlled multi-bounce fixture
- **THEN** the baked indirect response contains the wall's albedo tint
- **AND** disabling the contributing light or making its visibility ray occluded removes that response on a subsequent bake

#### Scenario: Worker count does not change output

- **WHEN** the same small scene is baked with one worker and with multiple workers
- **THEN** both completed probe assets have identical content hashes

### Requirement: Probe validity and sampling SHALL reduce interpolation leaks safely

The bake SHALL classify probes occluded or enclosed by static geometry as invalid and persist validity alongside their lighting. Optional deterministic neighbor dilation SHALL fill invalid probes from nearby valid samples without overwriting valid samples. Runtime sampling SHALL locate the eight corners of the selected brick cell, remove or attenuate invalid corners, and renormalize the remaining trilinear weights. If valid weight is insufficient, sampling SHALL retry at bounded positions offset along the receiver normal, using no more than three attempts, before falling back to a coarser valid cell or the scene's existing ambient lighting.

All-invalid, degenerate, out-of-bounds, and zero-length-normal inputs SHALL produce finite fallback lighting rather than NaN, a divide-by-zero, or an out-of-bounds read. Validity handling SHALL NOT change the positions stored in the placement data.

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

### Requirement: Adaptive-level transitions SHALL be continuous by construction

At a face shared by bricks of different levels, the bake SHALL replace the fine-side boundary probe lighting, validity, and sky visibility with values interpolated from the adjacent coarse field before writing the asset. The nested factor-of-three grids SHALL make those values suitable for matching coarse and fine trilinear evaluation on the shared face. Runtime lookup SHALL select the finest valid brick containing the sample and SHALL NOT blend unrelated volumes or nonadjacent probes.

#### Scenario: Coarse-to-fine face has no lighting step

- **WHEN** a synthetic coarse field is linear across a face adjacent to a finer brick
- **THEN** evaluating either side of the shared face at several face positions gives the same SH coefficients within interpolation tolerance
- **AND** moving a sample across the face does not cause a discontinuity beyond that tolerance

### Requirement: Baked probe assets SHALL be versioned, validated, and atomically replaceable

A probe asset SHALL contain a format version and baker version, volume transform and bounds, level and brick tables, probe positions or their canonical grid reconstruction data, RGB L2 static indirect coefficients, validity, optional L2 sky visibility, bake settings, statistics, and source fingerprints. Fingerprints SHALL cover eligible source geometry and transforms, material bounce inputs, baked lights, placement and quality settings, and the SH/baker schema. The asset SHALL use canonical path identity and be replaceable through a complete temporary-file write plus rename so an interrupted bake cannot truncate the previous asset.

Loading SHALL validate sizes, counts, indices, finite values where required, version compatibility, and payload integrity before making a generation visible to rendering. Missing, corrupt, or unsupported assets SHALL disable only probe lighting and emit an actionable diagnostic. A valid asset whose source fingerprint no longer matches SHALL be identified as stale; it SHALL NOT be described as current, and automatic runtime rebaking SHALL NOT occur.

#### Scenario: Unsupported asset fails closed

- **WHEN** a component references an asset with an unsupported version, truncated payload, or invalid brick index
- **THEN** the asset is rejected before GPU upload
- **AND** the scene continues with its non-probe lighting and names the failing asset and reason

#### Scenario: Relevant scene edit marks the bake stale

- **WHEN** an eligible mesh transform, bounce material, baked light, or placement setting changes after baking
- **THEN** the component reports the asset as stale with the changed input category
- **AND** editing only a camera or probe debug-view option does not mark it stale

### Requirement: Deferred receivers SHALL sample baked diffuse GI per pixel

For each supported opaque deferred pixel inside an enabled baked volume, the renderer SHALL reconstruct world position and normal, select the containing volume and adaptive brick, interpolate the eight probes, and evaluate the RGB L2 irradiance in the surface-normal direction. The result SHALL contribute only to diffuse indirect lighting, with diffuse albedo applied exactly once; direct light, shadows, emission, specular reflection, sky pixels, and postprocessing SHALL retain their established behavior. Both static and dynamic deferred receivers SHALL use the same world-space path.

Overlapping volumes SHALL be resolved deterministically by explicit priority, then by the smallest containing bounds, then by stable scene order. Samples outside every volume SHALL use the existing ambient fallback. Disabling the component or lacking a valid asset SHALL bypass probe work and preserve the previous HDR result.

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

When sky occlusion is enabled, the baker SHALL store a separate scalar directional L2 visibility function at each probe, sampled against the same static geometry. Runtime SHALL combine this visibility with the current RGB L2 ambient sky probe and the interpolated surface sample to produce approximate diffuse skylight. This sky term SHALL replace, not add to, the sky contribution excluded from static indirect lighting. Changing time of day, ambient color, or ambient intensity SHALL update the result without modifying the probe asset or changing its placement.

The feature SHALL update sky-derived diffuse lighting only; it SHALL NOT claim to update indirect light from the directional sun or punctual lights. A fully unoccluded fixture SHALL match the engine's ambient-only SH reference within the documented L2 approximation tolerance, and disabling sky occlusion SHALL restore the non-occlusion behavior without affecting the static indirect dataset.

#### Scenario: Covered courtyard responds to sunset without rebaking

- **WHEN** a baked covered courtyard changes from noon to sunset ambient sky
- **THEN** open and covered receivers preserve their relative baked sky shadowing while both adopt the sunset color and intensity
- **AND** the probe asset content hash remains unchanged

#### Scenario: Unoccluded receiver matches ambient reference

- **WHEN** a receiver with unobstructed sky visibility is lit by a known ambient SH probe
- **THEN** its sky diffuse result matches the same ambient SH without sky occlusion within tolerance

### Requirement: Probe rendering SHALL obey backend and render-thread resource contracts

Probe asset upload, immutable frame snapshots, atlas/indirection binding, replacement, and retirement SHALL use the existing RHI and render-thread ownership rules. The runtime sampling implementation SHALL use portable texture and fragment-shader facilities supported by OpenGL, Metal, and Vulkan, with every declared sampler bound on every draw. It SHALL NOT require runtime compute baking, native graphics calls outside RHI backends, or CPU readback in a normal frame. A shader or resource preparation failure SHALL disable probe lighting with a diagnostic rather than partially applying a stale generation.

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

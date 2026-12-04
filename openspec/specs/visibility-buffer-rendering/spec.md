# visibility-buffer-rendering Specification

## Purpose

Provides an opt-in visibility-buffer geometry path for GPU cluster LOD, preserving deferred shading while reducing small-triangle overdraw and supporting deterministic capability fallbacks.

## Requirements

### Requirement: Visibility rendering SHALL be opt-in and capability-gated

The renderer SHALL activate visibility rendering only when it is explicitly enabled, GPU cluster rendering is active, the instance uses supported unmasked opaque static cluster materials, and the backend exposes every required rasterization and resolve capability. An unsupported device or material SHALL retain the indirect cluster GBuffer path when that path is valid, or the existing whole-mesh path otherwise. Activation SHALL NOT change asset validity, scene load success, or unrelated geometry.

#### Scenario: Unsupported visibility device retains cluster rendering

- **WHEN** visibility rendering is requested on a device that supports indirect cluster rendering but lacks a required visibility atomic or shader feature
- **THEN** eligible meshes render through the indirect cluster GBuffer path
- **AND** the renderer reports the unavailable visibility capability
- **AND** no uninitialized visibility resource is consumed

#### Scenario: Disabled visibility preserves current rendering

- **WHEN** visibility rendering is disabled
- **THEN** cluster selection, indirect GBuffer rendering, legacy fallback, and their statistics behave as before
- **AND** no visibility dispatch or resolve pass is added to the frame

#### Scenario: Masked cluster material retains alpha-tested rendering

- **WHEN** visibility is requested for a cluster instance using a masked or custom material without an explicit visibility implementation
- **THEN** the affected instance renders through the indirect cluster GBuffer path or whole-mesh fallback
- **AND** alpha-discarded texels reveal the existing next surface rather than leaving a visibility hole
- **AND** supported unmasked instances do not duplicate that fallback geometry

### Requirement: Visibility pixels SHALL identify geometry and depth unambiguously

Each covered visibility pixel SHALL contain one nearest visible-cluster record, its triangle identifier, and their corresponding depth, plus an explicit empty value for uncovered pixels. The representation SHALL address every visible record and triangle in the active frame without truncation and SHALL preserve enough depth precision to match the established backend depth conventions. Clearing, rasterization, and resolve SHALL agree on the encoding and on deterministic tie-breaking for equal-depth fragments.

#### Scenario: Empty pixel resolves as no cluster geometry

- **WHEN** no cluster triangle covers a visibility pixel
- **THEN** the pixel retains the defined empty value
- **AND** the material resolve writes no cluster GBuffer or depth output for that pixel

#### Scenario: Overlapping clusters select the nearest surface

- **WHEN** two visible records cover the same pixel with different depths
- **THEN** exactly the nearest record survives independent of dispatch or atomic completion order
- **AND** the resolved depth and material attributes come from that same record

### Requirement: Small-cluster software rasterization SHALL preserve hardware raster semantics

Triangles from eligible small-route clusters SHALL be clipped, projected, culled, and rasterized by compute into the visibility representation. Coverage SHALL use the same viewport orientation, winding, face-culling, depth convention, and near-plane behavior as the corresponding hardware path. A triangle crossing the near plane SHALL produce clipped coverage rather than being discarded wholesale or projecting behind the camera. Bounds checks SHALL prevent work-items or triangle corners from writing outside the visibility target.

#### Scenario: Subpixel triangle produces its covered sample

- **WHEN** an eligible front-facing triangle projects inside the viewport and covers the center of one pixel
- **THEN** software rasterization emits that pixel with the triangle's visible record and interpolated depth
- **AND** a hardware-rasterized reference produces equivalent coverage and depth within tolerance

#### Scenario: Near-plane crossing remains visible

- **WHEN** a triangle has vertices on both sides of the camera near plane
- **THEN** the clipped portion produces correct in-viewport coverage
- **AND** no behind-camera vertex generates wrapped or inverted pixels

### Requirement: Large-cluster handling SHALL share one visibility contract

Any hardware-assisted path for clusters not selected for software rasterization SHALL write the same visibility encoding and depth ordering as the software path. Hardware fragment coverage SHALL NOT be hidden by an unrelated depth prepass before its visibility identity is recorded. Every rasterized cluster triangle SHALL be submitted exactly once across software and hardware routes.

#### Scenario: Mixed small and large clusters resolve together

- **WHEN** one material batch contains clusters above and below the software-raster size threshold
- **THEN** both routes contribute to one visibility target
- **AND** overlapping route outputs obey the same nearest-depth and tie-breaking rules
- **AND** no triangle is emitted by both routes

### Requirement: Material resolve SHALL reconstruct deferred inputs from the winning record

A full-screen resolve SHALL decode the winning visible record, recover instance transform, cluster geometry, material, and vertex attributes, interpolate those attributes with perspective correction, and write the same GBuffer attachments and linear view-depth semantics as indirect cluster GBuffer rendering. It SHALL write the resolved geometric depth for cluster pixels and SHALL NOT sample stale records from another frame or an empty pixel.

#### Scenario: Visibility resolve matches indirect GBuffer shading

- **WHEN** the same tank frame renders through visibility mode and indirect cluster GBuffer mode
- **THEN** albedo, normal, roughness, metallic, material flags, and linear depth agree within the established backend comparison tolerance
- **AND** final opaque lighting agrees without a second material or lighting model

#### Scenario: Cluster LOD debug colors survive resolve

- **WHEN** `Cluster LOD` or `Cluster ID` is active in visibility mode
- **THEN** the resolve derives debug color from the winning visible record
- **AND** returning to `None` removes the debug tint on the next frame

### Requirement: Visibility mode SHALL integrate with mixed opaque and downstream passes

Eligible cluster units SHALL be excluded from legacy direct opaque, initial PreZ, and indirect cluster GBuffer submission while their visibility path is active. Noneligible opaque geometry and cluster-resolved geometry SHALL compose through one correct final depth buffer. Deferred local-light assignment, lighting, shadows, sky, transparency, screen-space effects, and postprocessing SHALL consume their established inputs without duplicated geometry or a second lighting path.

#### Scenario: Legacy opaque mesh occludes a cluster mesh

- **WHEN** a noneligible opaque mesh is nearer than a cluster mesh at the same pixels
- **THEN** the legacy GBuffer and depth remain at those pixels
- **AND** the hidden cluster record does not overwrite them during resolve

#### Scenario: Transparency uses resolved cluster depth

- **WHEN** transparent geometry is rendered behind and in front of a visibility-rendered mesh
- **THEN** depth testing uses the resolved cluster surface
- **AND** transparent ordering and the existing postprocess chain remain unchanged

### Requirement: Visibility resources SHALL respect budgets and in-flight lifetimes

Visibility targets, atomic storage, visible records, indirect resources, readbacks, and native backend objects SHALL follow render-thread ownership and in-flight retirement rules. Capacity planning SHALL occur before submission; an instance that cannot fit SHALL move wholesale to its deterministic fallback path. Every append and raster write SHALL be bounded and SHALL set an overflow diagnostic on invariant failure rather than dropping part of a selected cut.

#### Scenario: Visibility budget exhaustion has no partial mesh

- **WHEN** accepting another eligible instance would exceed the visibility or visible-record budget
- **THEN** that complete instance renders through its fallback path
- **AND** previously accepted instances retain complete cuts and valid resolve records
- **AND** statistics identify the fallback and no out-of-bounds access occurs

### Requirement: Visibility shaders SHALL be reproducible through cook and pak

Visibility rasterization and resolve shaders, backend variants, reflection data, structured defines, and any backend-owned kernels SHALL be included in DDC keys and packaged shader discovery. Packaged runs SHALL produce the same activation and fallback decisions as unpackaged runs without source shaders or a host DDC. Runtime SHALL NOT compile an undiscovered ad-hoc shader as a packaging workaround.

#### Scenario: Packaged Metal visibility run

- **WHEN** a packaged tank sample runs on a visibility-capable Metal device without source shaders or host DDC
- **THEN** all software-raster, hardware-visibility, and resolve variants load from packaged artifacts
- **AND** statistics confirm the expected path with no unexpected fallback

### Requirement: Validation SHALL establish correctness and measure the small-triangle benefit

Automation SHALL include focused raster fixtures for subpixel coverage, near-plane clipping, depth ties, mixed raster routes, empty pixels, and multi-material resolve, followed by tank and purpose-built dense-mesh scene comparisons. Validation SHALL distinguish semantic correctness, capture/tool limitations, and performance. Performance reports SHALL compare indirect cluster GBuffer and visibility modes using route counts, resolve work, available pass timings, and whole-frame timings on native Metal, identifying whether each timing measures CPU or GPU work; Vulkan performance claims SHALL identify the host and compatibility layer used.

#### Scenario: Dense scene performance evidence

- **WHEN** the same dense static-mesh scene and camera run in indirect cluster and visibility modes
- **THEN** the report records selected and rasterized triangles, software and hardware route counts, resolve cost, target bandwidth or allocation sizes, and frame timings
- **AND** any speedup claim is limited to the measured scene and device

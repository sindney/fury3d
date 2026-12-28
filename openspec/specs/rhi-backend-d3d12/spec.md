# rhi-backend-d3d12 Specification

## Purpose

The Windows D3D12 backend implements the existing RHI for native runtime and editor rendering. It provides validated DXIL binding, explicit GPU synchronization, and capability-gated compute and indirect execution without exposing native API details to shared renderer code.

## Requirements

### Requirement: D3D12RHI SHALL implement the native Windows RHI
The backend SHALL create a D3D12 device and HWND swapchain from either native window backend, render through RHI frame boundaries, and keep D3D12/DXGI types inside its backend and UI adapter.

#### Scenario: SFML and SDL windows render equivalent frames
- **WHEN** native Windows starts with `--rhi=d3d12` using `--window=sfml` and then `--window=sdl`
- **THEN** each run creates a valid swapchain and presents the same acceptance scene without window-library calls in shared rendering code

### Requirement: D3D12 diagnostics SHALL expose validation and device failures
Validation runs SHALL enable available D3D12/DXGI validation and report shader, pass, or resource context for failures. Validation errors and device removal SHALL NOT be accepted as successful frames. Production performance runs MAY leave validation disabled; `FURY_D3D12_DEBUG_LAYER=1` SHALL enable D3D12/DXGI validation and DRED diagnostics explicitly.

#### Scenario: Validation misuse fails a test run
- **WHEN** a focused D3D12 test deliberately submits an invalid resource transition or binding with validation enabled
- **THEN** the debug diagnostic identifies the invalid operation and the test fails

#### Scenario: Device removal is visible
- **WHEN** the D3D12 device is removed during initialization or rendering
- **THEN** the backend reports the removal reason and the run does not emit a success marker

### Requirement: D3D12 frame and resource lifetimes SHALL obey GPU completion
Swapchain acquisition, submission, presentation, resize, resource destruction, and dynamic allocations SHALL use bounded in-flight completion. Retired objects and writable ranges SHALL remain valid until dependent GPU work finishes.

#### Scenario: Dynamic batches retain distinct contents
- **WHEN** several UI or particle batches update dynamic data before submission
- **THEN** each draw observes its own contents rather than a later write

#### Scenario: Resize and shutdown retire the swapchain safely
- **WHEN** the drawable size changes repeatedly before a clean shutdown
- **THEN** retired backbuffers and dependent objects remain valid through GPU completion and no live-resource validation error occurs

### Requirement: D3D12 resources SHALL cover the native renderer contract
The backend SHALL implement engine buffers, texture formats and 2D/cube/array/3D views, mipmaps, comparison and border samplers, MRT/depth/layered targets, copies/blits, and compressed KTX2 uploads required by the native renderer.

#### Scenario: Acceptance scene resources are complete
- **WHEN** a feature-showcase scene creates GBuffer targets, shadow arrays/cubes, 3D sky data, streamed textures, and UI textures
- **THEN** every resource and view is valid and D3D12 validation reports no format, usage, or footprint error

#### Scenario: KTX2 mip order is preserved
- **WHEN** a cooked mip-complete BC texture is uploaded
- **THEN** every level and layer lands at its intended subresource with correct row spacing and sampled output

### Requirement: D3D12 readbacks SHALL preserve RHI data conventions
Synchronous texture, backbuffer, and buffer readbacks SHALL preserve requested byte ranges, channel order, bottom-up image rows, and actual GPU completion despite native footprint padding.

#### Scenario: Backbuffer capture matches the submitted frame
- **WHEN** automation reads a BGRA swapchain image with padded native rows
- **THEN** the returned pixels are unpadded RGBA8 in the RHI row order and match the presented frame

#### Scenario: Buffer diagnostics return exact bytes
- **WHEN** a test reads a counter range from a completed frame
- **THEN** the result contains exactly the requested bytes from that frame or an explicit error

### Requirement: D3D12 SHALL load packaged DXIL and target-specific reflection
The backend SHALL load signed DXIL and versioned D3D12 reflection from DDC/pak, including actual register spaces, stage visibility, vertex inputs, and resource bindings. Packaged execution SHALL NOT invoke Slang or DXC.

#### Scenario: Isolated pak boots without compiler libraries
- **WHEN** a D3D12 package runs with source shaders, host DDC, Slang, and DXC unavailable
- **THEN** every required DXIL/reflection artifact loads from the pak and rendering completes without compiler invocation

### Requirement: D3D12 loose uniforms SHALL use stable reflected constant data
Name-based writes SHALL honor reflected offsets and defaults, tolerate optimized-out names, and produce stable per-draw constant-buffer data. One draw SHALL NOT observe uniform writes made for a later draw.

#### Scenario: Consecutive draws use different transforms
- **WHEN** two draws use one pipeline with different `world_matrix` values
- **THEN** each rendered mesh uses its own matrix and matches the reference image

#### Scenario: Missing optimized-out uniform is harmless
- **WHEN** engine code sets a name absent from D3D12 reflection
- **THEN** the write is a no-op and no validation error occurs

### Requirement: D3D12 bindings SHALL be complete, bounded, and current
Every draw/dispatch SHALL receive complete stage-correct resource and sampler bindings within queried limits. Explicitly empty sampled slots SHALL use deterministic fallbacks, and cached binding state SHALL include resource/view identity.

#### Scenario: Material change cannot reuse stale descriptors
- **WHEN** a material texture changes between draws using the same pipeline
- **THEN** the new draw samples the new texture and the previous binding is not reused

#### Scenario: Empty sampled slot remains deterministic
- **WHEN** a required sampled texture has no GPU texture
- **THEN** the backend binds the appropriate fallback texture and sampler and validation remains clean

### Requirement: D3D12 pipelines and commands SHALL cover existing RHI recording
The backend SHALL support immutable and dynamic shader paths, vertex/instance layouts, MRT, mid-pass state, direct and instanced draws, compute dispatch, barriers, copies, and blits used by the engine.

#### Scenario: Mesh and instance layouts render correctly
- **WHEN** static, skinned, divisor-instanced, constant-fill, and RmlUi vertex layouts are recorded
- **THEN** each draw receives the intended attribute values and input rates

#### Scenario: Mid-pass state matches the RHI request
- **WHEN** a pass changes raster, depth, blend, color-write, or depth-bias state between draws
- **THEN** each draw uses its recorded state without leaking it to adjacent draws

### Requirement: D3D12 conventions SHALL match existing RHI output
The backend SHALL report [0,1] NDC depth and actual Y orientation. Projection, viewport/scissor, winding, depth bias, comparison sampling, color conversion, and readback conversion SHALL preserve existing output semantics.

#### Scenario: PreZ and shadow comparisons agree
- **WHEN** vegetation PreZ, CSM, local-light shadows, and `gl_FragDepth`-equivalent passes render
- **THEN** equal-depth geometry passes correctly and shadow/depth results match the reference within tolerance

#### Scenario: Offscreen and backbuffer orientation agree
- **WHEN** a mesh and a fullscreen postprocess pass render offscreen before presentation
- **THEN** neither output is flipped and their sampling orientation matches existing [0,1] backends

### Requirement: D3D12 synchronization SHALL order every producer and consumer
Resource transitions and UAV barriers SHALL order render, copy, compute, indirect, and readback work for active resources and subresources. Shared renderer code SHALL remain free of native barrier calls.

#### Scenario: Render target becomes a sampled input
- **WHEN** a GBuffer or shadow target is sampled by a later pass
- **THEN** its writes complete before sampling and validation reports no transition or read/write hazard

#### Scenario: Compute output feeds graphics and readback
- **WHEN** a dispatch writes storage data consumed by a draw and then a diagnostic copy
- **THEN** both consumers observe completed contents without stale or partial values

### Requirement: D3D12 SHALL pass native runtime and editor basic-renderer acceptance
The Windows runtime and editor SHALL render maintained deferred HDR-off/on scenes and UI without OpenGL fallback. Picking, screenshots, thumbnails, and GPU dumps SHALL use D3D12 RHI readbacks.

#### Scenario: Runtime HDR-off and HDR-on parity
- **WHEN** the deterministic feature-showcase HDR-off and HDR-on scenarios run on D3D12
- **THEN** required scene/UI content is present and backend-specific captures meet approved tolerances

#### Scenario: Editor operates without an OpenGL context
- **WHEN** the native editor starts with `--rhi=d3d12` and performs viewport picking and a thumbnail capture
- **THEN** editing and readback succeed and no OpenGL device or UI fallback is created

### Requirement: D3D12 UI rendering SHALL be native and lifetime-safe
Native ImGui SHALL initialize, draw, and shut down through D3D12, while RmlUi SHALL use ordinary RHI geometry with correct vertex colors and textures. UI texture/descriptor lifetimes SHALL follow GPU completion.

#### Scenario: Editor UI renders through D3D12
- **WHEN** the editor displays fonts, images, and multiple dynamic UI batches
- **THEN** ImGui output is complete and no OpenGL UI path is invoked

#### Scenario: RmlUi vertex and texture data remain correct
- **WHEN** RmlUi renders normalized byte colors, dynamic geometry, and several textures
- **THEN** colors and images match the reference and retired UI data is not reused by in-flight work

### Requirement: D3D12 compute and storage capabilities SHALL be execution-validated
Compute and storage buffers SHALL support clustered lighting and GPU-generated cluster data with correct range limits and storage-to-consumer ordering. Capabilities SHALL be exposed only after the required operations validate.

#### Scenario: Clustered compute matches the reference
- **WHEN** the clustered-lighting and instance/cluster-selection probes run on D3D12
- **THEN** readback and final images match the reference and every required storage barrier is present

### Requirement: D3D12 SHALL execute indexed indirect batches with GPU counts
Backend preparation SHALL convert canonical indexed arguments into native records with correct per-draw visible-record identity. Execution SHALL consume the GPU-written count, respect bounded capacity, and avoid CPU count readback.

#### Scenario: GPU count controls exactly N draws
- **WHEN** compute compacts a batch to N commands and writes N into the count buffer
- **THEN** D3D12 executes exactly N indexed draws and ignores records beyond N

#### Scenario: Per-draw identity selects distinct visible records
- **WHEN** two prepared commands reference different visible records
- **THEN** each vertex invocation reads its own record and readback proves the identities are not collapsed

### Requirement: D3D12 indirect preparation SHALL synchronize and retain native records
Argument/count conversion, compute writes, indirect reads, and diagnostic copies SHALL be explicitly ordered. Canonical and converted buffers, signatures, pipelines, and batch bindings SHALL remain valid through GPU completion.

#### Scenario: Capture proves conversion precedes execution
- **WHEN** a native D3D12 cluster frame is captured and inspected
- **THEN** command generation and native-record conversion complete before indirect execution and all resources remain valid

### Requirement: D3D12 acceptance SHALL use native execution evidence
Focused tests SHALL run on native Windows hardware with validation and inspect actual indirect execution. WARP or another backend SHALL NOT substitute for native correctness, capture, or performance evidence. D3D12 visibility-specific code and artifacts SHALL NOT be added.

#### Scenario: Native capture and diagnostics accompany acceptance
- **WHEN** final D3D12 indirect acceptance runs complete
- **THEN** results include validation-clean native captures, semantic readbacks, route/draw counts, and separately identified CPU/GPU timings

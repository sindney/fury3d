# rhi-backend-metal

## Purpose

The Metal RHI backend on macOS: CAMetalLayer swapchain, load-time MSL compilation, shadow-constant-buffer uniforms, and output parity with the OpenGL backend.

## Requirements

### Requirement: MetalRHI SHALL implement the RHI over Metal on macOS

The Metal backend SHALL provide device creation, a `CAMetalLayer` swapchain attached to the active window backend's native `NSView` or Metal view, command buffers/encoders recorded from RHI command lists, and pipeline states from MSL shader libraries plus RHI pipeline state. Native view/layer helper lifetimes SHALL be explicit, and render-thread code SHALL NOT call SFML, SDL, or AppKit window methods. Metal sources SHALL live in Objective-C++ translation units compiled only on Apple platforms.

#### Scenario: Metal boots and renders on macOS

- **WHEN** the engine starts with `--rhi=metal` on macOS
- **THEN** the engine logs the selected `metal` backend and renders frames through the CAMetalLayer swapchain

#### Scenario: SDL Metal view remains valid

- **WHEN** Metal starts, resizes, and shuts down with `--window=sdl`
- **THEN** the SDL-owned native view and Metal-owned layer remain valid for the full swapchain lifetime

### Requirement: Metal SHALL bind a fallback for explicitly empty sampled texture slots

When a draw explicitly sets a sampled 2D texture slot to null, the Metal backend SHALL bind a 1x1 white fallback texture and its sampler state to that slot. The draw SHALL NOT leave a required sampler unbound.

#### Scenario: A material whose texture never reached the GPU still renders deterministically

- **WHEN** a material binds a texture that has no GPU texture
- **THEN** the draw binds the fallback texture and its sampler to that slot
- **AND** the Metal validation layer reports no missing sampler binding

### Requirement: MetalRHI SHALL compile MSL source at load time

The Metal backend SHALL create shader libraries from MSL source text produced by the cross-compiler (cook/DDC products), letting the OS cache compiled variants. Loose uniforms SHALL be emulated via a shadow constant buffer and the reflection metadata as specified in `rhi-abstraction`.

#### Scenario: First load compiles, second load is cached

- **WHEN** a Metal game boots twice with unchanged shaders
- **THEN** the second boot loads shader libraries faster via the OS shader cache (no cross-compile runs in either boot)

### Requirement: MetalRHI SHALL match OpenGL output conventions

The Metal backend SHALL use [0,1] NDC depth and correct Y handling so rendered images match OpenGL output orientation, including `gl_FragDepth`-equivalent depth writes, shadow comparison samplers, 3D textures, and texture arrays. The vegetation PreZ depth-equality requirement SHALL hold.

#### Scenario: Island scene parity under Metal

- **WHEN** the ocean island scene renders under `--rhi=opengl` and `--rhi=metal` from the same camera
- **THEN** reference screenshots agree within tolerance (sky, ocean, terrain, vegetation all present and correctly composited)

### Requirement: Metal SHALL encode native indexed indirect command buffers from neutral arguments

The Metal backend SHALL prepare an indirect batch by converting canonical `RHIIndirectDrawArgs` into GPU-encoded `MTLIndirectCommandBuffer` indexed commands. An internal Metal-owned MSL kernel SHALL encode pipeline state, index and vertex buffers, and required batch bindings. Platform command types and native API calls SHALL remain inside the Metal backend. Each command's `baseInstance` SHALL identify the visible record through validated MSL shader semantics.

#### Scenario: Shared compute output becomes Metal ICB commands

- **WHEN** shared selection/culling compute emits neutral tank arguments and the Metal batch is prepared
- **THEN** the Metal-owned encoder writes one indexed ICB command per argument
- **AND** each command carries the correct index range, pipeline, buffers, and visible-record `baseInstance`

### Requirement: Metal SHALL execute a GPU-written command range

Where supported, Metal SHALL execute the prepared ICB using an indirect execution-range buffer written on the GPU. The range SHALL contain the compacted command count and SHALL NOT execute the full allocated capacity with empty commands. Devices without the required ICB encoding, indexed draw, base-instance, or indirect-range support SHALL disable the GPU cluster path and use legacy rendering.

#### Scenario: GPU range matches compacted count

- **WHEN** Metal command generation compacts a batch to N commands and writes the execution range
- **THEN** the render encoder executes exactly those N commands
- **AND** no CPU count readback or full-capacity empty-command execution occurs

### Requirement: Metal SHALL declare ICB resource usage and ordering explicitly

Metal batch preparation and execution SHALL make compute writes visible to ICB execution, declare resources read or written by indirect commands, and retain buffers, pipelines, argument resources, and execution-range storage until GPU completion. Render-pass transitions SHALL preserve the existing GBuffer attachment and linear-depth contracts.

#### Scenario: ICB resources survive submission

- **WHEN** a Metal cluster frame is submitted and the next frame begins
- **THEN** every resource referenced by its ICB commands remains valid until completion
- **AND** command generation is ordered before execution
- **AND** the GBuffer receives the expected cluster geometry without stale bindings

### Requirement: Metal SHALL pass cluster parity tests after Vulkan validation

The Metal implementation SHALL run the same selected-set, tank image, draw/triangle statistics, fallback, cook/pak, and debug-view tests as Vulkan. Metal validation SHALL additionally inspect ICB encoding, base-instance translation, GPU execution ranges, and resource lifetime behavior. Vulkan success SHALL NOT be treated as evidence of Metal correctness.

#### Scenario: Tank parity on native Metal

- **WHEN** the tank sample runs with matching camera and threshold on Vulkan and native Metal
- **THEN** selected cluster sets match the CPU reference on both backends
- **AND** final images agree within the established cross-backend tolerance
- **AND** Metal statistics confirm indexed ICB execution with a GPU-written range

### Requirement: Metal SHALL validate native 64-bit visibility atomics before renderer integration

The Metal backend SHALL probe deployment-target and device support for native-MSL 64-bit storage-buffer atomic minimum or maximum in both compute and fragment shaders. The probe SHALL execute known concurrent depth and identity updates, validate fragment primitive IDs for indexed indirect triangle identity, and read back the resulting words. Metal raster writers SHALL use native MSL because the pinned SPIRV-Cross cannot emit 64-bit MSL atomics. Cross-compiled material resolve SHALL read packed storage as 32-bit word pairs without requiring 64-bit MSL atomics. Visibility activation SHALL depend on validated execution rather than on a device-name assumption.

#### Scenario: Native Metal atomic probe

- **WHEN** the focused Metal probe issues overlapping packed visibility updates from compute and fragment shaders
- **THEN** readback matches the selected nearest-depth records for both stages
- **AND** the generated MSL uses native 64-bit buffer atomics without a split-word emulation

#### Scenario: Metal lacks a required atomic stage

- **WHEN** either compute or fragment visibility atomics cannot compile or execute correctly
- **THEN** the backend reports visibility rendering unavailable with the failed stage
- **AND** existing indirect cluster and legacy rendering remain operational

### Requirement: Metal SHALL synchronize and retain visibility resources across encoder boundaries

The Metal backend SHALL bind atomic visibility buffers through per-stage reflected argument indices, declare all resources read or written by indirect hardware-visibility commands, and make compute and fragment atomic writes visible to material resolve. Encoder transitions, indirect command execution, readback, and in-flight retirement SHALL preserve existing Metal render-target orientation and depth conventions. Shared renderer code SHALL remain free of Metal API calls and MSL-specific resource types.

#### Scenario: Compute and graphics visibility writes resolve in one frame

- **WHEN** software rasterization and an indirect hardware-visibility pass write the same Metal visibility buffer before resolve
- **THEN** Metal orders both producers before the resolve encoder
- **AND** every atomic buffer and visible-record resource remains alive until GPU completion
- **AND** resolved orientation and depth match the indirect GBuffer reference

### Requirement: Metal visibility validation SHALL include semantic and native execution evidence

Metal validation SHALL run focused atomic, raster-fixture, tank GBuffer, mixed-path, overflow, cook/pak, render-thread, and AddressSanitizer checks. Tests SHALL confirm actual compute and fragment atomic execution, software and hardware route counts, and resolve output rather than inferring activation from a final image alone. Native Metal performance SHALL be measured separately from Vulkan-on-macOS results.

#### Scenario: Native Metal tank visibility parity

- **WHEN** the tank renders through native Metal visibility and indirect cluster modes at matching cameras and thresholds
- **THEN** selected cluster sets match and GBuffer, depth, and final images agree within tolerance
- **AND** statistics and readback prove both intended raster routes and the expected material resolve batches executed
- **AND** packaged output retains the same behavior without source shaders or host DDC

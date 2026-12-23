# rhi-backend-webgpu

## Purpose

The WebGPU RHI backend over Dawn: native instance/adapter/device and surface creation on Windows and macOS, WGSL shader modules from packaged artifacts with reflection sidecars, bind-group management and uniform-buffer rings, [0,1] output parity with existing backends, and whole-mesh deferred rendering as the fallback for unsupported GPU-driven paths.

## Requirements

### Requirement: WebGPURHI SHALL implement the native runtime RHI over Dawn

The WebGPU backend SHALL provide Dawn instance/adapter/device creation, a native surface over the active window-platform backend, WGSL shader modules, command encoding, queue submission, and presentation for the `fury` runtime on Windows and macOS. It SHALL use the WebGPU C API through a pinned compatibility layer and SHALL NOT expose Dawn types outside `RHI/WebGPU`.

#### Scenario: Native WebGPU boots and renders

- **WHEN** the runtime starts with `--rhi=webgpu` on a supported native host
- **THEN** the log names the WebGPU backend and the basic deferred scene renders through the Dawn surface

#### Scenario: Window backend is interchangeable

- **WHEN** native WebGPU starts with `--window=sfml` and `--window=sdl`
- **THEN** both window backends create valid surfaces and equivalent frames

### Requirement: WebGPU frame and resource lifetimes SHALL obey RHI in-flight rules

The backend SHALL acquire the current surface texture inside frame boundaries, submit command buffers before presentation, handle surface loss/outdated errors, and retain buffers, textures, bind groups, pipelines, and readback allocations until associated GPU work completes. Dynamic writes SHALL NOT overwrite data referenced by earlier encoded draws.

#### Scenario: Dynamic UI batches retain their own contents

- **WHEN** several UI or particle batches update dynamic data before one submission
- **THEN** each draw observes its own values rather than the final write

#### Scenario: Surface resize is safe

- **WHEN** the native window changes drawable size
- **THEN** the backend reconfigures the surface and no retired texture is consumed by in-flight work

### Requirement: WebGPU resources SHALL cover the basic renderer's formats and views

The backend SHALL implement vertex/index/uniform buffers, sampled and render-target textures, 2D/cube/array/3D views where used, mip generation, samplers including comparison and documented white-border shadow emulation, render target sets, blits, and CPU readbacks. Storage buffers and compute resources MAY exist only for internal backend operations and SHALL NOT be advertised as renderer capabilities. KTX2 upload SHALL honor mip order and actual queried compressed-format features; unsupported formats SHALL fail clearly or use the documented package profile.

#### Scenario: Basic scene resources are complete

- **WHEN** the acceptance scene loads GBuffer targets, shadow arrays/cubes, 3D sky data, streamed textures, and UI textures
- **THEN** every required resource is valid and Dawn validation reports no format, usage, or view error

### Requirement: WebGPU SHALL load packaged WGSL and target-specific reflection

The backend SHALL create shader modules from WGSL source artifacts produced by cook/DDC and consume a versioned reflection sidecar containing actual WebGPU group/binding assignments, stage visibility, uniform offsets, texture/sampler bindings, and vertex inputs. Packaged execution SHALL NOT invoke Slang, Tint, SPIRV-Cross, or GLSL compilation.

#### Scenario: Isolated pak boots without a compiler

- **WHEN** a native WebGPU package runs with source shaders and host DDC unavailable
- **THEN** all basic-renderer WGSL and reflection artifacts load from the pak and no compiler process or library is invoked

### Requirement: Loose uniforms SHALL use reflected uniform-buffer storage

Engine name-based uniform writes SHALL update per-stage CPU shadows using reflection and upload them into uniform buffers. The backend SHALL use aligned per-draw ring allocations or equivalent stable slices and dynamic offsets where supported; it SHALL NOT rely on push constants or overwrite a shared uniform slice between draws.

#### Scenario: Two draws have different world matrices

- **WHEN** consecutive draws use one shader with different `world_matrix` values
- **THEN** each rendered mesh uses its own matrix and readback/image comparison matches the reference backend

#### Scenario: Missing optimized-out uniform is harmless

- **WHEN** engine code sets a name absent from the WGSL reflection
- **THEN** the write is a no-op and no validation error occurs

### Requirement: Bind groups SHALL be complete, bounded, and cached

The compiler and backend SHALL assign valid WebGPU bind-group layouts within queried limits, with separate texture and sampler entries and correct stage visibility. Every required resource SHALL be bound for every draw/dispatch, using engine fallback textures/samplers for explicitly empty sampled slots. Bind-group caches SHALL include pipeline layout, resource identities, views, samplers, and dynamic-offset semantics in their keys.

#### Scenario: Material change cannot reuse stale bindings

- **WHEN** a material texture changes between draws using the same pipeline
- **THEN** the new draw receives the new bind group and the old texture is not sampled

#### Scenario: Null sampled texture is deterministic

- **WHEN** a required sampled texture has no GPU texture
- **THEN** the backend binds the appropriate fallback texture and sampler and Dawn validation remains clean

### Requirement: WebGPU conventions SHALL match existing RHI output

The backend SHALL report [0,1] NDC depth and its actual clip/framebuffer orientation. Projection, shadow matrices, viewport/scissor conversion, winding, depth writes, comparison sampling, and readback row order SHALL produce the same scene orientation and depth semantics as existing [0,1] backends.

#### Scenario: Shadow and depth parity

- **WHEN** the acceptance scene renders CSM, local-light shadows, and depth-writing passes
- **THEN** geometry is not clipped or flipped and shadow comparisons match the reference within tolerance

### Requirement: WebGPU synchronization SHALL preserve RHI pass dependencies

The backend SHALL map RHI render/copy pass transitions to WebGPU pass boundaries and resource usages that make render writes, copies, mip generation, and subsequent reads visible. Compute-dispatch and storage-buffer renderer entry points SHALL report unsupported while their capabilities are false. Unsupported aliasing or read/write combinations SHALL be rejected during validation rather than producing undefined output.

#### Scenario: Render target is consumed by a later pass

- **WHEN** a GBuffer or shadow target is sampled by a later graphics pass
- **THEN** the backend ends the producer pass and binds a valid sampled view with completed contents

### Requirement: White-border shadow sampling SHALL preserve lit-outside semantics

WebGPU's lack of a general clamp-to-border sampler SHALL NOT be replaced silently by clamp-to-edge. The basic shadow path SHALL use explicit shader/range handling or an equivalent validated emulation so samples outside the shadow footprint return the same lit result as existing backends.

#### Scenario: Outside the CSM footprint remains lit

- **WHEN** a receiver samples outside a directional or spot shadow map's valid UV range
- **THEN** the WebGPU result matches the existing white-border result and no edge depth is smeared into the scene

### Requirement: WebGPU readbacks SHALL return correct pixels and buffers

Native readbacks SHALL copy through mapped staging buffers, wait for actual completion, preserve the RHI's channel and row conventions, and retain temporary allocations until mapping completes. Failures SHALL return an error rather than incomplete data.

#### Scenario: Screenshot and buffer diagnostics are valid

- **WHEN** native automation captures the backbuffer or reads a storage buffer
- **THEN** returned bytes match the submitted frame and Dawn validation reports no mapping/lifetime error

### Requirement: Unsupported GPU-driven capabilities SHALL select whole-mesh deferred rendering

WebGPU device creation SHALL NOT require compute, SSBOs, indirect count, multi-draw indirect, nonzero indirect first instance, shader draw ID, 64-bit storage atomics, or packed visibility support. The backend SHALL report those capabilities as unavailable unless a later change explicitly validates them. Requests for clustered compute lighting, GPU cluster, or visibility rendering SHALL produce a diagnostic and retain existing non-compute whole-mesh deferred rendering; instancing SHALL use the divisor vertex-stream path.

#### Scenario: Advanced settings do not remove scene geometry

- **WHEN** a scene enables clustered lighting, GPU cluster, or visibility rendering on WebGPU
- **THEN** eligible meshes render through ordinary whole-mesh deferred and no compute, indirect, or visibility command is submitted

### Requirement: Unsupported ImGui paths SHALL NOT fall back to OpenGL drawing

Native WebGPU SHALL disable the runtime developer ImGui overlay or provide an explicit WebGPU UI renderer. If no renderer is implemented, `Gui` initialization SHALL report the overlay unavailable and skip it without invoking the OpenGL ImGui backend. The native editor SHALL remain unsupported as defined by `rhi-selection`; RmlUi SHALL render through ordinary RHI geometry.

#### Scenario: Runtime console is safely unavailable

- **WHEN** a GUI-enabled native `fury` binary starts WebGPU without a WebGPU ImGui renderer
- **THEN** no OpenGL UI calls occur and the 3D/RmlUi frame continues without the developer overlay

### Requirement: WebGPU SHALL pass basic deferred HDR-off and HDR-on acceptance

The maintained feature-showcase scenarios SHALL run on native WebGPU with HDR disabled and enabled, including required opaque/skinned/instanced geometry, direct lighting and shadows, transparency/particles, postprocessing, and RmlUi declared by those scenarios. Semantic checks SHALL pass and backend-specific screenshots SHALL meet approved tolerances. No advanced GPU-driven feature SHALL be required for acceptance.

#### Scenario: HDR-off basic deferred parity

- **WHEN** the deterministic feature-showcase HDR-off scenario runs on WebGPU
- **THEN** required scene/UI content is present and its capture meets the WebGPU baseline tolerance

#### Scenario: HDR-on basic deferred parity

- **WHEN** the deterministic feature-showcase HDR-on scenario runs on WebGPU
- **THEN** tone mapping, exposure, color conversion, and UI composition meet the separate HDR-on baseline tolerance

### Requirement: Native WebGPU validation SHALL include Dawn diagnostics and soak coverage

Tests SHALL run with Dawn validation enabled in development builds, full basic shader/cook/pak checks, repeated startup/shutdown, render-thread on/off, and representative AddressSanitizer host runs. Native WebGPU results SHALL NOT be inferred from Metal or Vulkan success.

#### Scenario: Validation errors fail the run

- **WHEN** a basic acceptance run emits a Dawn validation, device-loss, or shader-compilation error
- **THEN** the test fails with the shader/pass/resource context and no success marker is accepted

### Requirement: Browser WebGPU SHALL share the native Dawn backend implementation

Emscripten builds SHALL use the same WebGPU resource, command-list, pipeline, bind-group, and WGSL/reflection code as native Dawn, with a small platform compatibility layer for instance/device callbacks, canvas surfaces, event processing, and presentation. Browser-only preprocessor branches SHALL NOT fork renderer resource or binding logic.

#### Scenario: Native and browser consume the same WGSL pak

- **WHEN** the same basic-renderer WGSL/reflection artifacts are loaded by native Dawn and Emscripten Dawn
- **THEN** both create equivalent modules, layouts, and bindings without target-specific source edits

### Requirement: Browser device creation SHALL use asynchronous callbacks

The browser compatibility layer SHALL request adapter/device asynchronously and return a pending result to the web bootstrap rather than blocking. Required features and limits SHALL come from the same basic-renderer policy as native, with optional features enabled only after adapter validation. Device loss and uncaptured errors SHALL reach the HTML/browser diagnostics.

#### Scenario: Device request completes after returning to the browser

- **WHEN** the adapter/device callback runs in a later browser turn
- **THEN** startup adopts the device and continues without a native wait or a second engine initialization

### Requirement: Browser surfaces SHALL present the SDL canvas correctly

The backend SHALL create a WebGPU surface from the SDL/Emscripten canvas selector, configure it from drawable pixel dimensions, acquire one current texture per frame, and perform the browser-appropriate present/event-processing steps. Resize and surface/device loss SHALL reconfigure or fail visibly without using stale textures.

#### Scenario: Canvas resize matches the next frame

- **WHEN** SDL reports changed canvas drawable dimensions
- **THEN** the next acquired surface texture and viewport use the new size and no validation error occurs

### Requirement: Browser GPU waits SHALL use asynchronous completion

Browser map-async and queue-completion operations SHALL use callbacks. Native `wgpuInstanceWaitAny`-style waits SHALL NOT be called in Emscripten. Browser readback requests SHALL own their staging resources until callback completion and deliver results through a later-frame mailbox.

#### Scenario: Readback survives frame return

- **WHEN** a capture request returns to the browser before mapping completes
- **THEN** its staging buffer and request metadata remain alive and a later frame receives the completed bytes

### Requirement: Browser execution SHALL retain the basic capability policy

The browser backend SHALL publish the same disabled compute/SSBO, indirect, GPU cluster, and visibility capabilities as the initial native backend. BCn or other optional features SHALL be requested only when the selected package profile requires them and the adapter reports support.

#### Scenario: Baseline browser package uses core features

- **WHEN** the uncompressed web profile starts on a core WebGPU adapter
- **THEN** basic deferred rendering requires no optional advanced rendering or compression feature

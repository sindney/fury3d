# rhi-backend-webgpu delta

## ADDED Requirements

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

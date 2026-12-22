# asset-cooking delta

## MODIFIED Requirements

### Requirement: Cook SHALL discover shaders from the scene's pipeline JSONs and cross-compile them per RHI backend

Cook SHALL enumerate the shader entries and their define permutations from the pipeline JSON referenced by the scene's render settings (plus the engine default pipeline) and SHALL cross-compile each supported (shader, permutation) for every backend in scope through the shader compiler interface. WebGPU discovery SHALL include the basic deferred/HDR set and runtime-created resources needed by the acceptance scenes, and SHALL explicitly omit compute, GPU cluster, indirect, and visibility permutations. Cross-compilation SHALL run headless (no GPU device). Compile failures and unsupported required shaders SHALL be reported by shader, permutation, and backend, and SHALL fail the cook.

#### Scenario: Cook emits per-backend shader blobs

- **WHEN** `furye-cli cook scene.bin` runs for a scene using the deferred pipeline
- **THEN** the cook report lists every supported pipeline shader entry with a compiled blob per in-scope backend (SPIR-V for vulkan, MSL source for metal, GLSL for opengl, WGSL for webgpu)

#### Scenario: Shader compile failure fails the cook

- **WHEN** a referenced basic-renderer shader fails to cross-compile for the WebGPU target
- **THEN** cook names the shader, permutation, and backend and exits non-zero

#### Scenario: Advanced exclusions are explicit

- **WHEN** a scene enables clustered compute lighting, GPU cluster, or visibility rendering and cooks for WebGPU
- **THEN** the report identifies those paths as unsupported runtime fallbacks and does not claim their permutations were cooked

### Requirement: Cook SHALL accept a `--rhi` option restricting which backends shaders are packed for

Cook and package SHALL accept `--rhi=<list>` (comma-separated subset of `opengl,vulkan,metal,webgpu`). When omitted, shaders SHALL be cooked for all backends supported on the package target platform and enabled in the host tool build. The option SHALL NOT affect texture cooking. A WebGPU-only cook SHALL include the supported basic-renderer set and its documented exclusions.

#### Scenario: Default cooks all native editor backends

- **WHEN** cook runs on a macOS host for a macOS package without `--rhi` and with WebGPU disabled
- **THEN** shader blobs for opengl, vulkan, and metal are produced

#### Scenario: Restricted to one backend

- **WHEN** cook runs with `--rhi webgpu`
- **THEN** only supported WGSL shader blobs and WebGPU reflection are produced and recorded in the manifest

## ADDED Requirements

### Requirement: WebGPU packages SHALL contain a complete basic-renderer artifact set

The cook manifest and pak SHALL include every WGSL stage and target-specific reflection sidecar required for the selected scene's basic deferred HDR-off/on operation, including runtime-created sky/terrain/particle/postprocess/RmlUi shaders used by that scene. They SHALL NOT require host DDC, source GLSL, or compiler libraries at runtime.

#### Scenario: Isolated WebGPU pak is complete

- **WHEN** a WebGPU package is booted without source assets or host DDC
- **THEN** every basic-renderer shader resolves from the pak and the manifest contains no unresolved required artifact

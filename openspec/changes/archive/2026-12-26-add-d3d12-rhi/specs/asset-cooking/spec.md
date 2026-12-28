# Spec Delta

## MODIFIED Requirements

### Requirement: Cook SHALL discover shaders from the scene's pipeline JSONs and cross-compile them per RHI backend

Cook SHALL enumerate the shader entries and their define permutations from the pipeline JSON referenced by the scene's render settings (plus the engine default pipeline) and SHALL cross-compile each supported (shader, permutation) for every backend in scope through the shader compiler interface. WebGPU discovery SHALL include the basic deferred/HDR set and runtime-created resources needed by the acceptance scenes, and SHALL explicitly omit compute, GPU cluster, indirect, and visibility permutations. D3D12 discovery SHALL include the native basic, compute, GPU cluster, and indirect sets, including required offscreen-orientation variants. D3D12 visibility permutations and backend-specific visibility artifacts SHALL NOT be emitted. Cross-compilation SHALL run headless (no GPU device). Compile failures and unsupported required shaders SHALL be reported by shader, permutation, and backend, and SHALL fail the cook.

#### Scenario: Cook emits per-backend shader blobs

- **WHEN** `furye-cli cook scene.bin` runs for a scene using the deferred pipeline
- **THEN** the cook report lists every supported pipeline shader entry with a compiled blob per in-scope backend (SPIR-V for vulkan, MSL source for metal, GLSL for opengl, WGSL for webgpu, DXIL for d3d12)

#### Scenario: Shader compile failure fails the cook

- **WHEN** a referenced basic-renderer shader fails to cross-compile for the WebGPU target
- **THEN** cook names the shader, permutation, and backend and exits non-zero

#### Scenario: Advanced exclusions are explicit

- **WHEN** a scene enables clustered compute lighting, GPU cluster, or visibility rendering and cooks for WebGPU
- **THEN** the report identifies those paths as unsupported runtime fallbacks and does not claim their permutations were cooked

### Requirement: Cook SHALL accept a `--rhi` option restricting which backends shaders are packed for

Cook and package SHALL accept `--rhi=<list>` (comma-separated subset of `opengl,vulkan,metal,webgpu,d3d12`). When omitted, shaders SHALL be cooked for all backends supported on the package target platform and enabled in the host tool build. The option SHALL NOT affect texture cooking. A WebGPU-only cook SHALL include the supported basic-renderer set and its documented exclusions. A D3D12-only cook SHALL include every native artifact and fallback variant required by the scene.

#### Scenario: Default cooks all native editor backends

- **WHEN** cook runs on a macOS host for a macOS package without `--rhi` and with WebGPU disabled
- **THEN** shader blobs for opengl, vulkan, and metal are produced

#### Scenario: Restricted to one backend

- **WHEN** cook runs with `--rhi webgpu`
- **THEN** only supported WGSL shader blobs and WebGPU reflection are produced and recorded in the manifest

#### Scenario: Restricted to D3D12

- **WHEN** cook runs with `--rhi d3d12`
- **THEN** only DXIL shader blobs and D3D12 reflection are produced and recorded in the manifest, including enabled native fallback variants

### Requirement: Cook SHALL include cluster shader permutations for every requested backend

Shader discovery SHALL include cluster instance compaction, selection, culling, command generation, GBuffer, debug, and any per-draw-ID permutations required by the enabled pipeline. Every requested Vulkan, Metal, and D3D12 target SHALL receive headless-compiled backend artifacts and reflection metadata, including storage bindings and per-draw identity inputs. Metal-owned ICB conversion shaders and D3D12-owned indirect-record conversion kernels SHALL be versioned and packaged through each backend's resource mechanism.

#### Scenario: Packaged Vulkan and Metal run without source compilation

- **WHEN** a packaged build loads the cluster pipeline with `--rhi=vulkan` or `--rhi=metal`
- **THEN** all shared cluster compute, graphics, and debug permutations load from cooked artifacts
- **AND** Metal's native ICB encoder is available through its packaged backend resource
- **AND** no runtime GLSL-only dependency is required

#### Scenario: Packaged D3D12 runs without source compilation

- **WHEN** a packaged build loads the cluster pipeline with `--rhi=d3d12`
- **THEN** all shared cluster compute, graphics, debug, and D3D12 conversion permutations load from cooked artifacts
- **AND** the D3D12 indirect-record conversion kernel is available through its packaged backend resource
- **AND** no runtime GLSL-only dependency is required

## ADDED Requirements

### Requirement: D3D12 packages SHALL contain the complete enabled native artifact set
D3D12 manifests and paks SHALL include every DXIL/reflection artifact required by enabled basic, compute, cluster, and indirect paths, including orientation variants and backend-owned conversion kernels. Runtime SHALL NOT require source GLSL, host DDC, or compiler libraries. D3D12 visibility artifacts SHALL NOT be included.

#### Scenario: Isolated D3D12 pak is complete
- **WHEN** a D3D12 package boots without source assets, host DDC, Slang, SPIRV-Cross, or DXC
- **THEN** every enabled native shader resolves from the pak and the manifest contains no unresolved required artifact

#### Scenario: Runtime capability fallbacks retain cooked artifacts
- **WHEN** a cooked scene can select indirect and whole-mesh paths on different devices
- **THEN** the pak contains every selectable cooked variant and packaged activation matches unpackaged behavior without ad-hoc compilation

# shader-cross-compile

## Purpose

Cross-compilation of the engine's GLSL shader set through a vendored Slang compiler behind a pluggable `IShaderCompiler` interface: SPIR-V/MSL/GLSL targets with reflection sidecars, strict-portable source requirements, DDC caching under the SHADER_ keyspace, and runtime blob loading with OpenGL source fallback.

## Requirements

### Requirement: The engine SHALL vendor Slang and cross-compile the GLSL shader set through a pluggable compiler interface

The repo SHALL vendor the Slang compiler (prebuilt binaries + headers, ktx precedent) and a pinned Windows DXC distribution for DXIL generation/signing, and CMake SHALL stage the required host tools next to the binaries. All cross-compilation SHALL go through an `IShaderCompiler` interface taking a preprocessed GLSL translation unit plus a define set and emitting, per supported target: SPIR-V (Vulkan), MSL source text (Metal), GLSL source (OpenGL passthrough), WGSL source (WebGPU basic renderer), signed DXIL (D3D12), and reflection metadata. The WGSL path SHALL reuse the validated Slang/SPIR-V front end and use Tint for SPIR-V-to-WGSL lowering rather than depending on direct GLSL-to-WGSL support. The D3D12 path SHALL reuse the corrected Slang/SPIR-V front end, lower through SPIRV-Cross HLSL, and compile/sign through DXC. The interface SHALL allow a glslang+SPIRV-Cross/Tint/DXC implementation as a drop-in contingency without changing callers.

#### Scenario: One source, four targets

- **WHEN** the compiler processes `Lambert/GBuffer.glsl` with the `SKINNED_MESH` define
- **THEN** it emits SPIR-V, MSL, GLSL, WGSL, and target-appropriate reflection metadata for the same permutation

#### Scenario: D3D12 target joins the source matrix

- **WHEN** the compiler processes the same permutation for D3D12
- **THEN** it also emits signed DXIL and final-DXIL reflection metadata without changing the source or defines

#### Scenario: Reflection metadata covers uniforms and textures

- **WHEN** reflection metadata is emitted for the gbuffer shader
- **THEN** it contains entries for `world_matrix`, `bone_matrices`, and the material texture samplers with their offsets and target-specific bindings

### Requirement: The shader set SHALL be made strict-portable before backend bring-up

The GLSL sources SHALL avoid constructs the compiler rejects while preserving the one-file-all-stages injected-define model, the `#include` preprocessor, JSON-declared permutation defines, and GLSL default-uniform semantics. A `furye-cli shaderc` mode SHALL compile every supported shader entry x define permutation in the engine's pipeline JSONs for all requested targets and report failures by shader, permutation, and target. The WebGPU supported set SHALL cover the basic deferred/HDR acceptance scenarios and explicitly exclude compute, GPU cluster, indirect, and visibility permutations; exclusions SHALL be listed rather than reported as compiled. The D3D12 supported set SHALL cover basic, compute, GPU cluster, and indirect permutations at SM6.0. D3D12 visibility permutations SHALL NOT be included.

#### Scenario: Full supported permutation matrix compiles

- **WHEN** `furye-cli shaderc --all --rhi=webgpu` runs over the basic renderer pipeline JSONs
- **THEN** every in-scope shader entry compiles to validated WGSL, or the command exits non-zero naming each failing (shader, permutation, target)
- **AND** the report separately identifies unsupported GPU-driven exclusions

#### Scenario: D3D12 native permutation matrix compiles

- **WHEN** `furye-cli shaderc --all --rhi=d3d12` runs over the native renderer pipeline JSONs
- **THEN** every required basic, compute, cluster, and indirect permutation compiles to validated signed DXIL or the command exits non-zero naming each failure
- **AND** no visibility permutation is emitted

#### Scenario: Uniform initializer survives cross-compilation

- **WHEN** a GLSL uniform has a scalar, integer, or vector initializer (e.g. `uniform float ambient_factor = 1;`)
- **THEN** the compiler records its bytes in the reflection sidecar and reflection-driven backends seed the CPU constant-buffer shadow with that value before any explicit bind

#### Scenario: Packaged Metal game loads MSL

- **WHEN** a packaged game boots with `--rhi=metal` and no loose DDC or compiler
- **THEN** shader modules and their reflection sidecars load from the pak and rendering completes without invoking Slang

### Requirement: Reflection SHALL define a validated uniform contract

The reflection sidecar SHALL carry a schema version, per-stage globals block name/binding/size, member offsets/sizes, GLSL default bytes, and vertex stage inputs. Compilation SHALL reject unexpected uniform blocks and members whose ranges exceed the block. Deferred name-based uniform handles SHALL be stable and deduplicated.

#### Scenario: Default seeds the Metal shadow

- **WHEN** a Metal module is adopted without an explicit bind for a default-initialized uniform
- **THEN** its stage shadow contains the sidecar's default bytes rather than an unconditional zero fill

### Requirement: Compiled shaders SHALL be cached in the DDC under a SHADER_ keyspace with a master version

Cross-compiled shader blobs SHALL be cached in the existing content-addressed DDC using the `SHADER_` type prefix (textures use `TEX_`). The shader DDC settings string SHALL include the target backend, the define set, the compiler version, and a `FURY_SHADER_DDC_MASTER_VERSION` constant; D3D12 settings SHALL also include shader model, DXC revision, and D3D12 reflection/binding schema. Bumping the master version SHALL invalidate all shader entries without touching texture entries. Blobs SHALL be stored in the same hash-prefix folder layout as textures, with the reflection sidecar alongside.

#### Scenario: Shader DDC hit skips compilation

- **WHEN** a shader permutation is requested twice with unchanged source and settings
- **THEN** the second request is served from the DDC without invoking the compiler

#### Scenario: Master version bump flushes shaders only

- **WHEN** `FURY_SHADER_DDC_MASTER_VERSION` is incremented and a shader is requested again
- **THEN** the shader recompiles (new key) while previously cooked texture entries remain DDC hits

#### Scenario: D3D12 compiler settings invalidate the correct entries

- **WHEN** the D3D12 shader model, DXC revision, or binding schema changes
- **THEN** affected D3D12 entries recook under new keys and texture entries remain DDC hits

### Requirement: WGSL reflection SHALL describe valid WebGPU resource namespaces

The WebGPU reflection sidecar SHALL carry a schema version and actual `@group`/`@binding` assignments for each stage's uniform buffers, storage buffers, textures, and samplers, including separated texture/sampler bindings and stage visibility. Compilation SHALL reject collisions, out-of-range members, unsupported resource types, and layouts exceeding the guaranteed basic-renderer limits. Existing backend reflection SHALL remain readable under its own schema/version.

#### Scenario: Stage globals cannot collide

- **WHEN** vertex and fragment globals require different buffer layouts
- **THEN** the WGSL pipeline layout assigns valid distinct or compatible entries and runtime name writes reach the correct stage

#### Scenario: Invalid binding layout fails during cook

- **WHEN** a WGSL permutation exceeds the supported bind-group or per-stage resource limits
- **THEN** cook fails with the shader, permutation, and exceeded limit instead of emitting an unusable artifact

### Requirement: The runtime SHALL load backend-appropriate shader blobs with source fallback for OpenGL

At runtime the active RHI SHALL load its blob format (SPIR-V/MSL/GLSL/WGSL/DXIL) from the pak or loose files. In editor/development runs on backends that support those runs, a missing blob SHALL be produced on demand through the compiler + DDC. The OpenGL backend SHALL retain the direct GLSL source compile path as the ultimate fallback. Packaged WebGPU SHALL require pre-cooked WGSL and reflection and SHALL NOT load a native compiler into the runtime. Packaged D3D12 SHALL require pre-cooked signed DXIL and reflection and SHALL NOT load Slang, SPIRV-Cross, or DXC into the runtime.

#### Scenario: Packaged Vulkan game loads SPIR-V

- **WHEN** a packaged game boots with `--rhi=vulkan`
- **THEN** shader modules load from SPIR-V blobs in the pak and no GLSL compilation occurs

#### Scenario: Packaged WebGPU game loads WGSL

- **WHEN** a packaged native runtime boots with `--rhi=webgpu` and no loose DDC or compiler
- **THEN** WGSL modules and target-specific reflection load from the pak and rendering completes without invoking Slang or Tint

#### Scenario: Packaged D3D12 game loads DXIL

- **WHEN** a packaged Windows game boots with `--rhi=d3d12` and no loose DDC or compiler
- **THEN** signed DXIL modules and D3D12 reflection load from the pak and rendering completes without invoking Slang, SPIRV-Cross, or DXC

#### Scenario: Editor shader edit recompiles through DDC

- **WHEN** a shader source file is edited and an editor-supported backend next loads it
- **THEN** the shader is recompiled through the compiler, cached in the DDC, and the new blob is used

### Requirement: D3D12 reflection SHALL describe the final DXIL binding contract
The D3D12 sidecar SHALL carry a schema version and final DXIL register/space/count, resource type, stage visibility, constant-buffer layout/default bytes, root-parameter identity, and vertex semantics. Compilation SHALL reject collisions, invalid ranges, unsupported resources, and limit overflow.

#### Scenario: Sidecar matches final DXIL

- **WHEN** a D3D12 shader is compiled and its sidecar is compared with final DXIL reflection
- **THEN** every active resource and vertex input has the reported register, space, count, type, and stage visibility

#### Scenario: Invalid D3D12 layout fails during cook

- **WHEN** a permutation has a register collision, out-of-range constant member, unsupported resource, or root/descriptor limit overflow
- **THEN** cook fails with shader, permutation, and layout reason instead of emitting an unusable artifact

#### Scenario: Stage globals retain independent layouts

- **WHEN** vertex and fragment globals have different members or sizes in their respective register spaces
- **THEN** name writes reach the correct stage and each CPU shadow uses its own reflected layout and defaults
